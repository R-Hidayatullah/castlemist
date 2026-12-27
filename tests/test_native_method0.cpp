/// @file
/// @brief Round-trip tests for the dat's "method 0" codec (Huffman + LZ77).
///
/// Method 0 is ArenaNet's own codec, recovered from CmpDecompress_Method0_Inflate
/// in the client. There is no reference implementation to diff against, so the
/// encoder is the test oracle: anything the encoder produces must survive the
/// decoder unchanged, and the decoder is the half that was validated against
/// every entry in a real Gw2.dat.
///
/// The cases below cover the shapes that historically broke it -- inputs with a
/// single distinct symbol (degenerate Huffman table), long runs that stress the
/// LZ77 match window, and payloads that cross the 0xFFFC-byte CRC framing
/// stride, where a checksum word lands mid-bitstream.

#include "test_framework.h"

#include "castlemist/native/cmp_compress_method0.hpp"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <cstdint>
#include <random>
#include <span>
#include <vector>

namespace {

/// @brief Compress @p input as an on-disk entry and decompress it back.
std::vector<uint8_t> round_trip(const std::vector<uint8_t>& input) {
    std::vector<uint8_t> entry = castlemist::cmp::compress_entry(input);
    return castlemist::cmp::decompress_entry(entry);
}

/// @brief Deterministic pseudo-random bytes; a fixed seed keeps failures reproducible.
std::vector<uint8_t> noise(size_t n, uint32_t seed) {
    std::mt19937 rng(seed);
    std::vector<uint8_t> out(n);
    for (uint8_t& b : out) b = static_cast<uint8_t>(rng() & 0xFF);
    return out;
}

} // namespace

CM_TEST(method0, round_trip_text) {
    std::vector<uint8_t> in;
    const char* line = "the quick brown fox jumps over the lazy dog. ";
    for (int i = 0; i < 64; ++i)
        for (const char* p = line; *p; ++p) in.push_back(static_cast<uint8_t>(*p));

    CHECK_EQ(round_trip(in), in);
}

CM_TEST(method0, round_trip_single_symbol) {
    // One distinct symbol means every code length is equal, which is exactly the
    // case where the code-length table degenerates. The decoder reads such a
    // symbol in zero bits; get this wrong and the output is empty, not corrupt.
    std::vector<uint8_t> in(4096, 0x00);
    CHECK_EQ(round_trip(in), in);
}

CM_TEST(method0, round_trip_incompressible) {
    // Random data has no matches to find: the encoder falls back to literals
    // and the entry ends up larger than its input. That is allowed.
    std::vector<uint8_t> in = noise(8192, 0xC0FFEE);
    CHECK_EQ(round_trip(in), in);
}

CM_TEST(method0, round_trip_long_runs) {
    // Runs longer than the maximum match length force the matcher to emit
    // back-to-back copies whose distances stay inside the 40 KB window.
    std::vector<uint8_t> in;
    for (int block = 0; block < 16; ++block)
        in.insert(in.end(), 2048, static_cast<uint8_t>(block));

    CHECK_EQ(round_trip(in), in);
}

CM_TEST(method0, round_trip_across_crc_stride) {
    // The dat interleaves a CRC32C word every 0xFFFC content bytes. A payload
    // this size puts at least one checksum in the middle of the bitstream, so
    // the framing has to be stripped before the Huffman decoder ever sees it.
    std::vector<uint8_t> in = noise(0x30000, 0x5EED);
    std::vector<uint8_t> entry = castlemist::cmp::compress_entry(in);

    CHECK(entry.size() > 0xFFFC);
    CHECK_EQ(castlemist::cmp::decompress_entry(entry), in);
}

CM_TEST(method0, empty_input) {
    std::vector<uint8_t> in;
    CHECK_EQ(round_trip(in), in);
}

CM_TEST(method0, framing_is_the_inverse_of_stripping) {
    std::vector<uint8_t> content = noise(0x25000, 0xABCD);
    std::vector<uint8_t> framed = castlemist::cmp::add_crc32_framing(content);

    // One CRC word per full stride plus one trailing word.
    CHECK(framed.size() > content.size());
    CHECK_EQ(castlemist::cmp::strip_crc32(framed), content);
}

CM_TEST(method0, truncated_entry_is_rejected) {
    // A header-sized read is the first thing decompress_entry does; short input
    // must raise rather than walk off the end of the buffer.
    std::vector<uint8_t> tiny{0x08, 0x00, 0x00};
    bool threw = false;
    try {
        castlemist::cmp::decompress_entry(tiny);
    } catch (const castlemist::cmp::decode_error&) {
        threw = true;
    }
    CHECK(threw);
}

