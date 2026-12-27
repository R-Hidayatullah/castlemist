// cmp_decompress_method0.hpp -- single-header C++20 library
//
// Reimplementation of ArenaNet's CmpDecompress Method 0 (Huffman + LZ77),
// reverse-engineered from Gw2-64.exe (Services/Compress/CmpApi.cpp +
// CmpHuff.cpp). Verified byte-exact against a real Gw2.dat entry
// (THIRDPARTYSOFTWAREREADME.txt, 540537 bytes).
//
// Function addresses (for cross-reference in IDA):
//   CmpDecompress                 0x140D921C0
//   CmpDecompress_Method0_Inflate 0x140D96FC0   <- this is what's implemented here
//   CmpDecompress_Method1_Delta   0x140D94E20   <- NOT implemented (delta/patch method)
//   Huffman table builder         0x140D9DF00   (CmpHuff.cpp)
//
// Pipeline (Gw2.dat -> plaintext):
//   1. Read the MFT entry's raw [offset, offset+size) bytes from Gw2.dat.
//   2. Strip the 4-byte CRC32 inserted every 0x10000 bytes (+ trailing CRC).
//      See castlemist::cmp::strip_crc32().
//   3. The MFT extraBytes is the length of the auxiliary header area.
//      A typical compressed entry starts with {u16 size=8, u16 type=0x8001,
//      u32 uncompressedSize}. Use decode_archive_payload for MFT-backed reads.
//      The fixed-eight-byte decompress_entry API is retained for loose dumps.
//   4. The remaining bytes are the CmpDecompress bitstream:
//        - first 4 bits : Method (0 = Huffman/LZ77, 1 = delta -- not implemented here)
//        - next 4 bits  : minMatchAdd-1 (Method 0 only)
//        - then repeat: two freshly-rebuilt canonical Huffman tables
//          (literal/length, then distance) followed by up to (nibble+1)<<12
//          symbols coded against those tables, LZ77-style.
//
// Usage: header-only, just #include it. Everything lives in namespace castlemist::cmp.
// Errors are reported via exceptions (castlemist::cmp::decode_error).
//
//   std::vector<uint8_t> raw = ...;                 // raw Gw2.dat MFT entry bytes
//   std::vector<uint8_t> text = castlemist::cmp::decompress_entry(raw);

#ifndef GW2CMP_DECOMPRESS_METHOD0_HPP
#define GW2CMP_DECOMPRESS_METHOD0_HPP

#include <algorithm>
#include <array>
#include <type_traits>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace castlemist::cmp {

class decode_error : public std::runtime_error {
public:
    explicit decode_error(const std::string &what) : std::runtime_error(what) {}
};

// DAT entries contain at most 0xFFFC payload bytes followed by a LE CRC32C.
// Keep framing arithmetic independent of the compressed/uncompressed codec.
inline constexpr size_t DAT_BLOCK_SIZE = 0x10000;
inline constexpr size_t DAT_PAYLOAD_SIZE = DAT_BLOCK_SIZE - 4;
inline constexpr size_t crc_stripped_size(size_t stored) noexcept {
    const size_t tail = stored % DAT_BLOCK_SIZE;
    return stored / DAT_BLOCK_SIZE * DAT_PAYLOAD_SIZE + (tail > 4 ? tail - 4 : 0);
}

enum class CrcPolicy { Verify, Ignore }; // Ignore is for deliberate recovery only.

// All four backends decode the same Method 0 format. CRC is a separate policy.
enum class Method0Decoder { Fast, Streaming, Reference, Compare };
struct DecodeOptions {
    Method0Decoder decoder = Method0Decoder::Fast;
    CrcPolicy crc = CrcPolicy::Verify;
};

// CRC-32C (Castagnoli, reflected poly 0x82F63B78, init/xorout 0xFFFFFFFF). This
// is the exact checksum GW2 embeds in the .dat chunk framing -- verified against
// live Gw2.dat entries: crc32c(content_chunk) reproduces every stored word.
inline uint32_t crc32c(const uint8_t* data, size_t n, uint32_t previous = 0) {
    static const std::array<uint32_t, 256> TAB = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0x82F63B78u : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = previous ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) crc = (crc >> 8) ^ TAB[(crc ^ data[i]) & 0xFF];
    return crc ^ 0xFFFFFFFFu;
}

inline void validate_crc_block(std::span<const uint8_t> block,
                               CrcPolicy policy = CrcPolicy::Verify) {
    if (block.size() < 4 || block.size() > DAT_BLOCK_SIZE)
        throw decode_error("invalid DAT CRC32C block size");
    if (policy == CrcPolicy::Ignore) return;
    const size_t n = block.size() - 4;
    const uint8_t* p = block.data() + n;
    const uint32_t expected = uint32_t(p[0]) | uint32_t(p[1]) << 8 |
                              uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    if (crc32c(block.data(), n) != expected)
        throw decode_error("DAT CRC32C mismatch");
}

inline void validate_crc_framing(std::span<const uint8_t> raw,
                                 CrcPolicy policy = CrcPolicy::Verify) {
    for (size_t at = 0; at < raw.size();) {
        const size_t n = std::min(DAT_BLOCK_SIZE, raw.size() - at);
        validate_crc_block(raw.subspan(at, n), policy);
        at += n;
    }
}

namespace detail {

// ---- bit reader: sequential little-endian 32-bit words, MSB-first bits ----
class BitReader {
public:
    explicit BitReader(std::span<const uint8_t> data)
        : data_(data), end_byte_((data.size() / 4) * 4) {}

    uint32_t read(int n) {
        if (n == 0) return 0;
        refill(n);
        bits_ -= n;
        uint32_t val = static_cast<uint32_t>((acc_ >> bits_) & mask(n));
        acc_ &= mask(bits_);
        return val;
    }

