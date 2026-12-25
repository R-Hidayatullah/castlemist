// gw2_atex.hpp -- ArenaNet ATEX/ATEP/... texture decoder, single header (C++20)
//
// Inflate is in gw2_atex_inflate.hpp (verified against Gw2-64.exe ImgAtex_Decode).
// Header-only, no external dependencies. Produces RGBA8888 (row-major, top-left).
//
//   #include "castlemist/native/gw2_atex.hpp"
//   auto tex = castlemist::atex::parse(data, size);          // throws std::runtime_error
//   castlemist::atex::Image img = castlemist::atex::decode(tex, 0);   // mip 0 -> img.rgba (w*h*4)
//
// Supported: DXT1/2/3/4/5, DXTA, DXTL, DXTN, 3DCX, BC5, BC7.
//
#ifndef GW2_ATEX_HPP
#define GW2_ATEX_HPP

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cmath>
#include <array>
#include <algorithm>
#include <vector>
#include <string>
#include <stdexcept>

#include "gw2_atex_inflate.hpp"

namespace castlemist::atex
{

    // ---------------------------------------------------------------------------
    //  Format tables (extracted verbatim from the binary)
    // ---------------------------------------------------------------------------
    inline const char *format_name(int e)
    {
        static const char *N[] = {
            "ARGB32323232F", "ARGB16161616F", "ARGB2101010", "ARGB8888", "XRGB8888",
            "ARGB4444", "ARGB1555", "RGB888", "RGB565", "RGB555", "RG1616", "RG1616F",
            "RG3232F", "R16F", "R32F", "AL88", "AL44", "AL8", "L8", "A8", "P8", "VU88",
            "DXT1", "DXT2", "DXT3", "DXT4", "DXT5", "DXTA", "DXTL", "DXTN", "3DCX", "BC5",
            "BC7", "D24", "SHADOWMAP", "ABGR8888", "R32UINT", "UNKNOWN"};
        return (e >= 0 && e < 38) ? N[e] : "UNKNOWN";
    }

    // s_flags[] @ dword_141C73CF0  (bit0 = block-compressed; 0x210/0x280 select planes)
    inline constexpr uint32_t FORMAT_FLAGS[38] = {
        0xB2, 0xB2, 0xB2, 0xB2, 0x12, 0xB2, 0x72, 0x12, 0x12, 0x12, 0x12, 0x12, 0x12, 0x100,
        0x100, 0x1A4, 0x1A4, 0x1A4, 0x104, 0xA2, 0x78, 0x400, 0x71, 0xB1, 0xB1, 0xB1, 0xB1,
        0xA1, 0x11, 0x201, 0x201, 0x201, 0xB1, 0x00, 0x00, 0xB2, 0x12, 0x00};

    inline int fourcc_to_enum(const uint8_t *f)
    {
        struct M
        {
            char c[4];
            int e;
        };
        static const M m[] = {
            {{'D', 'X', 'T', '1'}, 22}, {{'D', 'X', 'T', '2'}, 23}, {{'D', 'X', 'T', '3'}, 24}, {{'D', 'X', 'T', '4'}, 25}, {{'D', 'X', 'T', '5'}, 26}, {{'D', 'X', 'T', 'A'}, 27}, {{'D', 'X', 'T', 'L'}, 28}, {{'D', 'X', 'T', 'N'}, 29}, {{'3', 'D', 'C', 'X'}, 30}, {{'B', 'C', '5', 'X'}, 31}, {{'B', 'C', '7', 'X'}, 32}};
        for (auto &e : m)
            if (!std::memcmp(f, e.c, 4))
                return e.e;
        return -1;
    }

    // ---------------------------------------------------------------------------
    //  Structures
    // ---------------------------------------------------------------------------
    struct Mip
    {
        int level, width, height, block_w, block_h, bytes_per_block;
        uint32_t flags;
        bool raw;
        std::vector<uint8_t> surface;
    };
    // Container-type bits derived from the *magic*, exactly as ImgAtex_Decode
    // (sub_140B83040) computes them and stores at decoder+0x4C. ATEX/ATTX get no extra
    // bit; ATEC/ATEP/ATEU/ATET each set one. NOTE: this word is engine metadata only --
    // it is provably write-only in the image pipeline (see unpremultiply_alpha comment),
    // so it must NOT be used to alter pixel decoding. The names below are the usual
    // community readings of the tag's *purpose*, not confirmed decode behaviour.
    enum ContainerFlag : uint32_t
    {
        CONT_ATEC = 0x01, // "C" container (often cubemap)
        CONT_ATEP = 0x02, // "P" container
        CONT_ATEU = 0x04, // "U" container (often UI)
        CONT_ATET = 0x20, // "T" container (often terrain)
    };

