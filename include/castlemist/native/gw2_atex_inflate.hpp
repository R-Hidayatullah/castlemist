// gw2_atex_inflate.hpp -- ATEX-family inflate, ported from Gw2-64.exe
// (MD5 c8dd1daa0ba5ce19700dabd5a789fcca, PC platform). C++17, header-only.
//
//   ImgAtex_Decode                 0x140B86B70   container, fill passes, plane copy
//   ImgAtexCommon_DecodeRleBlocks  0x140C213F0   mip flag 0x200 codec
//   ImgDxt_MakeConstantColorBlock  0x140BFAFC0    constant colour fill
//   ImgAtex_MirrorTerrainBorders   0x140B86620   mip flag 0x10
//
// Output is the GPU-ready data the game produces: BC blocks (row-major), or raw
// pixels for the uncompressed formats. It does not convert to RGBA.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace gw2atex {

struct Level { uint32_t width, height, flags; std::vector<uint8_t> data; };
struct Texture {
    int format = 0;            // game GR_FORMAT
    uint32_t width = 0, height = 0;
    bool complete = false;     // game reached its "done" state
    std::vector<Level> levels;
    std::string error; // Reason a partial decode stopped.
};

inline std::array<uint8_t, 8> constant_color_block(uint32_t rgb, bool is_dxt1)
    {
        int v3 = rgb & 0xFF, v4 = (rgb >> 8) & 0xFF, v5 = (rgb >> 16) & 0xFF;
        int v6 = v4 - (v4 >> 6);
        int v7 = (v3 - (v3 >> 5)) >> 3;
        int v8 = v5 >> 5;
        int v9 = 8 * v7 + ((v3 - (v3 >> 5)) >> 5);
        int v31 = v6 >> 2;
        int v32 = (v5 - v8) >> 3;
        int v10 = v7 + 1, v30 = v7;
        int v11 = 4 * (v6 >> 2);
        int v12 = v11 + (v6 >> 6);
        int den1 = ((v7 + 1) >> 2) - v9 + 8 * v7 + 8;
        int v13 = den1 ? 12 * (v3 - v9) / den1 : 0;
        int v14 = (v6 >> 2) + 1;
        int v15 = v32 + 1;
        int den2 = (v14 >> 4) - v12 + 4 + v11;
        int v16 = den2 ? 12 * (v4 - v12) / den2 : 0;
        int den3 = ((v32 + 1) >> 2) - ((v5 - v8) >> 5) + 8;
        int v17 = den3 ? 12 * (v5 - (8 * v32 + ((v5 - v8) >> 5))) / den3 : 0;
        int v18, v19, v20;

        if (v13 < 2)
        {
            v10 = v30;
            v18 = v10;
        }
        else if (v13 >= 6)
        {
            if (v13 >= 0xA)
            {
                v18 = v10;
            }
            else
            {
                v18 = v10;
                v10 = v30;
            }
        }
        else
            v18 = v30;

        if (v16 < 2)
        {
            v14 = v31;
            v19 = v14;
        }
        else if (v16 >= 6)
        {
            if (v16 >= 0xA)
            {
                v19 = v14;
            }
            else
            {
                v19 = v14;
                v14 = v31;
            }
        }
        else
            v19 = v31;

        if (v17 >= 2)
        {
            if (v17 < 6)
                v20 = v32;
            else if (v17 < 0xA)
            {
                v20 = v32 + 1;
                v15 = v32;
            }
            else
                v20 = v15;
        }
        else
        {
            v15 = v32;
            v20 = v15;
        }

        int v22 = (v18 | (32 * (v19 | (v20 << 6)))) & 0xFFFF;
        int v23 = (v10 | (32 * (v14 | (v15 << 6)))) & 0xFFFF;

        int v24 = 0, v25 = 0;
        if (v18 != v10)
        {
            v24 = v13;
            v25 = 1;
            if (v18 != v30)
                v24 = 12 - v13;
        }
        if (v19 != v14)
        {
            if (v19 != v31)
                v16 = 12 - v16;
            v24 += v16;
            ++v25;
        }
        if (v20 != v15)
        {
            if (v20 != v32)
                v17 = 12 - v17;
            v24 += v17;
            ++v25;
        }
        if (v25)
            v24 = (v24 + (v25 >> 1)) / v25;

        int v26 = (is_dxt1 && ((v24 - 5 >= 0 && v24 - 5 <= 1) || v25 == 0)) ? 1 : 0;
        if (v25 == 0 && !v26)
        {
            if (v23 == 0xFFFF)
            {
                v24 = 12;
                v22 = (v22 - 1) & 0xFFFF;
            }
            else
            {
                v24 = 0;
                v23 = (v23 + 1) & 0xFFFF;
            }
        }
        if (v26 != (v22 <= v23 ? 1 : 0))
        {
            int t = v22;
            v22 = v23;
            v23 = t;
            v24 = 12 - v24;
        }

        int v21 = 0;
        if (!v26)
        {
            if (v24 >= 2)
            {
                if (v24 < 6)
                    v21 = 2;
                else
                {
                    v21 = 1;
                    if (v24 < 0xA)
                        v21 = 3;
                }
            }
        }
        else
            v21 = 2;

        uint32_t idx = (uint32_t)(v21 | (4 * v21) | (16 * (v21 | (4 * v21))));
        idx = (idx | (idx << 8)) & 0xFFFF;
        idx = (idx | (idx << 16));
        std::array<uint8_t, 8> out{};
        out[0] = v22 & 0xFF;
        out[1] = (v22 >> 8) & 0xFF;
        out[2] = v23 & 0xFF;
        out[3] = (v23 >> 8) & 0xFF;
        out[4] = idx & 0xFF;
        out[5] = (idx >> 8) & 0xFF;
        out[6] = (idx >> 16) & 0xFF;
        out[7] = (idx >> 24) & 0xFF;
        return out;
    }