    uint32_t peek(int n) {
        refill(n);
        return static_cast<uint32_t>((acc_ >> (bits_ - n)) & mask(n));
    }
    uint32_t peek32() { return peek(32); }
    void skip(int n) { (void)read(n); }

private:
    static uint64_t mask(int n) { return (n >= 64) ? ~uint64_t{0} : ((uint64_t{1} << n) - 1); }

    void refill(int n) {
        while (bits_ < n) {
            uint32_t word = 0;
            if (pos_ + 4 <= end_byte_) {
                const uint8_t *p = data_.data() + pos_;
                word = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                       (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
                pos_ += 4;
            }
            acc_ = (acc_ << 32) | word;
            bits_ += 32;
        }
    }

    std::span<const uint8_t> data_;
    size_t end_byte_;
    size_t pos_ = 0;
    uint64_t acc_ = 0;
    int bits_ = 0;
};

// ---- static tables, extracted verbatim from the binary via IDA ----

// byte_142061180 (32 entries) -- extra bits for length codes 256..284
inline constexpr uint8_t LEN_EXTRA[32] = {
    0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 1, 1,
    2, 2, 2, 2,
    3, 3, 3, 3,
    4, 4, 4, 4,
    5, 5, 5, 5,
    0, 0, 0, 0,
};

// byte_142060FA0 (32 entries) -- base length value (before adding minMatchAdd)
inline constexpr uint16_t LEN_BASE[32] = {
    0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7,
    0x8, 0xa, 0xc, 0xe,
    0x10, 0x14, 0x18, 0x1c,
    0x20, 0x28, 0x30, 0x38,
    0x40, 0x50, 0x60, 0x70,
    0x80, 0xa0, 0xc0, 0xe0,
    0xff, 0x0, 0x0, 0x0,
};

// byte_1420610E0 (32 entries) -- extra bits for distance codes
inline constexpr uint8_t DIST_EXTRA[32] = {
    0, 0, 0, 0,
    1, 1, 2, 2,
    3, 3, 4, 4,
    5, 5, 6, 6,
    7, 7, 8, 8,
    9, 9, 10, 10,
    11, 11, 12, 12,
    13, 13, 14, 14,
};

// word_142060F60 (32 entries, 16-bit) -- base distance value
inline constexpr uint32_t DIST_BASE[32] = {
    0x0, 0x1, 0x2, 0x3, 0x4, 0x6, 0x8, 0xc,
    0x10, 0x18, 0x20, 0x30,
    0x40, 0x60, 0x80, 0xc0,
    0x100, 0x180, 0x200, 0x300,
    0x400, 0x600, 0x800, 0xc00,
    0x1000, 0x1800, 0x2000, 0x3000,
    0x4000, 0x6000, 0x0, 0x0,
};

// Fixed "meta Huffman" used to decode the RLE-packed code-length alphabet
// (unk_142061620: 14 (mask, offset, bitlen) records, mask descending).
struct MetaRow { uint32_t mask; uint16_t offset; uint8_t bitlen; };

inline constexpr MetaRow META_TABLE[14] = {
    { 0xa0000000u, 2, 3 },
    { 0x60000000u, 6, 4 },
    { 0x40000000u, 10, 5 },
    { 0x20000000u, 18, 6 },
    { 0x12000000u, 25, 7 },
    { 0x0c000000u, 31, 8 },
    { 0x07000000u, 41, 9 },
    { 0x03000000u, 57, 10 },
    { 0x01600000u, 70, 11 },
    { 0x00f00000u, 77, 12 },
    { 0x00c00000u, 83, 13 },
    { 0x00b00000u, 87, 14 },
    { 0x00a00000u, 95, 15 },
    { 0x00000000u, 255, 16 },
};

// byte_142061690 (256 entries) -- value table indexed by the meta-huffman lookup
inline constexpr uint8_t META_VALUES[256] = {
    0x8, 0x9, 0xa, 0x0, 0x7, 0xb, 0xc, 0x6, 0x29, 0x2a, 0xe0, 0x4, 0x5, 0x20, 0x28, 0x2b,
    0x2c, 0x40, 0x4a, 0x3, 0xd, 0x25, 0x26, 0x27, 0x48, 0x49, 0x24, 0x47, 0x4b, 0x4c, 0x69, 0x6a,
    0x23, 0x46, 0x60, 0x63, 0x67, 0x68, 0x88, 0x89, 0xa0, 0xe8, 0x1, 0x2, 0x2d, 0x43, 0x44, 0x45,
    0x65, 0x66, 0x80, 0x87, 0x8a, 0xa8, 0xa9, 0xc0, 0xc9, 0xe9, 0xe, 0x4d, 0x64, 0x6b, 0x6c, 0x84,
    0x85, 0x8b, 0xa4, 0xa5, 0xaa, 0xc8, 0xe5, 0x83, 0x86, 0xa6, 0xa7, 0xc7, 0xca, 0xe7, 0x22, 0x2e,
    0x8c, 0xc4, 0xe4, 0xe6, 0x4e, 0x6d, 0xc6, 0xec, 0xf, 0x10, 0x11, 0x8d, 0xab, 0xac, 0xcc, 0xea,
    0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x21, 0x2f,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
    0x41, 0x42, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c,
    0x5d, 0x5e, 0x5f, 0x61, 0x62, 0x6e, 0x6f, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78,
    0x79, 0x7a, 0x7b, 0x7c, 0x7d, 0x7e, 0x7f, 0x81, 0x82, 0x8e, 0x8f, 0x90, 0x91, 0x92, 0x93, 0x94,
    0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f, 0xa1, 0xa2, 0xa3, 0xad, 0xae,
    0xaf, 0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe,
    0xbf, 0xc1, 0xc2, 0xc3, 0xc5, 0xcb, 0xcd, 0xce, 0xcf, 0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6,
    0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe1, 0xe2, 0xe3, 0xeb, 0xed, 0xee, 0xef,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

template <class Bits> inline uint8_t decode_meta(Bits &br) {
    uint32_t v = br.peek32();
    for (const auto &row : META_TABLE) {
        if (v >= row.mask) {
            uint32_t rel = (v - row.mask) >> (32 - row.bitlen);
            uint32_t idx = static_cast<uint32_t>(row.offset) - rel;
            if (idx >= 256) throw decode_error("meta huffman decode failed (index out of range)");
            br.skip(row.bitlen);
            return META_VALUES[idx];
        }
    }
    throw decode_error("meta huffman decode failed (no matching mask)");
}

// ---- canonical Huffman decode table: sorted (length, code) -> symbol ----
struct HuffEntry {
    uint32_t code;
    uint16_t symbol;
    uint8_t length;

    auto operator<=>(const HuffEntry &other) const {
        if (auto c = length <=> other.length; c != 0) return c;
        return code <=> other.code;
    }
};

class HuffTable {
public:
    // Mirrors sub_140D9DF00: reads a 16-bit symbol count, then an RLE-encoded
    // array of code lengths (via the fixed meta table), then builds a
    // canonical Huffman decode table.
    //
    // ArenaNet assigns codes in DESCENDING order per length group (ascending
    // symbol index -> descending code value), with the running code counter
    // kept as an UNSIGNED 32-bit value that WRAPS AROUND once a length group
    // fully consumes its available code space -- that wrapped value is
    // exactly what feeds "2*v+1" for the next length. Using a
    // non-wrapping counter here silently produces wrong codes for every
    // length past the point where the first wrap happens.
    //
    // A table whose code lengths are ALL zero is legal and common: it means the
    // alphabet has collapsed to its LAST symbol (totalSymbolCount - 1), coded
    // in zero bits. See HuffTable::decode() -- not an error.
    template <class Bits> static HuffTable build(Bits &br) {
        uint32_t total_symbols = br.read(16);

        std::vector<uint8_t> code_lengths(total_symbols, 0);
        long idx = static_cast<long>(total_symbols) - 1;
        while (idx >= 0) {
            uint8_t rle = decode_meta(br);
            uint32_t repeat = static_cast<uint32_t>(rle >> 5) + 1;
            uint8_t length = rle & 0x1F;
            if (length != 0 || total_symbols < 2) {
                for (uint32_t k = 0; k < repeat; k++) {
                    if (idx < 0) throw decode_error("code length RLE underflow");
                    code_lengths[static_cast<size_t>(idx)] = length;
                    idx--;
                }
            } else {
                idx -= static_cast<long>(repeat);
            }
        }

        uint8_t max_len = code_lengths.empty() ? 0 : *std::max_element(code_lengths.begin(), code_lengths.end());

        // Per-length linked lists (head = v66[length], next = v63[symbol]),
        // built by prepending while idx descends -- walking from the head
        // therefore visits symbols in ascending index order, matching the
        // original code exactly.
        constexpr uint32_t NIL = 0xFFFFFFFFu;
        std::vector<uint32_t> v66(static_cast<size_t>(max_len) + 1, NIL);
        std::vector<uint32_t> v63(total_symbols, 0);
        idx = static_cast<long>(total_symbols) - 1;
        while (idx >= 0) {
            uint8_t l = code_lengths[static_cast<size_t>(idx)];
            if (l != 0) {
                v63[static_cast<size_t>(idx)] = v66[l];
                v66[l] = static_cast<uint32_t>(idx);
            }
            idx--;
        }

        HuffTable table;
        table.total_symbols_ = total_symbols;
        uint32_t v35 = 0;
        for (uint32_t length = 0; length <= max_len; length++) {
            uint32_t sym = v66[length];
            while (sym != NIL && v35 < (uint32_t{1} << length) && sym < total_symbols) {
                table.entries_.push_back({v35, static_cast<uint16_t>(sym), static_cast<uint8_t>(length)});
                v35 = v35 - 1; // unsigned wraparound intended
                sym = v63[sym];
            }
            v35 = 2u * v35 + 1u; // unsigned wraparound intended
        }

        std::sort(table.entries_.begin(), table.entries_.end());
        return table;
    }

    template <class Bits> uint16_t decode(Bits &br) const {
        // Degenerate table: every code length in the RLE block decoded to 0, so
        // no symbol got a code and entries_ came out empty. CmpHuff.cpp patches
        // that up explicitly (sub_140DA6800, the `if (totalSymbolCount &&
        // !assigned)` tail): it seeds head[0] with symbol
        // **totalSymbolCount - 1** and gives it code 0 at length 0 -- i.e. the
        // alphabet collapses to its LAST symbol, carried in ZERO bits.
        //
        // Getting this wrong desynchronises the whole bitstream, because the
        // symbol also selects how many EXTRA bits follow (DIST_EXTRA[sym]).
        // Throwing here is what produced "huffman decode failed (no matching
        // code)" on 462 entries of a retail Gw2.dat -- e.g. baseId 625979 /
        // fileId 2351337, a 1024x1024 3DCX ATEX that died 181 bytes from the
        // end. Substituting symbol 0 instead "works" on the entries whose
        // degenerate table happens to be the distance table of a pure
        // previous-byte run (DIST_EXTRA[0] == 0), but silently corrupts the
        // rest and still desyncs wherever DIST_EXTRA[total-1] != 0.
        if (entries_.empty()) {
            if (total_symbols_ == 0) throw decode_error("huffman decode failed (empty alphabet)");
            return static_cast<uint16_t>(total_symbols_ - 1);
        }

        uint32_t code = 0;
        for (int length = 1; length <= 31; length++) {
            code = (code << 1) | br.read(1);
            HuffEntry key{code, 0, static_cast<uint8_t>(length)};
            auto it = std::lower_bound(entries_.begin(), entries_.end(), key,
                                        [](const HuffEntry &a, const HuffEntry &b) {
                                            if (a.length != b.length) return a.length < b.length;
                                            return a.code < b.code;
                                        });
            if (it != entries_.end() && it->length == length && it->code == code) return it->symbol;
        }
        throw decode_error("huffman decode failed (no matching code)");
    }

private:
    std::vector<HuffEntry> entries_;
    uint32_t total_symbols_ = 0;
};

} // namespace detail

// ---- streaming decoder ------------------------------------------------------
// Pull input / push output, bounded memory: a 64 KB output chunk plus 32 KB of
// history (the longest back-reference). Gw2-64.exe likewise streams archive
// reads in 64 KB output chunks (FileArchive.cpp -> CmpDict2.cpp).

namespace detail {

inline constexpr size_t HISTORY = 0x8000, CHUNK = 0x10000;

// Source: size_t(uint8_t *dst, size_t cap); returns 0 at end of input.
template <class Source> class StreamBits {
public:
    explicit StreamBits(Source &src) : src_(src), buf_(CHUNK) {}
    uint32_t peek32() { fill(); return static_cast<uint32_t>(acc_ >> 32); }
    void skip(int n) {
        if (n > bits_) throw decode_error("truncated input");
        acc_ <<= n; bits_ -= n;
    }
    uint32_t read(int n) {               // 0 <= n <= 32
        if (n == 0) return 0;
        uint32_t v = peek32() >> (32 - n);
        skip(n);
        return v;
    }
private:
    void fill() {                        // keeps >= 32 bits, left-aligned
        if (bits_ >= 32) return;
        if (end_ - pos_ < 4) more();
        uint32_t w = 0;
        if (end_ - pos_ >= 4) {
            const uint8_t *p = buf_.data() + pos_;
            w = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
            pos_ += 4;
        } else {
            // Lookahead may be zero-extended; skip() must never consume it.
            return;
        }
        acc_ |= uint64_t(w) << (32 - bits_);
        bits_ += 32;
    }
    void more() {
        std::memmove(buf_.data(), buf_.data() + pos_, end_ - pos_);
        end_ -= pos_; pos_ = 0;
        while (end_ < 4) {
            const size_t cap = buf_.size() - end_;
            size_t got = src_(buf_.data() + end_, cap);
            if (got > cap) throw decode_error("invalid stream read count");
            if (!got) break;
            end_ += got;
        }
    }
    Source &src_;
    std::vector<uint8_t> buf_;
    size_t pos_ = 0, end_ = 0;
    uint64_t acc_ = 0;
    int bits_ = 0;
};

template <class Bits> uint8_t stream_meta(Bits &br) {
    uint32_t v = br.peek32();
    for (const auto &row : META_TABLE)
        if (v >= row.mask) {
            uint32_t idx = uint32_t(row.offset) - ((v - row.mask) >> (32 - row.bitlen));
            if (idx >= 256) break;
            br.skip(row.bitlen);
            return META_VALUES[idx];
        }
    throw decode_error("meta huffman decode failed");
}

// Same code assignment as HuffTable::build, decoded by table lookup.
struct FastTable {
    static constexpr int ROOT = 11, MAXLEN = 31; // code lengths are five-bit values
    uint32_t fast[1 << ROOT];            // (symbol << 8) | length; 0 = longer code
    uint32_t first[MAXLEN + 1], count[MAXLEN + 1], base[MAXLEN + 1];
    std::vector<uint16_t> syms;
    std::vector<uint32_t> head, next;
    std::vector<uint8_t> lens;
    uint32_t total = 0; int max_len = 0;