CM_TEST(method0, crc32c_and_framing_boundaries) {
    using namespace castlemist::cmp;
    const uint8_t data[] = {'1','2','3','4','5','6','7','8','9'};
    CHECK_EQ(crc32c(data, sizeof data), 0xE3069283u);
    CHECK_EQ(crc_stripped_size(0), size_t(0));
    CHECK_EQ(crc_stripped_size(4), size_t(0));
    CHECK_EQ(crc_stripped_size(65536), size_t(65532));
    CHECK_EQ(crc_stripped_size(65636), size_t(65628));
    CHECK_EQ(crc_stripped_size(131072), size_t(131064));
    for (size_t n : {size_t(1), size_t(65532), size_t(65533), size_t(131064)}) {
        auto input = noise(n, 123);
        auto raw = add_crc32_framing(input);
        CHECK_EQ(crc_stripped_size(raw.size()), input.size());
        CHECK_EQ(decode_entry(raw, false), input);
    }
}

CM_TEST(method0, bad_crc_rejected_even_for_prefix) {
    using namespace castlemist::cmp;
    auto input = noise(0x30000, 0xCAFE);
    const auto raw = compress_entry(input);
    for (size_t at : {size_t(65532), raw.size() - 1}) {
        auto damaged = raw;
        damaged[at] ^= 1;
        bool threw = false;
        try { (void)decompress_entry(damaged, 32); }
        catch (const decode_error&) { threw = true; }
        CHECK(threw);
        CHECK_EQ(decompress_entry(damaged, SIZE_MAX, CrcPolicy::Ignore), input);
    }
}

CM_TEST(method0, short_stream_reads_and_prefixes) {
    using namespace castlemist::cmp;
    auto input = noise(200000, 0x1234);
    auto raw = compress_entry(input);
    for (size_t limit : {size_t(1), size_t(65537), input.size()}) {
        size_t pos = 0;
        std::vector<uint8_t> streamed;
        decompress_entry_stream([&](uint8_t* dst, size_t cap) {
            const size_t n = std::min({cap, size_t(997), raw.size() - pos});
            if (n) std::memcpy(dst, raw.data() + pos, n);
            pos += n; return n;
        }, [&](const uint8_t* p, size_t n) {
            streamed.insert(streamed.end(), p, p + n); return true;
        }, limit);
        CHECK_EQ(streamed, std::vector<uint8_t>(input.begin(), input.begin() + limit));
        CHECK_EQ(decompress_entry(raw, limit), streamed);
    }
    raw.back() ^= 1;
    size_t pos = 0;
    bool threw = false;
    try {
        decompress_entry_stream([&](uint8_t* dst, size_t cap) {
            const size_t n = std::min(cap, raw.size() - pos);
            if (n) std::memcpy(dst, raw.data() + pos, n);
            pos += n; return n;
        }, [](const uint8_t*, size_t) { return true; });
    } catch (const decode_error&) { threw = true; }
    CHECK(threw);
}

CM_TEST(method0, lookahead_may_not_consume_missing_bits) {
    using namespace castlemist::cmp;
    const std::vector<uint8_t> word(4, 0);
    auto raw = add_crc32_framing(std::vector<uint8_t>{8,0,0,0,1,0,0,0,0,0,0,0});
    bool threw = false;
    try { (void)decompress_entry(raw); } catch (const decode_error&) { threw = true; }
    CHECK(threw);
    detail::EntryBits entry_bits(raw, 8);
    entry_bits.read(31);
    CHECK_EQ(entry_bits.peek32(), 0u);
    CHECK_EQ(entry_bits.read(1), 0u);
    threw = false;
    try { entry_bits.read(1); } catch (const decode_error&) { threw = true; }
    CHECK(threw);
    size_t pos = 0;
    auto source = [&](uint8_t* dst, size_t cap) {
        const size_t n = std::min(cap, word.size() - pos);
        if (n) std::memcpy(dst, word.data() + pos, n);
        pos += n; return n;
    };
    detail::StreamBits<decltype(source)> bits(source);
    bits.read(31);
    CHECK_EQ(bits.peek32(), 0u);
    CHECK_EQ(bits.read(1), 0u);
    threw = false;
    try { bits.read(1); } catch (const decode_error&) { threw = true; }
    CHECK(threw);
}