inline bool is_magic(const uint8_t* data, size_t size) {
    if (!data || size < 4) return false;
    const uint32_t magic = (uint32_t(data[0]) | uint32_t(data[1]) << 8 |
                            uint32_t(data[2]) << 16 | uint32_t(data[3]) << 24) & 0xFFFFFFF9u;
    return magic == 0x58455441u || magic == 0x58545441u || magic == 0x43455441u ||
           magic == 0x50455441u || magic == 0x55455441u || magic == 0x54455441u;
}

namespace detail {

struct FormatInfo { const char* cc; int fmt; uint32_t caps, bits; };
inline const FormatInfo* find_format(const uint8_t* cc) {
    static const FormatInfo t[] = {
        {"DXT1",22,0x71,4},{"DXT2",23,0xB1,8},{"DXT3",24,0xB1,8},{"DXT4",25,0xB1,8},
        {"DXT5",26,0xB1,8},{"DXTA",27,0xA1,4},{"DXTL",28,0x11,8},{"DXTN",29,0x201,8},
        {"3DCX",30,0x201,8},{"BC5X",31,0x201,8},{"BC7X",32,0xB1,8},
        {"20CU",2,0xB2,32},{"30CU",3,0xB2,32},{"40CU",4,0x12,32},{"50CU",5,0xB2,16},
        {"60CU",6,0x72,16},{"70CU",7,0x12,24},{"80CU",8,0x12,16},{"90CU",9,0x12,16},
        {"01CU",10,0x12,32},{"21CU",13,0x100,16},{"31CU",14,0x100,32},{"41CU",15,0x1A4,16},
        {"51CU",16,0x1A4,8},{"61CU",17,0x1A4,8},{"81CU",18,0x104,8},{"91CU",19,0xA2,8},
        {"12CU",21,0x400,16}};
    for (const auto& f : t) if (!std::memcmp(cc, f.cc, 4)) return &f;
    return nullptr;
}

struct Stream {
    const uint8_t* p; size_t n, pos = 0, high = 0;   // high = game's "bytes consumed"
    uint64_t head = 0; unsigned count = 0;   // MSB-first bit buffer