    struct Texture
    {
        char magic[4], fourcc[4];
        int fmt_enum;
        std::string fmt_name;
        int width, height;
        uint32_t container_flags = 0; // see ContainerFlag
        std::vector<Mip> mips;
        bool complete = false;
        std::string error; // set when explicitly retaining a partial mip chain
    };
    struct Image
    {
        int width = 0, height = 0;
        std::vector<uint8_t> rgba; // width*height*4, RGBA, top-left origin
    };

    // ---------------------------------------------------------------------------
    //  Parse
    // ---------------------------------------------------------------------------
    inline Texture parse(const uint8_t *data, size_t n, bool keep_partial = false)
    {
        if (!data || n < 12)
            throw std::runtime_error("ATEX: too short");
        if (!gw2atex::is_magic(data, n))
            throw std::runtime_error("ATEX: bad magic");
        int fe = fourcc_to_enum(data + 4);
        if (fe < 0)
            throw std::runtime_error("ATEX: unsupported fourCC");

        Texture t{};
        std::memcpy(t.magic, data, 4);
        std::memcpy(t.fourcc, data + 4, 4);
        t.fmt_enum = fe;
        t.fmt_name = format_name(fe);
        t.width = data[8] | (data[9] << 8);
        t.height = data[10] | (data[11] << 8);

        // container_flags: port of the v22 computation in sub_140B83040. v19&2/v19&4
        // are zero for the A-family, but not for C/E/G variants accepted by
        // the client's magic mask. The switch operates on the masked magic.
        {
            const uint32_t v19 = uint32_t(data[0]) | uint32_t(data[1]) << 8 |
                                 uint32_t(data[2]) << 16 | uint32_t(data[3]) << 24;
            uint32_t v22 = (v19 & 4) ? ((4 * (v19 & 2)) | 0x10) : (4 * (v19 & 2));
            switch (v19 & 0xFFFFFFF9u)
            {
            case 0x43455441u:
                v22 |= CONT_ATEC;
                break; // "ATEC"
            case 0x50455441u:
                v22 |= CONT_ATEP;
                break; // "ATEP"
            case 0x55455441u:
                v22 |= CONT_ATEU;
                break; // "ATEU"
            case 0x54455441u:
                v22 |= CONT_ATET;
                break; // "ATET"
            default:
                break; // ATEX, ATTX
            }
            t.container_flags = v22;
        }

        // Inflate exactly as the game does (see gw2_atex_inflate.hpp). Section sizes are
        // ignored and sub-4-pixel mips are not produced. Never silently present a
        // partial chain as complete; callers may explicitly request recovery.
        gw2atex::Texture g = gw2atex::inflate(data, n, nullptr, nullptr, 32, keep_partial);
        t.complete = g.complete && !g.levels.empty();
        t.error = g.error;
        if (g.levels.empty() && t.error.empty()) t.error = "ATEX: no decodable mip levels";
        if (!t.complete && !keep_partial) throw std::runtime_error(t.error);
        int level = 0;
        for (auto &lv : g.levels)
        {
            Mip mip{};
            mip.level = level++;
            mip.width = int(lv.width);
            mip.height = int(lv.height);
            mip.block_w = (mip.width + 3) >> 2;
            mip.block_h = (mip.height + 3) >> 2;
            mip.flags = lv.flags;
            mip.raw = (lv.flags == 0);
            mip.bytes_per_block = int(lv.data.size() / (size_t(mip.block_w) * mip.block_h));
            mip.surface = std::move(lv.data);
            t.mips.push_back(std::move(mip));
        }
        return t;
    }

    // ===========================================================================
    //  Block decoders
    // ===========================================================================
    namespace detail
    {

        inline void expand565(int c, int &r, int &g, int &b)
        {
            int rr = (c >> 11) & 0x1F, gg = (c >> 5) & 0x3F, bb = c & 0x1F;
            r = (rr << 3) | (rr >> 2);
            g = (gg << 2) | (gg >> 4);
            b = (bb << 3) | (bb >> 2);
        }