CM_TEST(method0, canonical_codes_up_to_31_bits) {
    using namespace castlemist::cmp;
    // Complete prefix alphabet: one code per length 1..30, two at 31.
    std::vector<uint8_t> lengths;
    for (uint8_t n = 1; n <= 31; ++n) lengths.push_back(n);
    lengths.push_back(31);
    detail::BitWriter writer;
    writer.write(0, 4); writer.write(0, 4);
    auto codes = detail::write_table(writer, lengths);
    detail::write_table(writer, {0});
    writer.write(0, 4);
    const std::vector<uint8_t> expected{24,29,30,31,0};
    for (uint8_t sym : expected) writer.write(codes[sym], lengths[sym]);
    auto bits = writer.finish();
    CHECK_EQ(decompress_method0(bits, expected.size()), expected);
    std::vector<uint8_t> payload{8,0,0,0,5,0,0,0};
    payload.insert(payload.end(), bits.begin(), bits.end());
    CHECK_EQ(decompress_entry(add_crc32_framing(payload)), expected);
    for (auto mode : {Method0Decoder::Fast, Method0Decoder::Streaming,
                      Method0Decoder::Reference, Method0Decoder::Compare})
        CHECK_EQ(decode_entry(add_crc32_framing(payload), true, SIZE_MAX,
                              DecodeOptions{mode, CrcPolicy::Verify}), expected);
}

CM_TEST(method0, selectable_decoders_agree) {
    using namespace castlemist::cmp;
    const Method0Decoder modes[] = {Method0Decoder::Fast, Method0Decoder::Streaming,
                                   Method0Decoder::Reference, Method0Decoder::Compare};
    std::vector<uint8_t> repeated(180000);
    for (size_t i = 0; i < repeated.size(); ++i)
        repeated[i] = static_cast<uint8_t>((i / 431) % 17);
    for (const auto& input : {std::vector<uint8_t>{}, std::vector<uint8_t>(4096, 0),
                              noise(0x30000, 0xC0FFEE), repeated}) {
        const auto raw = compress_entry(input);
        for (auto mode : modes) {
            for (auto crc : {CrcPolicy::Verify, CrcPolicy::Ignore}) {
                const DecodeOptions options{mode, crc};
                CHECK_EQ(decode_entry(raw, true, SIZE_MAX, options), input);
                const size_t n = std::min(input.size(), size_t(65537));
                CHECK_EQ(decode_entry(raw, true, n, options),
                         std::vector<uint8_t>(input.begin(), input.begin() + n));
            }
        }
    }
}

CM_TEST(method0, selectable_decoders_crc_policy_and_truncation) {
    using namespace castlemist::cmp;
    const auto input = noise(0x30000, 0x1234);
    auto compressed = compress_entry(input);
    auto stored = add_crc32_framing(input);
    // Damage only the final checksum, not compressed content. Even prefix
    // reads with Verify must reject this unread-at-decode-time block.
    compressed.back() ^= 1;
    stored.back() ^= 1;
    auto truncated = add_crc32_framing(std::vector<uint8_t>{8,0,0,0,1,0,0,0,0,0,0,0});
    for (auto mode : {Method0Decoder::Fast, Method0Decoder::Streaming,
                      Method0Decoder::Reference, Method0Decoder::Compare}) {
        for (bool is_compressed : {false, true}) {
            const auto& raw = is_compressed ? compressed : stored;
            bool threw = false;
            try { (void)decode_entry(raw, is_compressed, 16, DecodeOptions{mode, CrcPolicy::Verify}); }
            catch (const decode_error&) { threw = true; }
            CHECK(threw);
            CHECK_EQ(decode_entry(raw, is_compressed, SIZE_MAX, DecodeOptions{mode, CrcPolicy::Ignore}), input);
        }
        for (auto crc : {CrcPolicy::Verify, CrcPolicy::Ignore}) {
            bool threw = false;
            try { (void)decode_entry(truncated, true, SIZE_MAX, DecodeOptions{mode, crc}); }
            catch (const decode_error&) { threw = true; }
            CHECK(threw);
        }
    }
}

CM_TEST(method0, application_policy_does_not_override_low_level_defaults) {
    using namespace castlemist::cmp;
    struct Restore {
        DecodeOptions options = archive_decode_options();
        ~Restore() { set_archive_decode_options(options); }
    } restore;
    auto input = noise(4096, 0x1234);
    auto raw = compress_entry(input);
    raw.back() ^= 1;
    for (auto mode : {Method0Decoder::Fast, Method0Decoder::Streaming,
                      Method0Decoder::Reference, Method0Decoder::Compare}) {
        set_archive_decode_options({mode, CrcPolicy::Ignore});
        CHECK(archive_decode_options().decoder == mode);
        CHECK(archive_decode_options().crc == CrcPolicy::Ignore);
        CHECK_EQ(decode_archive_bytes(raw, true), input);
        bool threw = false;
        try { (void)decode_entry(raw, true); } catch (const decode_error&) { threw = true; }
        CHECK(threw); // encoder / index / other strict callers remain strict
    }
    set_archive_decode_options({Method0Decoder::Compare, CrcPolicy::Verify});
    bool threw = false;
    try { (void)decode_archive_bytes(raw, true); } catch (const decode_error&) { threw = true; }
    CHECK(threw);
}