    const uint8_t* take(size_t k) {
        if (k > n - pos) throw std::runtime_error("ATEX: truncated stream");
        const uint8_t* r = p + pos; pos += k; if (pos > high) high = pos; return r;
    }
    uint32_t u32() {
        const uint8_t* b = take(4);
        return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
    }
    // Refill is LAZY, one dword at a time. This matters: it decides where the
    // byte-aligned section starts.
    void need(unsigned k) {
        if (count < k) { uint64_t w = u32(); head |= w << (32 - count); count += 32; }
    }
    void drop(unsigned k) { head <<= k; count -= k; }
    uint32_t bits(unsigned k) {
        need(k); uint32_t v = uint32_t(head >> (64 - k)); drop(k); return v;
    }
    void align() {                 // hand unread whole dword back, drop the rest
        if (count >= 32) pos -= 4;
        head = 0; count = 0;
    }
};

using Bitmap = std::vector<bool>;

// One constant-fill pass. Run token (ImgAtex_RleHuffTable):
//   "1" -> 1 block, "01" -> 18 blocks, "00xxxx" -> 16 - xxxx blocks.
template <class Fill>
void run_pass(Stream& s, size_t n, const Bitmap& skip, bool two_value, Fill fill) {
    size_t i = 0;
    while (i < n) {
        s.need(6);
        const unsigned top = unsigned(s.head >> 58);
        const unsigned len = top >= 32 ? 1 : top >= 16 ? 2 : 6;
        unsigned run = top >= 32 ? 1 : top >= 16 ? 18 : 17 - top;
        s.need(len + (two_value ? 2 : 1));
        s.drop(len);
        const bool set = s.bits(1) != 0;
        const bool use_value = (two_value && set) ? s.bits(1) != 0 : true;
        while (run && i < n) {
            if (!skip[i]) { if (set) fill(i, use_value); --run; }
            ++i;
        }
        while (i < n && skip[i]) ++i;
    }
}

inline uint32_t ror16(uint32_t v) { return v >> 16 | v << 16; }
inline bool border(size_t i) { return (0xC0000003u >> (i & 31)) & 1; }  // mod 32, as in game

inline void mirror_terrain(uint8_t* surf, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const bool mx = border(i), my = border(i >> 6);
        if (!mx && !my) continue;
        const size_t x = mx ? (i & 63) ^ 3 : i & 63, y = my ? (i >> 6) ^ 3 : i >> 6;
        uint32_t w[4]; std::memcpy(w, surf + 16 * (x + 64 * y), 16);
        if (mx) {
            const uint32_t a = w[0], d = w[3];
            w[1] = a;              // game quirk: second alpha dword = UNmirrored first
            w[0] = (((a >> 8) & 0xF000F0) | (a & 0xF000F00)) >> 4 |
                   (((a & 0xFFFF000F) << 8) | (a & 0xF000F0)) << 4;
            w[3] = ((((d & 0xFF030303) << 4) | (d & 0x0C0C0C0C)) << 2) |
                   ((((d >> 4) & 0x0C0C0C0C) | (d & 0x30303030)) >> 2);
        }
        if (my) {
            const uint32_t t = w[0]; w[0] = ror16(w[1]); w[1] = ror16(t);
            w[3] = w[3] >> 24 | ((w[3] >> 8) & 0xFF00) | ((w[3] << 8) & 0xFF0000) | w[3] << 24;
        }
        std::memcpy(surf + 16 * i, w, 16);
    }
}

// Mip flag 0x200: per-plane 4-entry dictionary of 8-byte halves + runs/literals.
// The whole section is consumed as byte-reversed dwords.
inline void dictionary_codec(Stream& s, int fmt, size_t n, size_t stride,
                             size_t plane1, uint8_t* out) {
    uint8_t q[4]; unsigned have = 0;
    auto byte = [&]() -> uint8_t {
        if (!have) { std::memcpy(q, s.take(4), 4); have = 4; }
        return q[--have];
    };
    const unsigned planes = (fmt == 22 || fmt == 27) ? 1 : 2;
    uint8_t dict[2][4][8] = {};
    for (unsigned p = 0; p < planes; ++p)
        for (auto& entry : dict[p]) for (auto& b : entry) b = byte();

    size_t done[2] = {0, planes == 1 ? n : 0};
    while (done[0] < n || done[1] < n) {
        const unsigned c = byte();
        const size_t len = (c & 8) ? size_t(1) << ((c & 7) + 3) : (c & 7) + 1;
        const unsigned p = (c >> 6) & 1;
        if (c == 0xFF || len > n || done[p] + len > n || ((c & 0x80) && (c & 0x30)))
            throw std::runtime_error("ATEX: bad run code");
        for (size_t k = 0; k < len; ++k, ++done[p]) {
            uint8_t* d = out + p * plane1 + done[p] * stride;
            if (c & 0x80) for (int j = 0; j < 8; ++j) d[j] = byte();
            else std::memcpy(d, dict[p][(c >> 4) & 3], 8);
        }
    }
}