        // BC1 colour -> 16 RGBA
        inline void bc1_colors(const uint8_t *blk, int off, bool dxt1_alpha, uint8_t out[16][4])
        {
            int c0 = blk[off] | (blk[off + 1] << 8);
            int c1 = blk[off + 2] | (blk[off + 3] << 8);
            uint32_t bits;
            std::memcpy(&bits, blk + off + 4, 4);
            int r0, g0, b0, r1, g1, b1;
            expand565(c0, r0, g0, b0);
            expand565(c1, r1, g1, b1);
            uint8_t pal[4][4];
            pal[0][0] = r0;
            pal[0][1] = g0;
            pal[0][2] = b0;
            pal[0][3] = 255;
            pal[1][0] = r1;
            pal[1][1] = g1;
            pal[1][2] = b1;
            pal[1][3] = 255;
            if (c0 > c1 || !dxt1_alpha)
            {
                pal[2][0] = (2 * r0 + r1) / 3;
                pal[2][1] = (2 * g0 + g1) / 3;
                pal[2][2] = (2 * b0 + b1) / 3;
                pal[2][3] = 255;
                pal[3][0] = (r0 + 2 * r1) / 3;
                pal[3][1] = (g0 + 2 * g1) / 3;
                pal[3][2] = (b0 + 2 * b1) / 3;
                pal[3][3] = 255;
            }
            else
            {
                pal[2][0] = (r0 + r1) / 2;
                pal[2][1] = (g0 + g1) / 2;
                pal[2][2] = (b0 + b1) / 2;
                pal[2][3] = 255;
                pal[3][0] = 0;
                pal[3][1] = 0;
                pal[3][2] = 0;
                pal[3][3] = 0;
            }
            for (int k = 0; k < 16; ++k)
            {
                int idx = (bits >> (2 * k)) & 3;
                for (int j = 0; j < 4; ++j)
                    out[k][j] = pal[idx][j];
            }
        }

        // BC3 interpolated alpha (also BC4) -> 16 values
        inline void bc3_alpha(const uint8_t *blk, int off, uint8_t out[16])
        {
            int a0 = blk[off], a1 = blk[off + 1];
            int lut[8] = {a0, a1, 0, 0, 0, 0, 0, 0};
            if (a0 > a1)
                for (int i = 1; i < 7; ++i)
                    lut[i + 1] = ((7 - i) * a0 + i * a1) / 7;
            else
            {
                for (int i = 1; i < 5; ++i)
                    lut[i + 1] = ((5 - i) * a0 + i * a1) / 5;
                lut[6] = 0;
                lut[7] = 255;
            }
            uint64_t bits = 0;
            for (int i = 0; i < 6; ++i)
                bits |= (uint64_t)blk[off + 2 + i] << (8 * i);
            for (int k = 0; k < 16; ++k)
                out[k] = (uint8_t)lut[(bits >> (3 * k)) & 7];
        }

        // BC2 explicit 4-bit alpha -> 16 values
        inline void bc2_alpha(const uint8_t *blk, int off, uint8_t out[16])
        {
            for (int k = 0; k < 16; ++k)
            {
                int a = (blk[off + (k >> 1)] >> ((k & 1) * 4)) & 0xF;
                out[k] = (a << 4) | a;
            }
        }

        inline void place(Image &im, int bx, int by, const uint8_t px[16][4])
        {
            int x0 = bx * 4, y0 = by * 4;
            for (int j = 0; j < 4; ++j)
            {
                int y = y0 + j;
                if (y >= im.height)
                    break;
                for (int i = 0; i < 4; ++i)
                {
                    int x = x0 + i;
                    if (x >= im.width)
                        break;
                    uint8_t *d = &im.rgba[(size_t)(y * im.width + x) * 4];
                    const uint8_t *s = px[j * 4 + i];
                    d[0] = s[0];
                    d[1] = s[1];
                    d[2] = s[2];
                    d[3] = s[3];
                }
            }
        }