CM_TEST(method0, native_archive_selection_and_writer_header) {
    using namespace castlemist::cmp;
    const auto input = noise(0x22000, 0x1234);
    auto raw = compress_entry(input);
    CHECK_EQ(archive_le32(raw.data()), 0x80010008u);
    auto info = inspect_archive_payload(raw, 8);
    CHECK(info.compressed);
    CHECK_EQ(info.method, 0);
    CHECK_EQ(info.decoded_size, input.size());
    CHECK_EQ(info.payload_size, crc_stripped_size(raw.size()) - 8);
    for (auto mode : {Method0Decoder::Fast, Method0Decoder::Streaming,
                      Method0Decoder::Reference, Method0Decoder::Compare}) {
        CHECK_EQ(decode_archive_payload(raw, 8, SIZE_MAX, {mode, CrcPolicy::Verify}), input);
        CHECK_EQ(decode_archive_payload(raw, 8, 101, {mode, CrcPolicy::Verify}),
                 std::vector<uint8_t>(input.begin(), input.begin()+101));
    }
    CHECK_EQ(decode_archive_payload(compress_entry({}), 8), std::vector<uint8_t>{});
    // Even bytes that look like a compression header are stored when extraBytes=0.
    auto stored = strip_crc32(raw);
    CHECK_EQ(decode_archive_payload(raw, 0), stored);
    // A metadata-only 0x8002 record is not a compression signal.
    std::vector<uint8_t> payload{8,0,2,0x80,1,2,3,4};
    payload.insert(payload.end(), input.begin(), input.end());
    raw = add_crc32_framing(payload);
    info = inspect_archive_payload(raw, 8);
    CHECK(!info.compressed); CHECK_EQ(info.method, -1);
    CHECK_EQ(info.decoded_size, input.size());
    CHECK_EQ(decode_archive_payload(raw, 8), input);
}

CM_TEST(method0, native_archive_variable_headers_and_crc) {
    using namespace castlemist::cmp;
    auto input = noise(0x22000, 0x9876);
    auto content = strip_crc32(compress_entry(input));
    // Ignored known record before and after the decoded-size record.
    content.insert(content.begin(), {8,0,2,0x80,9,8,7,6});
    content.insert(content.begin()+16, {8,0,2,0x80,5,4,3,2});
    auto raw = add_crc32_framing(content);
    CHECK_EQ(inspect_archive_payload(raw,24).decoded_size,input.size());
    for(auto mode : {Method0Decoder::Fast, Method0Decoder::Streaming,
                     Method0Decoder::Reference, Method0Decoder::Compare}) {
        CHECK_EQ(decode_archive_payload(raw,24,SIZE_MAX,{mode,CrcPolicy::Verify}),input);
        CHECK_EQ(decode_archive_payload(raw,24,137,{mode,CrcPolicy::Verify}),
                 std::vector<uint8_t>(input.begin(),input.begin()+137));
    }
    raw.back() ^= 1;
    bool threw=false;
    try { (void)decode_archive_payload(raw,24,10); } catch(const decode_error&) { threw=true; }
    CHECK(threw);
    CHECK_EQ(decode_archive_payload(raw,24,SIZE_MAX,{Method0Decoder::Compare,CrcPolicy::Ignore}),input);
    // Low type uses double stride in this client, not ordinary TLV skipping.
    std::vector<uint8_t> optional{4,0,0,0,0,0,0,0,'P','F'};
    CHECK_EQ(decode_archive_payload(add_crc32_framing(optional),8),(std::vector<uint8_t>{'P','F'}));
}

CM_TEST(method0, native_archive_rejects_invalid_auxiliary_records_and_methods) {
    using namespace castlemist::cmp;
    auto rejects=[](const std::vector<uint8_t>& content,uint16_t extra){
        try { (void)decode_archive_payload(add_crc32_framing(content),extra); }
        catch(const decode_error&) { return true; }
        return false;
    };
    CHECK(rejects({0,0,0,0},4));
    CHECK(rejects({8,0,1,0x80},4));
    CHECK(rejects({4,0,1,0x80},4));
    CHECK(rejects({8,0,3,0x80,0,0,0,0},8));
    CHECK(rejects({4,0,0,0},4)); // optional stride overruns area
    CHECK(rejects({8,0,2,0x80,0,0,0,0},9));
    // 0x8001 declares nonzero output, first word's high nibble is Method 1.
    CHECK(rejects({8,0,1,0x80,10,0,0,0,0,0,0,0x10},8));
    CHECK(rejects({8,0,1,0x80,10,0,0,0},8));
    // Old Castlemist's mislabeled fixed-eight header is not a native record.
    CHECK(rejects({8,0,0,0,10,0,0,0,0,0,0,0},8));
}