    template <class Bits> void build(Bits &br) {
        constexpr uint32_t NIL = 0xFFFFFFFFu;
        total = br.read(16);
        lens.assign(total, 0);
        for (long i = long(total) - 1; i >= 0;) {
            uint8_t rle = stream_meta(br);
            long rep = (rle >> 5) + 1; uint8_t len = rle & 0x1F;
            if (len != 0 || total < 2) {
                if (rep > i + 1) throw decode_error("code length RLE underflow");
                while (rep--) lens[size_t(i--)] = len;
            } else i -= rep;
        }
        head.assign(32, NIL); next.assign(total, NIL);
        for (long i = long(total) - 1; i >= 0; --i)
            if (uint8_t l = lens[size_t(i)]) { next[size_t(i)] = head[l]; head[l] = uint32_t(i); }
        std::memset(fast, 0, sizeof fast);
        syms.clear(); max_len = 0;
        uint32_t code = 0;
        for (int l = 0; l <= 31; ++l) {
            uint32_t n = 0, hi = code;
            for (uint32_t s = head[l]; s != NIL && code < (uint32_t{1} << l); s = next[s], --code, ++n) {
                if (l > MAXLEN) continue;
                syms.push_back(uint16_t(s));
                if (l <= ROOT) {
                    uint32_t lo = code << (ROOT - l);
                    for (uint32_t k = 0; k < (1u << (ROOT - l)); ++k)
                        if (!fast[lo + k]) fast[lo + k] = (s << 8) | uint32_t(l);
                }
            }
            if (l <= MAXLEN) {
                first[l] = hi; count[l] = n; base[l] = uint32_t(syms.size()) - n;
                if (n) max_len = l;
            }
            code = 2u * code + 1u;       // unsigned wraparound intended
        }
    }