        // ---- BC7 -----------------------------------------------------------------
        struct Bc7Mode
        {
            int ns, pb, rb, isb, cb, ab, epb, spb, ib, ib2;
        };
        inline const Bc7Mode BC7_MODES[8] = {
            {3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0}, {2, 6, 0, 0, 7, 0, 1, 0, 2, 0}, {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2}, {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};
        inline const uint16_t BC7_P2[64] = {
            0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC,
            0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000, 0xF710, 0x008E, 0x7100, 0x08CE,
            0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0,
            0x718E, 0x399C, 0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A,
            0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660, 0x0272, 0x04E4,
            0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718,
            0xCCF0, 0x0FCC, 0x7744, 0xEE22};
        inline const uint32_t BC7_P3[64] = {
            0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0,
            0x5A5A5050, 0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090, 0x94949494, 0xA4A4A4A4,
            0xA9A59450, 0x2A0A4250, 0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454,
            0x6A6A4040, 0xA4A45000, 0x1A1A0500, 0x0050A4A4, 0xAAA59090, 0x14696914, 0x69691400,
            0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200, 0xA9A58000, 0x5090A0A8, 0xA8A09050,
            0x24242424, 0x00AA5500, 0x24924924, 0x24499224, 0x50A50A50, 0x500AA550, 0xAAAA4444,
            0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600, 0xAA444444,
            0x54A854A8, 0x95809580, 0x96969600, 0xA85454A8, 0x80959580, 0xAA141414, 0x96960000,
            0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44,
            0x2A4A5254};
        inline const uint8_t BC7_A2[64] = {
            15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
            15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15};
        inline const uint8_t BC7_A3a[64] = {
            3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
            8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3};
        inline const uint8_t BC7_A3b[64] = {
            15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
            15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8};
        inline int bc7_weight(int bits, int i)
        {
            static const int w2[] = {0, 21, 43, 64};
            static const int w3[] = {0, 9, 18, 27, 37, 46, 55, 64};
            static const int w4[] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
            return bits == 2 ? w2[i] : bits == 3 ? w3[i]
                                                 : w4[i];
        }
        inline int bc7_interp(int e0, int e1, int idx, int bits)
        {
            int w = bc7_weight(bits, idx);
            return (e0 * (64 - w) + e1 * w + 32) >> 6;
        }
        struct Bc7Bits
        {
            uint64_t lo, hi;
            explicit Bc7Bits(const uint8_t *d) { std::memcpy(&lo, d, 8); std::memcpy(&hi, d + 8, 8); }
            int get(int n) // 1 <= n <= 8
            {
                int v = int(lo & ((1u << n) - 1));
                lo = (lo >> n) | (hi << (64 - n));
                hi >>= n;
                return v;
            }
        };
        inline void decode_bc7_block(const uint8_t *blk, uint8_t out[16][4])
        {
            Bc7Bits bs(blk);
            int mode = 0;
            while (mode < 8 && bs.get(1) == 0)
                ++mode;
            if (mode == 8)
            {
                for (int k = 0; k < 16; ++k)
                {
                    out[k][0] = out[k][1] = out[k][2] = 0;
                    out[k][3] = 255;
                }
                return;
            }
            const Bc7Mode &m = BC7_MODES[mode];
            int ns = m.ns, ne = ns * 2;
            int part = m.pb ? bs.get(m.pb) : 0;
            int rot = m.rb ? bs.get(m.rb) : 0;
            int isb = m.isb ? bs.get(m.isb) : 0;
            int cb = m.cb, ab = m.ab;
            int r[6], g[6], b[6], a[6];
            for (int i = 0; i < ne; ++i)
                r[i] = bs.get(cb);
            for (int i = 0; i < ne; ++i)
                g[i] = bs.get(cb);
            for (int i = 0; i < ne; ++i)
                b[i] = bs.get(cb);
            for (int i = 0; i < ne; ++i)
                a[i] = ab ? bs.get(ab) : 255;
            if (m.epb)
            {
                int pbv[6];
                for (int i = 0; i < ne; ++i)
                    pbv[i] = bs.get(1);
                for (int i = 0; i < ne; ++i)
                {
                    r[i] = (r[i] << 1) | pbv[i];
                    g[i] = (g[i] << 1) | pbv[i];
                    b[i] = (b[i] << 1) | pbv[i];
                    if (ab)
                        a[i] = (a[i] << 1) | pbv[i];
                }
                cb++;
                if (ab)
                    ab++;
            }
            else if (m.spb)
            {
                int sp[2] = {bs.get(1), bs.get(1)};
                for (int i = 0; i < ne; ++i)
                {
                    int s = sp[i / (ne / 2)];
                    r[i] = (r[i] << 1) | s;
                    g[i] = (g[i] << 1) | s;
                    b[i] = (b[i] << 1) | s;
                    if (ab)
                        a[i] = (a[i] << 1) | s;
                }
                cb++;
                if (ab)
                    ab++;
            }
            auto sc = [](int v, int bits)
            { v <<= (8 - bits); return v | (v >> bits); };
            for (int i = 0; i < ne; ++i)
            {
                r[i] = sc(r[i], cb);
                g[i] = sc(g[i], cb);
                b[i] = sc(b[i], cb);
                a[i] = ab ? sc(a[i], ab) : 255;
            }

            int ib = m.ib, ib2 = m.ib2;
            int parts[16], anchors[3] = {0, 0, 0};
            if (ns == 1)
            {
                for (int k = 0; k < 16; ++k)
                    parts[k] = 0;
            }
            else if (ns == 2)
            {
                for (int k = 0; k < 16; ++k)
                    parts[k] = (BC7_P2[part] >> k) & 1;
                anchors[1] = BC7_A2[part];
            }
            else
            {
                for (int k = 0; k < 16; ++k)
                    parts[k] = (BC7_P3[part] >> (2 * k)) & 3;
                anchors[1] = BC7_A3a[part];
                anchors[2] = BC7_A3b[part];
            }

            int idx1[16], idx2[16];
            bool has2 = ib2 != 0;
            for (int k = 0; k < 16; ++k)
            {
                bool anc = false;
                for (int s = 0; s < ns; ++s)
                    if (k == anchors[s])
                        anc = true;
                idx1[k] = bs.get(anc ? ib - 1 : ib);
            }
            if (has2)
                for (int k = 0; k < 16; ++k)
                    idx2[k] = bs.get(k == 0 ? ib2 - 1 : ib2);

            for (int k = 0; k < 16; ++k)
            {
                int s = parts[k], e0 = s * 2, e1 = s * 2 + 1;
                int ci, cbits, ai, abits;
                if (!has2)
                {
                    ci = ai = idx1[k];
                    cbits = abits = ib;
                }
                else if (isb == 0)
                {
                    ci = idx1[k];
                    cbits = ib;
                    ai = idx2[k];
                    abits = ib2;
                }
                else
                {
                    ci = idx2[k];
                    cbits = ib2;
                    ai = idx1[k];
                    abits = ib;
                }
                int cr = bc7_interp(r[e0], r[e1], ci, cbits);
                int cg = bc7_interp(g[e0], g[e1], ci, cbits);
                int cbl = bc7_interp(b[e0], b[e1], ci, cbits);
                int ca = m.ab ? bc7_interp(a[e0], a[e1], ai, abits) : 255;
                if (rot == 1)
                {
                    int t = ca;
                    ca = cr;
                    cr = t;
                }
                else if (rot == 2)
                {
                    int t = ca;
                    ca = cg;
                    cg = t;
                }
                else if (rot == 3)
                {
                    int t = ca;
                    ca = cbl;
                    cbl = t;
                }
                out[k][0] = (uint8_t)cr;
                out[k][1] = (uint8_t)cg;
                out[k][2] = (uint8_t)cbl;
                out[k][3] = (uint8_t)ca;
            }
        }

    } // namespace detail