inline void inflate_level(Stream& s, const FormatInfo& f, Level& lv) {
    std::vector<uint8_t>& out = lv.data;
    if (!(f.caps & 1)) {                              // uncompressed: straight copy
        out.resize(size_t(lv.width) * lv.height * (f.bits / 8));
        s.align();
        std::memcpy(out.data(), s.take(out.size()), out.size());
        return;
    }
    const size_t n = size_t((lv.width + 3) / 4) * ((lv.height + 3) / 4);
    const bool A = (f.caps & 0x280) != 0, C = (f.caps & 0x210) != 0, L = f.fmt == 28;
    const size_t color = 8 * (size_t(A) + L);         // offset of second half
    const size_t stride = 8 * (size_t(A) + C + L);
    out.assign(n * stride, 0);
    const uint32_t flags = lv.flags;

    if (flags & 0x200) {
        dictionary_codec(s, f.fmt, n, stride, color, out.data());
        s.head = 0; s.count = 0;
        return;
    }

    Bitmap alpha_done(n), color_done(n);
    const bool terrain = (flags & 0x10) && lv.width == 256 && lv.height == 256 &&
                         (f.fmt == 23 || f.fmt == 24);
    if (terrain)
        for (size_t i = 0; i < n; ++i)
            if (border(i) || border(i >> 6)) alpha_done[i] = color_done[i] = true;

    if ((flags & 1) && C && !A && !L)
        run_pass(s, n, color_done, false, [&](size_t i, bool) {
            std::memset(&out[i * stride + color], 0xFF, 8);
            out[i * stride + color] = 0xFE;           // game stores qword 0xFFFF'FFFF'FFFF'FFFE
            alpha_done[i] = color_done[i] = true;
        });
    if ((flags & 2) && (f.fmt == 23 || f.fmt == 24)) {
        const uint8_t a = uint8_t(s.bits(4) * 0x11);
        run_pass(s, n, color_done, true, [&](size_t i, bool v) {
            std::memset(&out[i * stride], v ? a : 0, 8);
            alpha_done[i] = true;
        });
    }
    if ((flags & 4) && f.fmt >= 25 && f.fmt <= 28) {
        const uint8_t a = uint8_t(s.bits(8));
        run_pass(s, n, color_done, true, [&](size_t i, bool v) {
            uint8_t* d = &out[i * stride];
            std::memset(d, 0, 8);
            if (v) d[0] = d[1] = a;
            alpha_done[i] = true;
        });
    }
    if ((flags & 8) && C) {                           // includes BC7, as the game does
        const uint32_t rgb = s.bits(24) | 0xFF000000u;
        const auto block = constant_color_block(rgb, f.fmt == 22);
        run_pass(s, n, color_done, false, [&](size_t i, bool) {
            std::memcpy(&out[i * stride + color], block.data(), 8);
            color_done[i] = true;
        });
    }

    s.align();
    if (A || L)
        for (size_t i = 0; i < n; ++i)
            if (!alpha_done[i]) std::memcpy(&out[i * stride], s.take(8), 8);
    if (C)
        for (size_t half = 0; half < 8; half += 4)    // all endpoints, then all indices
            for (size_t i = 0; i < n; ++i)
                if (!color_done[i]) std::memcpy(&out[i * stride + color + half], s.take(4), 4);
    if (terrain) mirror_terrain(out.data(), n);
}

}  // namespace detail

// Throws std::runtime_error on input the game would reject or could not finish.
inline Texture inflate(const uint8_t* data, size_t size, size_t* consumed = nullptr,
                       size_t* required = nullptr,   // bytes the game must be given
                       size_t max_levels = 32,
                       bool keep_partial = false) {   // keep whole levels if a later one fails
    if (!is_magic(data, size)) throw std::runtime_error("ATEX: bad magic");
    detail::Stream s{data, size};
    s.u32();
    const detail::FormatInfo* f = detail::find_format(s.take(4));
    if (!f) throw std::runtime_error("ATEX: unsupported format");
    const uint32_t wh = s.u32();
    Texture t; t.format = f->fmt; t.width = wh & 0xFFFF; t.height = wh >> 16;
    if (!t.width || !t.height) throw std::runtime_error("ATEX: zero dimension");
    const uint32_t block = (f->caps & 1) ? 4 : 1;
    uint32_t w = t.width, h = t.height;
    try {
        for (;;) {
            // The section size is only range-checked; sections are read back to back.
            if (s.u32() < 8) throw std::runtime_error("ATEX: bad section size");
            const uint32_t flags = s.u32();
            if (w < block || h < block) break;           // game never decodes sub-block mips
            Level lv{w, h, flags, {}};
            detail::inflate_level(s, *f, lv);
            t.levels.push_back(std::move(lv));
            w >>= 1; h >>= 1;
            if (s.high == size || !w || !h || t.levels.size() >= max_levels) break;
        }
    } catch (const std::runtime_error& e) {
        if (!keep_partial) throw;
        t.error = e.what();
        if (required) *required = s.high;
        if (consumed) *consumed = s.pos;
        return t;                                    // complete == false
    }
    t.complete = true;
    if (required) *required = s.high;
    if (consumed) *consumed = s.pos;              // next section would start here
    return t;
}

}  // namespace gw2atex