    template <class Bits> uint32_t decode(Bits &br) const {
        if (syms.empty()) {              // collapsed alphabet: last symbol, 0 bits
            if (!total) throw decode_error("empty alphabet");
            return total - 1;
        }
        uint32_t v = br.peek32();
        if (uint32_t e = fast[v >> (32 - ROOT)]) { br.skip(e & 0xFF); return e >> 8; }
        for (int l = ROOT + 1; l <= max_len; ++l) {
            uint32_t k = first[l] - (v >> (32 - l));   // codes descend
            if (k < count[l]) { br.skip(l); return syms[base[l] + k]; }
        }
        throw decode_error("huffman decode failed (no matching code)");
    }
};

// Adapt the original sorted-code implementation to the streaming decoder.
// Use StreamBits (strict EOF handling), not the legacy zero-padding BitReader.
struct ReferenceTable {
    HuffTable table;
    template <class Bits> void build(Bits &br) { table = HuffTable::build(br); }
    template <class Bits> uint32_t decode(Bits &br) const { return table.decode(br); }
};

} // namespace detail

// sink: bool(const uint8_t *data, size_t size); return false to stop early.
template <class Table = detail::FastTable, class Source, class Sink>
void decompress_method0_stream(Source &&src, size_t output_size, Sink &&sink) {
    detail::StreamBits<std::remove_reference_t<Source>> br(src);
    if (br.read(4) != 0) throw decode_error("expected Method 0");
    const uint32_t min_match = br.read(4) + 1;

    std::vector<uint8_t> win(detail::HISTORY + detail::CHUNK + 512);
    auto lit = std::make_unique<Table>(), dst = std::make_unique<Table>();
    uint8_t *const w = win.data();
    size_t pos = 0, sent = 0, total = 0;     // window positions; total = bytes made

    while (total < output_size) {
        lit->build(br);
        dst->build(br);
        uint32_t n = (br.read(4) + 1u) << 12;
        for (uint32_t i = 0; i < n && total < output_size; ++i) {
            uint32_t sym = lit->decode(br);
            if (sym < 0x100) {
                w[pos++] = uint8_t(sym); ++total;
            } else {
                uint32_t li = sym - 256;
                if (li >= 32) throw decode_error("bad length code");
                size_t len = detail::LEN_BASE[li] + br.read(detail::LEN_EXTRA[li]) + min_match;
                uint32_t d = dst->decode(br);
                if (d >= 32) throw decode_error("bad distance code");
                size_t dist = size_t(detail::DIST_BASE[d]) + br.read(detail::DIST_EXTRA[d]) + 1;
                if (dist > pos || dist > detail::HISTORY) throw decode_error("back-reference out of range");
                len = std::min(len, output_size - total);
                const uint8_t *from = w + pos - dist;
                if (dist >= len) std::memcpy(w + pos, from, len);
                else for (size_t k = 0; k < len; ++k) w[pos + k] = from[k];
                pos += len; total += len;
            }
            if (pos - sent >= detail::CHUNK) {
                if (!sink(static_cast<const uint8_t *>(w + sent), pos - sent)) return;
                std::memmove(w, w + pos - detail::HISTORY, detail::HISTORY);
                pos = sent = detail::HISTORY;
            }
        }
    }
    if (pos > sent) sink(static_cast<const uint8_t *>(w + sent), pos - sent);
}

// Streams a raw MFT entry: drops the CRC that ends every 64 KB block (and the
// last one) on the fly, then parses the 8-byte header.
// read: size_t(uint8_t *dst, size_t cap), may return short counts, 0 at EOF.
// Stops after at most max_output decoded bytes. CRCs are verified for blocks
// actually read; a prefix decode does not validate unread blocks.
template <class Table = detail::FastTable, class Read, class Sink>
void decompress_entry_stream(Read &&read, Sink &&sink, size_t max_output = SIZE_MAX,
                             CrcPolicy crc_policy = CrcPolicy::Verify) {
    std::vector<uint8_t> block(detail::CHUNK);
    size_t have = 0, off = 0;
    auto payload = [&](uint8_t *out, size_t cap) -> size_t {
        if (off == have) {
            size_t n = 0;
            while (n < block.size()) {
                const size_t cap = block.size() - n;
                size_t got = read(block.data() + n, cap);
                if (got > cap) throw decode_error("invalid stream read count");
                if (!got) break;
                n += got;
            }
            if (!n) return 0;
            validate_crc_block(std::span<const uint8_t>(block.data(), n), crc_policy);
            have = n - 4; off = 0;
            if (have % 4) throw decode_error("unaligned Method 0 payload");
        }
        size_t k = std::min(cap, have - off);
        std::memcpy(out, block.data() + off, k);
        off += k;
        return k;
    };
    uint8_t h[8];
    for (size_t n = 0; n < 8;) {
        size_t got = payload(h + n, 8 - n);
        if (!got) throw decode_error("input too small to contain the 8-byte header");
        n += got;
    }
    size_t size = uint32_t(h[4]) | uint32_t(h[5]) << 8 | uint32_t(h[6]) << 16 | uint32_t(h[7]) << 24;
    if (size == 0) return;
    decompress_method0_stream<Table>(payload, std::min(size, max_output), sink);
}

// One-shot wrapper for a bare, dword-aligned Method 0 bitstream.
inline std::vector<uint8_t> decompress_method0(std::span<const uint8_t> comp, size_t output_size) {
    if (comp.size() % 4) throw decode_error("unaligned Method 0 bitstream");
    size_t at = 0;
    auto src = [&](uint8_t *dst, size_t cap) {
        size_t n = std::min(cap, comp.size() - at);
        if (n) std::memcpy(dst, comp.data() + at, n);
        at += n;
        return n;
    };
    std::vector<uint8_t> out;
    out.reserve(output_size);
    decompress_method0_stream(src, output_size, [&](const uint8_t *p, size_t n) {
        out.insert(out.end(), p, p + n);
        return true;
    });
    return out;
}

// Removes the CRC that ends every 0x10000-byte block and the entry. O(n).
inline std::vector<uint8_t> strip_crc32(std::span<const uint8_t> raw,
                                        CrcPolicy crc_policy = CrcPolicy::Verify) {
    validate_crc_framing(raw, crc_policy);
    std::vector<uint8_t> data;
    data.reserve(crc_stripped_size(raw.size()));
    for (size_t at = 0; at < raw.size(); at += 0x10000) {
        size_t n = std::min<size_t>(0x10000, raw.size() - at);
        if (n > 4) data.insert(data.end(), raw.begin() + at, raw.begin() + at + n - 4);
    }
    return data;
}

// ---- fastest path: whole entry already in memory ----------------------------
// CRCs are verified in-place before decoding; there is no stripped input copy.
// The bit reader steps over checksums and writes directly to the result.

namespace detail {

class EntryBits {                        // raw MFT entry bytes, CRCs included
public:
    EntryBits(std::span<const uint8_t> raw, size_t skip_bytes) : raw_(raw) {
        next_block();
        p_ += std::min(skip_bytes, size_t(end_ - p_));
    }
    uint32_t peek32() {                  // keeps >= 32 bits, left-aligned
        if (bits_ < 32) {
            uint32_t w = 0;
            if (end_ - p_ >= 4 || next_block()) {
                w = uint32_t(p_[0]) | uint32_t(p_[1]) << 8 | uint32_t(p_[2]) << 16 | uint32_t(p_[3]) << 24;
                p_ += 4;
            } else {
                return static_cast<uint32_t>(acc_ >> 32);
            }
            acc_ |= uint64_t(w) << (32 - bits_);
            bits_ += 32;
        }
        return static_cast<uint32_t>(acc_ >> 32);
    }
    void skip(int n) {
        if (n > bits_) throw decode_error("truncated input");
        acc_ <<= n; bits_ -= n;
    }
    uint32_t read(int n) {
        if (n == 0) return 0;
        uint32_t v = peek32() >> (32 - n);
        skip(n);
        return v;
    }
private:
    bool next_block() {
        if (at_ >= raw_.size()) return false;
        size_t n = std::min<size_t>(CHUNK, raw_.size() - at_);
        p_ = raw_.data() + at_;
        end_ = p_ + (n > 4 ? (n - 4) & ~size_t{3} : 0);
        at_ += n;
        return end_ - p_ >= 4;
    }
    std::span<const uint8_t> raw_;
    size_t at_ = 0;
    const uint8_t *p_ = nullptr, *end_ = nullptr;
    uint64_t acc_ = 0;
    int bits_ = 0;
};

} // namespace detail

// Raw MFT entry of a compressed file -> its first min(size, max_output) bytes.
inline std::vector<uint8_t> decompress_entry(std::span<const uint8_t> raw, size_t max_output = SIZE_MAX,
                                             CrcPolicy crc_policy = CrcPolicy::Verify) {
    if (raw.size() < 12) throw decode_error("input too small to contain the Method 0 header");
    validate_crc_framing(raw, crc_policy);
    if (crc_stripped_size(raw.size()) % 4) throw decode_error("unaligned Method 0 payload");
    if (raw.size() == 12 && raw[4] == 0 && raw[5] == 0 && raw[6] == 0 && raw[7] == 0)
        return {}; // zero-size auxiliary record, no bitstream
    if (raw.size() < 16) throw decode_error("missing Method 0 bitstream");
    const size_t size = std::min<size_t>(
        uint32_t(raw[4]) | uint32_t(raw[5]) << 8 | uint32_t(raw[6]) << 16 | uint32_t(raw[7]) << 24, max_output);

    detail::EntryBits br(raw, 8);
    if (br.read(4) != 0) throw decode_error("expected Method 0");
    const uint32_t min_match = br.read(4) + 1;

    std::vector<uint8_t> out(size + 8);  // +8: room for word-sized match copies
    uint8_t *const o = out.data();
    size_t pos = 0;
    auto lit = std::make_unique<detail::FastTable>(), dst = std::make_unique<detail::FastTable>();

    while (pos < size) {
        lit->build(br);
        dst->build(br);
        const uint32_t n = (br.read(4) + 1u) << 12;
        detail::EntryBits b = br;        // local copy stays in registers
        for (uint32_t i = 0; i < n && pos < size; ++i) {
            const uint32_t sym = lit->decode(b);
            if (sym < 0x100) { o[pos++] = uint8_t(sym); continue; }
            const uint32_t li = sym - 256;
            if (li >= 32) throw decode_error("bad length code");
            size_t len = detail::LEN_BASE[li] + b.read(detail::LEN_EXTRA[li]) + min_match;
            const uint32_t d = dst->decode(b);
            if (d >= 32) throw decode_error("bad distance code");
            const size_t dist = size_t(detail::DIST_BASE[d]) + b.read(detail::DIST_EXTRA[d]) + 1;
            if (dist > pos || dist > detail::HISTORY) throw decode_error("back-reference out of range");
            len = std::min(len, size - pos);
            uint8_t *to = o + pos;
            const uint8_t *from = to - dist;
            if (dist >= 8)
                for (size_t k = 0; k < len; k += 8) std::memcpy(to + k, from + k, 8);
            else
                for (size_t k = 0; k < len; ++k) to[k] = from[k];
            pos += len;
        }
        br = b;
    }
    out.resize(size);
    return out;
}

// Any MFT entry -> plaintext. This is what callers should use.
inline std::vector<uint8_t> decode_entry(std::span<const uint8_t> raw, bool compressed,
                                         size_t max_output = SIZE_MAX,
                                         CrcPolicy crc_policy = CrcPolicy::Verify) {
    if (compressed) return decompress_entry(raw, max_output, crc_policy);
    std::vector<uint8_t> data = strip_crc32(raw, crc_policy);
    if (data.size() > max_output) data.resize(max_output);
    return data;
}

// Whole-entry adapter for either streaming Huffman table. Validate *all*
// framing first, even when the caller asks for only a prefix, so Verify has
// the same semantics as the optimized in-memory decoder.
template <class Table>
inline std::vector<uint8_t> decode_streamed_entry(std::span<const uint8_t> raw,
                                                  size_t max_output, CrcPolicy crc_policy) {
    if (raw.size() < 12) throw decode_error("input too small to contain the Method 0 header");
    validate_crc_framing(raw, crc_policy);
    if (crc_stripped_size(raw.size()) % 4) throw decode_error("unaligned Method 0 payload");
    if (raw.size() == 12 && raw[4] == 0 && raw[5] == 0 && raw[6] == 0 && raw[7] == 0)
        return {}; // zero-size auxiliary record, no bitstream
    if (raw.size() < 16) throw decode_error("missing Method 0 bitstream");
    size_t pos = 0;
    std::vector<uint8_t> out;
    decompress_entry_stream<Table>([&](uint8_t* dst, size_t cap) {
        size_t n = std::min(cap, raw.size() - pos);
        if (n) std::memcpy(dst, raw.data() + pos, n);
        pos += n;
        return n;
    }, [&](const uint8_t* data, size_t n) {
        out.insert(out.end(), data, data + n);
        return true;
    }, max_output, CrcPolicy::Ignore); // already verified above; still strip framing
    return out;
}

// Explicit per-call options. The original low-level overloads above keep their
// verified defaults, including callers that self-verify newly encoded files.
inline std::vector<uint8_t> decode_entry(std::span<const uint8_t> raw, bool compressed,
                                         size_t max_output, DecodeOptions options) {
    if (!compressed) return decode_entry(raw, false, max_output, options.crc);
    switch (options.decoder) {
    case Method0Decoder::Fast:
        return decompress_entry(raw, max_output, options.crc);
    case Method0Decoder::Streaming:
        return decode_streamed_entry<detail::FastTable>(raw, max_output, options.crc);
    case Method0Decoder::Reference:
        return decode_streamed_entry<detail::ReferenceTable>(raw, max_output, options.crc);
    case Method0Decoder::Compare: {
        auto fast = decompress_entry(raw, max_output, options.crc);
        // Fast already applied the requested CRC policy. Reference independently
        // decodes the bitstream using sorted codes and a sliding history window.
        auto reference = decode_streamed_entry<detail::ReferenceTable>(raw, max_output, CrcPolicy::Ignore);
        if (fast != reference) {
            const auto diff = std::mismatch(fast.begin(), fast.end(), reference.begin(), reference.end());
            throw decode_error("Method 0 decoder mismatch at output byte " +
                               std::to_string(diff.first - fast.begin()));
        }
        return fast;
    }
    }
    throw decode_error("unknown Method 0 decoder");
}

// FileArchive.cpp's auxiliary-record area, not a codec enum. The fixed
// eight-byte API above remains available for old loose dumps/forced recovery.
inline constexpr uint16_t ARCHIVE_EXTRA_DECODED_SIZE = 0x8001;
inline constexpr uint16_t ARCHIVE_EXTRA_IGNORED = 0x8002;
struct ArchivePayloadInfo {
    size_t extra_bytes = 0;
    size_t stripped_size = 0;   // includes auxiliary bytes
    size_t payload_size = 0;    // excludes auxiliary bytes and CRCs
    size_t decoded_size = 0;
    bool compressed = false;
    int method = -1;           // -1 = stored, 0 = Method 0
};

inline uint16_t archive_le16(const uint8_t* p) noexcept {
    return uint16_t(p[0]) | uint16_t(p[1]) << 8;
}
inline uint32_t archive_le32(const uint8_t* p) noexcept {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 |
           uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

// Structural inspection; does not verify checksums or decompress. `raw` must
// contain the complete allocation. The client parses extras in its first
// CRC-stripped block (FileArchive.cpp at 0x140DCBB55 in the audited EXE).
inline ArchivePayloadInfo inspect_archive_payload(std::span<const uint8_t> raw,
                                                   uint16_t extra_bytes) {
    ArchivePayloadInfo info;
    info.extra_bytes = extra_bytes;
    info.stripped_size = crc_stripped_size(raw.size());
    const size_t first_block_size = std::min(raw.size(), DAT_BLOCK_SIZE);
    const size_t first_content_size = first_block_size >= 4 ? first_block_size - 4 : 0;
    if ((!raw.empty() && first_block_size < 4) ||
        (raw.size() % DAT_BLOCK_SIZE && raw.size() % DAT_BLOCK_SIZE < 4))
        throw decode_error("invalid DAT CRC32C block size");
    if (extra_bytes > first_content_size)
        throw decode_error("Archive3 extraBytes exceeds first CRC-stripped block");
    uint32_t decoded_size = 0;
    for (size_t at = 0; at < extra_bytes;) {
        const size_t left = extra_bytes - at;
        if (left < 4) throw decode_error("truncated Archive3 extra record");
        const uint16_t size = archive_le16(raw.data() + at);
        const uint16_t type = archive_le16(raw.data() + at + 2);
        if (size < 4 || size > left)
            throw decode_error("invalid Archive3 extra record size");
        if (type == ARCHIVE_EXTRA_DECODED_SIZE || type == ARCHIVE_EXTRA_IGNORED) {
            if (size != 8) throw decode_error("invalid Archive3 known extra record size");
            if (type == ARCHIVE_EXTRA_DECODED_SIZE)
                decoded_size = archive_le32(raw.data() + at + 4);
            at += size;
        } else if (type < 0x8000) {
            // Audited client advances twice for this branch (0x140DCBBAD and
            // 0x140DCBBD6). Do not assume standard single-stride TLV semantics.
            // Bounds and positive progress are defensive checks; retail samples
            // of these optional records have not yet been observed here.
            if (size_t(size) * 2 > left)
                throw decode_error("invalid Archive3 optional extra record stride");
            at += size_t(size) * 2;
        } else {
            throw decode_error("unsupported Archive3 critical extra record type " +
                               std::to_string(type));
        }
    }
    info.payload_size = info.stripped_size - extra_bytes;
    // Zero size (including absent 0x8001) selects the stored path.
    info.compressed = decoded_size != 0;
    info.decoded_size = info.compressed ? decoded_size : info.payload_size;
    if (info.compressed) {
        if (info.payload_size < 4 || info.payload_size % 4)
            throw decode_error("invalid Archive3 compressed bitstream length");
        // The codec header is a LE word consumed MSB-first. Map logical
        // offsets through the CRC framing, even if the word spans a boundary.
        uint32_t word = 0;
        for (size_t i = 0; i < 4; ++i) {
            const size_t logical = size_t(extra_bytes) + i;
            const size_t physical = logical / DAT_PAYLOAD_SIZE * DAT_BLOCK_SIZE +
                                    logical % DAT_PAYLOAD_SIZE;
            word |= uint32_t(raw[physical]) << (8 * i);
        }
        info.method = int(word >> 28);
    }
    return info;
}

// Native DAT selection: validate the MFT-declared extra area, then dispatch.
// CmpDecompress's general delta method is not an ordinary archive asset codec.
// Reject nonzero methods rather than handing delta data to the Method 0 reader.
inline std::vector<uint8_t> decode_archive_payload(std::span<const uint8_t> raw,
                                                   uint16_t extra_bytes,
                                                   size_t max_output = SIZE_MAX,
                                                   DecodeOptions options = {}) {
    validate_crc_framing(raw, options.crc);
    // All checksums have been checked, including those after a prefix decode.
    options.crc = CrcPolicy::Ignore;
    const auto info = inspect_archive_payload(raw, extra_bytes);
    if (!info.compressed) {
        auto data = strip_crc32(raw, options.crc);
        data.erase(data.begin(), data.begin() + info.extra_bytes);
        if (data.size() > max_output) data.resize(max_output);
        return data;
    }
    if (info.method != 0)
        throw decode_error("unsupported Archive3 compression method " +
                           std::to_string(info.method));
    // Most retail rows have the single 8-byte record. Retain the optimized,
    // CRC-aware no-copy bit reader and all selectable decoder backends.
    if (extra_bytes == 8) return decode_entry(raw, true, max_output, options);
    auto data = strip_crc32(raw, options.crc);
    const auto bits = std::span<const uint8_t>(data).subspan(info.extra_bytes);
    const size_t output_size = std::min(info.decoded_size, max_output);
    auto run = [&]<class Table>() {
        size_t at = 0;
        std::vector<uint8_t> out;
        auto source = [&](uint8_t* dst, size_t cap) {
            const size_t n = std::min(cap, bits.size() - at);
            if (n) std::memcpy(dst, bits.data() + at, n);
            at += n;
            return n;
        };
        decompress_method0_stream<Table>(source, output_size, [&](const uint8_t* p, size_t n) {
            out.insert(out.end(), p, p + n);
            return true;
        });
        return out;
    };
    switch (options.decoder) {
    case Method0Decoder::Fast: // variable-header path uses streaming FastTable
    case Method0Decoder::Streaming: return run.template operator()<detail::FastTable>();
    case Method0Decoder::Reference: return run.template operator()<detail::ReferenceTable>();
    case Method0Decoder::Compare: {
        auto fast = run.template operator()<detail::FastTable>();
        auto reference = run.template operator()<detail::ReferenceTable>();
        if (fast != reference) throw decode_error("Method 0 decoder mismatch in Archive3 payload");
        return fast;
    }
    }
    throw decode_error("unknown Method 0 decoder");
}

// Application-facing policy, implemented in gw2dat.cpp (one shared state even
// when native/extract/render are built as separate DLLs). Each call snapshots
// the policy atomically. Header-only callers can keep using decode_entry().
DecodeOptions archive_decode_options() noexcept;
void set_archive_decode_options(DecodeOptions options) noexcept;
// Explicit legacy/recovery interface; never derive `compressed` from MFT extraBytes.
std::vector<uint8_t> decode_archive_bytes(std::span<const uint8_t> raw, bool compressed,
                                          size_t max_output = SIZE_MAX);
inline std::vector<uint8_t> decode_archive_payload_with_policy(std::span<const uint8_t> raw,
                                                               uint16_t extra_bytes,
                                                               size_t max_output = SIZE_MAX) {
    return decode_archive_payload(raw, extra_bytes, max_output, archive_decode_options());
}

} // namespace castlemist::cmp

#endif // GW2CMP_DECOMPRESS_METHOD0_HPP