    // ---------------------------------------------------------------------------
    //  Surface -> RGBA
    // ---------------------------------------------------------------------------
    namespace detail
    {
        inline uint32_t rgba32(int r, int g, int b, int a)
        {
            return uint32_t(r) | uint32_t(g) << 8 | uint32_t(b) << 16 | uint32_t(a) << 24;
        }

        inline void bc1_words(const uint8_t *blk, bool dxt1_alpha, uint32_t out[16])
        {
            int c0 = blk[0] | (blk[1] << 8), c1 = blk[2] | (blk[3] << 8);
            uint32_t bits;
            std::memcpy(&bits, blk + 4, 4);
            int r0, g0, b0, r1, g1, b1;
            expand565(c0, r0, g0, b0);
            expand565(c1, r1, g1, b1);
            uint32_t pal[4] = {rgba32(r0, g0, b0, 255), rgba32(r1, g1, b1, 255), 0, 0};
            if (c0 > c1 || !dxt1_alpha)
            {
                pal[2] = rgba32((2 * r0 + r1) / 3, (2 * g0 + g1) / 3, (2 * b0 + b1) / 3, 255);
                pal[3] = rgba32((r0 + 2 * r1) / 3, (g0 + 2 * g1) / 3, (b0 + 2 * b1) / 3, 255);
            }
            else
                pal[2] = rgba32((r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2, 255);
            for (int k = 0; k < 16; ++k)
                out[k] = pal[(bits >> (2 * k)) & 3];
        }

        // Z of a unit normal for every (x, y) byte pair; built once, on first use.
        inline const std::vector<uint8_t> &normal_z_table()
        {
            static const std::vector<uint8_t> table = []
            {
                std::vector<uint8_t> t(65536);
                for (int x = 0; x < 256; ++x)
                    for (int y = 0; y < 256; ++y)
                    {
                        double fx = x / 127.5 - 1.0, fy = y / 127.5 - 1.0, fz = 1.0 - fx * fx - fy * fy;
                        t[size_t(x) << 8 | y] = uint8_t(fz > 0 ? (int)((std::sqrt(fz) * 0.5 + 0.5) * 255) : 128);
                    }
                return t;
            }();
            return table;
        }

        template <class Block>
        inline void for_each_block(Image &im, const uint8_t *surf, int stride, Block block)
        {
            const int W = im.width, H = im.height, bw = (W + 3) / 4, bh = (H + 3) / 4;
            uint32_t px[16];
            for (int by = 0; by < bh; ++by)
            {
                const int rows = std::min(4, H - by * 4);
                uint8_t *line = im.rgba.data() + size_t(by) * 4 * W * 4;
                for (int bx = 0; bx < bw; ++bx, surf += stride)
                {
                    block(surf, px);
                    const int cols = std::min(4, W - bx * 4);
                    uint8_t *d = line + size_t(bx) * 16;
                    if (cols == 4)
                        for (int j = 0; j < rows; ++j)
                            std::memcpy(d + size_t(j) * W * 4, px + j * 4, 16);
                    else
                        for (int j = 0; j < rows; ++j)
                            std::memcpy(d + size_t(j) * W * 4, px + j * 4, size_t(cols) * 4);
                }
            }
        }
    } // namespace detail

    inline Image decode_surface(int fmt_enum, const uint8_t *surf, size_t surf_n, int W, int H)
    {
        using namespace detail;
        if (fmt_enum < 22 || fmt_enum > 32)
            throw std::runtime_error("ATEX: unsupported block format");
        if (W <= 0 || H <= 0 || W > 65535 || H > 65535)
            throw std::runtime_error("ATEX: invalid surface dimensions");
        const size_t stride = (fmt_enum == 22 || fmt_enum == 27) ? 8 : 16;
        const uint64_t required = uint64_t((W + 3) / 4) * ((H + 3) / 4) * stride;
        if (!surf || required > surf_n)
            throw std::runtime_error("ATEX: truncated block surface");
        if (uint64_t(W) * H * 4 > std::vector<uint8_t>().max_size())
            throw std::runtime_error("ATEX: RGBA surface too large");
        Image im;
        im.width = W;
        im.height = H;
        im.rgba.assign((size_t)W * H * 4, 0);

        switch (fmt_enum)
        {
        case 22: // DXT1
            for_each_block(im, surf, 8, [](const uint8_t *s, uint32_t *px) { bc1_words(s, true, px); });
            break;
        case 23:
        case 24: // DXT2/3 (BC2)
            for_each_block(im, surf, 16, [](const uint8_t *s, uint32_t *px)
                           {
                uint8_t al[16];
                bc1_words(s + 8, false, px);
                bc2_alpha(s, 0, al);
                for (int k = 0; k < 16; ++k)
                    px[k] = (px[k] & 0x00FFFFFFu) | uint32_t(al[k]) << 24; });
            break;
        case 25:
        case 26: // DXT4/5 (BC3)
            for_each_block(im, surf, 16, [](const uint8_t *s, uint32_t *px)
                           {
                uint8_t al[16];
                bc1_words(s + 8, false, px);
                bc3_alpha(s, 0, al);
                for (int k = 0; k < 16; ++k)
                    px[k] = (px[k] & 0x00FFFFFFu) | uint32_t(al[k]) << 24; });
            break;
        case 27: // DXTA: one BC3-style alpha plane, shown as grey
            for_each_block(im, surf, 8, [](const uint8_t *s, uint32_t *px)
                           {
                uint8_t al[16];
                bc3_alpha(s, 0, al);
                for (int k = 0; k < 16; ++k)
                    px[k] = al[k] * 0x010101u | 0xFF000000u; });
            break;
        case 28: // DXTL: colour scaled by alpha
            for_each_block(im, surf, 16, [](const uint8_t *s, uint32_t *px)
                           {
                uint8_t al[16];
                bc1_words(s + 8, false, px);
                bc3_alpha(s, 0, al);
                for (int k = 0; k < 16; ++k)
                    px[k] = rgba32((px[k] & 255) * al[k] / 255, ((px[k] >> 8) & 255) * al[k] / 255,
                                   ((px[k] >> 16) & 255) * al[k] / 255, 255); });
            break;
        case 29:
        case 30:
        case 31: // DXTN/3DCX/BC5
        {
            const uint8_t *z = normal_z_table().data();
            for_each_block(im, surf, 16, [z](const uint8_t *s, uint32_t *px)
                           {
                uint8_t x[16], y[16];
                bc3_alpha(s, 0, x);
                bc3_alpha(s, 8, y);
                for (int k = 0; k < 16; ++k)
                    px[k] = rgba32(x[k], y[k], z[size_t(x[k]) << 8 | y[k]], 255); });
            break;
        }
        case 32: // BC7
            for_each_block(im, surf, 16, [](const uint8_t *s, uint32_t *px)
                           {
                uint8_t c[16][4];
                decode_bc7_block(s, c);
                std::memcpy(px, c, 64); });
            break;
        default:
            break;
        }
        return im;
    }

    // Divides RGB by A wherever A>0 (reverses premultiplied-alpha compositing).
    // NOTE ON PROVENANCE (updated after full RE of ImgAtex_Decode / sub_140B83040):
    // The container magic (ATEX/ATTX/ATEC/ATEP/ATEU/ATET) is turned into a flag word
    // (ATEX/ATTX=0, ATEC=1, ATEP=2, ATEU=4, ATET=0x20) and stored at decoder+0x4C, BUT
    // a full-binary trace shows that field is *write-only*: it is set once in the
    // decoder and reset to 0 in ImgDecode, and is NEVER read by the decoder, by
    // IGrImageLoadAlloc (GrImage.cpp), or by any of the 7 image loaders. Pixel decode
    // depends ONLY on (1) the second fourCC -> GR_FORMAT enum and (2) the per-mip flags
    // dword. => ATEP pixel data decodes byte-identically to ATEX; there is NO
    // premultiplied-alpha (or any other) transform tied to the container type.
    // This routine is therefore kept ONLY as an optional manual tool (Premult::ForceOn)
    // for experimentation; it is no longer applied automatically. The container tag is
    // engine metadata (texture-usage hint), not a decode instruction.
    inline void unpremultiply_alpha(Image &im)
    {
        for (size_t i = 0; i < im.rgba.size(); i += 4)
        {
            uint8_t a = im.rgba[i + 3];
            if (a == 0 || a == 255)
                continue;
            for (int c = 0; c < 3; ++c)
            {
                int v = im.rgba[i + c] * 255 / a;
                im.rgba[i + c] = (uint8_t)(v > 255 ? 255 : v);
            }
        }
    }

    // tri-state override so callers can force the behaviour either way for A/B testing.
    // Auto == OFF: the RE proved the container flag never influences pixel decoding, so
    // ATEP is decoded exactly like ATEX. Use ForceOn only to experiment manually.
    enum class Premult
    {
        Auto,
        ForceOn,
        ForceOff
    };

    inline Image decode(const Texture &t, int level = 0, Premult premult = Premult::Auto)
    {
        const Mip &m = t.mips.at(level);
        Image im = decode_surface(t.fmt_enum, m.surface.data(), m.surface.size(), m.width, m.height);
        if (premult == Premult::ForceOn)
            unpremultiply_alpha(im); // Auto/ForceOff: never
        return im;
    }

} // namespace castlemist::atex
#endif // GW2_ATEX_HPP
