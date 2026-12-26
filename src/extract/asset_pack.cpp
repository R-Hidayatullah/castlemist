/// @file
/// @brief Standalone GW2 packfiles. Layout references: gw2rustbrowser's
/// collision, map_data, manifests, font, emotes and sequences modules.
#include "internal.h"
#include "castlemist/core/packfile.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <cmath>
#include <cwchar>
#include <dxgiformat.h>
#include <sstream>

namespace castlemist::extract {
namespace {

struct InvalidChunk {};

struct Rows {
    size_t count, first, stride;
    size_t operator[](size_t i) const { return first + i * stride; }
};

// Constrain relative pointers to this chunk, even in a multi-chunk file.
// Check the entire array before visiting its first element.
struct Chunk : core::PackfileReader {
    size_t root, end;
    Chunk(const std::vector<uint8_t>& data, int width, const core::PackfileChunk& c)
        : PackfileReader(data, width), root(c.root), end(c.offset + 8 + c.size) {
        if (c.offset < 12 || end < root || end > data.size()) throw InvalidChunk{};
    }

    void require(size_t pos, size_t length) const {
        if (pos < root || pos > end || length > end - pos) throw InvalidChunk{};
    }

    size_t pointer(size_t pos, size_t length) const {
        require(pos, pointer_size());
        if (!sptr(pos)) return 0;
        const size_t target = deref(pos);
        require(target, length);
        return target;
    }

    Rows rows(size_t field, size_t stride) const {
        require(field, array_ptr_size());
        const size_t n = u32(field);
        const size_t first = n ? pointer(field + 4, 1) : 0;
        if (n && (!first || n > (end - first) / stride)) throw InvalidChunk{};
        return {n, first, stride};
    }

    uint32_t file(size_t field) const {
        return pointer(field, 4) ? fileref(field) : 0;
    }
};

std::wstring token(uint64_t value);

void collision(const Chunk& r, ExtractedEntry& out, std::wostream& s) {
    const size_t a = r.array_ptr_size();
    const size_t base = r.root + 32;
    const auto meshes = r.rows(base, 4 * a);
    const auto blockers = r.rows(base + a, a);
    const auto states = r.rows(base + 2 * a, 8 + 2 * a);
    s << L"\r\nHavok collision (hvkC)\r\nMeshes: " << meshes.count
      << L"    Blockers: " << blockers.count << L"    States: " << states.count << L"\r\n";
    model::Extractor::MapCollision geometry;
    for (size_t i = 0; i < meshes.count; ++i) {
        const auto faces = r.rows(meshes[i], 2);
        const auto vertices = r.rows(meshes[i] + a, 12);
        if (!faces.count) continue;
        const size_t offset = geometry.verts.size() / 3;
        // Bound cumulative work too: multiple arrays can reference the same data.
        if (faces.count % 3 || faces.count + geometry.indices.size() > 6000000 ||
            vertices.count + offset > 1000000) throw InvalidChunk{};
        for (size_t j = 0; j < vertices.count; ++j) {
            for (size_t k = 0; k < 3; ++k) {
                const float value = r.f32(vertices[j] + 4 * k) * (k == 2 ? -32.f : 32.f);
                if (!std::isfinite(value) || std::abs(value) > 1e8f) throw InvalidChunk{};
                geometry.verts.push_back(value);
            }
        }
        for (size_t j = 0; j < faces.count; ++j) {
            const auto index = r.u16(faces[j]);
            if (index >= vertices.count) throw InvalidChunk{};
            geometry.indices.push_back(uint32_t(offset + index));
        }
    }
    for (size_t i = 0; i < states.count && i < 32; ++i) {
        const auto parts = r.rows(states[i] + 8, 4);
        const auto fences = r.rows(states[i] + 8 + a, 4);
        s << L"  " << token(r.bytes().u64(states[i])) << L"    " << parts.count
          << L" meshes, " << fences.count << L" blockers\r\n";
    }
    if (states.count > 32) s << L"  ...\r\n";
    // Some entries only have blocker loops. Give their actual coordinates
    // in model units instead of submitting a model with an empty index buffer.
    if (geometry.indices.empty()) {
        for (size_t i = 0; i < blockers.count && i < 64; ++i) {
            const auto points = r.rows(blockers[i], 12);
            s << L"\r\nBlocker " << i << L"    " << points.count << L" vertices\r\n";
            for (size_t j = 0; j < points.count && j < 128; ++j)
                s << L"    " << 32 * r.f32(points[j]) << L", " << 32 * r.f32(points[j] + 4)
                  << L", " << -32 * r.f32(points[j] + 8) << L"\r\n";
            if (points.count > 128) s << L"  ...\r\n";
        }
        if (blockers.count > 64) s << L"  ...\r\n";
    }
    geometry.present = !geometry.indices.empty();
    out.model = build_collision_model(geometry);
    if (out.model) {
        s << L"All triangle meshes combined in model units. Blocker fences omitted.\r\n";
        out.kind = PreviewKind::Model;
    } else {
        s << L"No triangle mesh.\r\n";
    }
}

void shadow(const Chunk& r, ExtractedEntry& out, std::wostream& s) {
    const size_t w = r.u32(r.root), h = r.u32(r.root + 4);
    const size_t tw = r.u32(r.root + 8), th = r.u32(r.root + 12);
    if (!w || !h || !tw || !th || w > 65536 || h > 65536 || tw > 65536 || th > 65536)
        throw InvalidChunk{};
    const auto tiles = r.rows(r.root + 16, 4 + r.array_ptr_size());
    const size_t columns = (w + tw - 1) / tw;
    if (tiles.count != columns * ((h + th - 1) / th) || tiles.count > 65536) throw InvalidChunk{};

    // Preserve the source aspect ratio while limiting the overview to 16 MiB.
    const size_t scale = (std::max(w, h) + 2047) / 2048;
    const size_t width = (w + scale - 1) / scale, height = (h + scale - 1) / scale;
    std::vector<uint8_t> pixels(width * height * 4);
    size_t uniform = 0, detail = 0;
    for (size_t i = 0; i < tiles.count; ++i) {
        const size_t row = tiles[i];
        auto data = r.rows(row + 4, 1);
        float level = 0;
        if (r.u32(row) == 0 && data.count >= 4) {
            level = r.f32(data.first);
            ++uniform;
        } else if (r.u32(row) == 2 && data.count) {
            // Only the range at the start of the raw Method 0 stream is known.
            // The remaining 16-bit values are not directly usable intensities.
            try {
                auto head = cmp::decompress_method0({r.data() + data.first, data.count}, 8);
                const core::Bytes range(head);
                level = (range.f32(0) + range.f32(4)) * 0.5f;
                ++detail;
            } catch (const cmp::decode_error&) { throw InvalidChunk{}; }
        } else throw InvalidChunk{};
        if (!std::isfinite(level)) throw InvalidChunk{};
        const auto shade = uint8_t(std::lround(std::clamp(level, 0.f, 1.f) * 255.f));
        const size_t x0 = i % columns * tw, y0 = i / columns * th;
        for (size_t y = (y0 + scale - 1) / scale; y < height && y * scale < y0 + th; ++y) {
            for (size_t x = (x0 + scale - 1) / scale; x < width && x * scale < x0 + tw; ++x) {
                auto* p = &pixels[(y * width + x) * 4];
                p[0] = p[1] = p[2] = shade;
                p[3] = 255;
            }
        }
    }
    s << L"\r\nMap shadow (mpsd)    " << w << L" x " << h << L"\r\nTile size: " << tw << L" x " << th
      << L"    Uniform: " << uniform << L"    Detail: " << detail
      << L"\r\nWhite is lit. Detail tiles use the midpoint of their light range.\r\n";
    const size_t eye = r.root + 16 + r.array_ptr_size() + 22 * 4;
    if (eye + 24 <= r.end)
        s << L"Light position: " << r.f32(eye) << L", " << r.f32(eye + 4) << L", " << r.f32(eye + 8)
          << L"\r\nDirection: " << r.f32(eye + 12) << L", " << r.f32(eye + 16) << L", " << r.f32(eye + 20) << L"\r\n";
    out.preview_width = uint32_t(width);
    out.preview_height = uint32_t(height);
    out.preview_pitch = uint32_t(width * 4);
    out.preview_pixels = std::move(pixels);
    out.preview_dxgi_format = DXGI_FORMAT_R8G8B8A8_UNORM;
    out.preview_format_label = "Map shadow (tile overview)";
    out.is_image = true;
    out.kind = PreviewKind::Image;
}

// Keep the edit control responsive and bound repeated references to large tables.
struct PreviewFull {};
void next_line(std::wostream& s) {
    if (s.tellp() >= 1024 * 1024) throw PreviewFull{};
    s << L"\r\n";
}

void metadata(const Chunk& r, ExtractedEntry&, std::wostream& s) {
    const auto maps = r.rows(r.root, 3);
    s << L"Map metadata (mMet)    " << maps.count << L" maps\r\n\r\nMap ID\tMap type";
    for (size_t i = 0; i < maps.count; ++i) {
        next_line(s);
        s << r.u16(maps[i]) << L'\t' << unsigned(r.u8(maps[i] + 2));
    }
}

void bitmap_fonts(const Chunk& r, ExtractedEntry&, std::wostream& s) {
    const size_t p = r.pointer_size();
    const auto fonts = r.rows(r.root, 16 + 13 * p);
    s << L"Bitmap fonts (AFNT)    " << fonts.count << L" fonts\r\nGlyph file IDs by Unicode range";
    constexpr const wchar_t* ranges[] = {
        L"Basic Latin", L"Latin-1", L"Latin Extended-A", L"Greek / Cyrillic", L"Symbols",
        L"CJK punctuation", L"Kana", L"Bopomofo", L"Hangul Jamo", L"Hangul syllables",
        L"CJK unified", L"CJK compatibility", L"Halfwidth / fullwidth"
    };
    for (size_t i = 0; i < fonts.count; ++i) {
        next_line(s);
        s << L"\r\nFont " << i << L"    " << unsigned(r.u8(fonts[i] + 14)) << L" x " << unsigned(r.u8(fonts[i] + 15));
        for (size_t j = 0; j < std::size(ranges); ++j)
            if (auto id = r.file(fonts[i] + 16 + j * p)) s << L"\r\n    " << id << L"    " << ranges[j];
    }
}

void collision_manifest(const Chunk& r, ExtractedEntry&, std::wostream& s) {
    const size_t p = r.pointer_size();
    const auto entries = r.rows(r.root, 3 * p + r.array_ptr_size());
    s << L"Model collision manifest (cmaC)    " << entries.count << L" records"
      << L"\r\n\r\nModel file ID\tCollision file ID\tAsset path";
    for (size_t i = 0; i < entries.count; ++i) {
        next_line(s);
        const auto row = entries[i], name = r.pointer(row, 2);
        s << r.file(row + p) << L'\t' << r.file(row + 2 * p) << L'\t';
        if (name) s << r.wstring(row, std::min<size_t>(1024, (r.end - name) / 2));
        const auto scales = r.rows(row + 3 * p, 4);
        if (scales.count) {
            s << L"    Scales:";
            for (size_t j = 0; j < scales.count && j < 16; ++j) s << L' ' << r.f32(scales[j]);
            if (scales.count > 16) s << L" ...";
        }
    }
}

std::wstring guid(const Chunk& r, size_t pos) {
    wchar_t buf[40];
    std::swprintf(buf, std::size(buf), L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
        r.u32(pos), r.u16(pos + 4), r.u16(pos + 6), r.u8(pos + 8), r.u8(pos + 9),
        r.u8(pos + 10), r.u8(pos + 11), r.u8(pos + 12), r.u8(pos + 13), r.u8(pos + 14), r.u8(pos + 15));
    return buf;
}

void portals(const Chunk& r, ExtractedEntry&, std::wostream& s) {
    const size_t p = r.pointer_size(), a = r.array_ptr_size();
    const auto maps = r.rows(r.root, 16 + 2 * a);
    s << L"Portal manifest (prlt)    " << maps.count << L" maps";
    auto location = [&](size_t pos) {
        s << L"    (" << r.f32(pos) << L", " << r.f32(pos + 4) << L", " << r.f32(pos + 8)
          << L")    radius " << r.f32(pos + 12);
    };
    for (size_t i = 0; i < maps.count; ++i) {
        const auto exits = r.rows(maps[i] + 16, 36);
        const auto starts = r.rows(maps[i] + 16 + a, 20 + a);
        next_line(s);
        s << L"\r\nMap " << guid(r, maps[i]) << L"    Starts: " << starts.count << L"    Exits: " << exits.count;
        for (size_t j = 0; j < exits.count; ++j) {
            next_line(s);
            s << L"  Exit " << r.u32(exits[j] + 16) << L" -> " << guid(r, exits[j]);
            location(exits[j] + 20);
        }
        for (size_t j = 0; j < starts.count; ++j) {
            const auto models = r.rows(starts[j] + 4, p + 16);
            next_line(s);
            s << L"  Start " << r.u32(starts[j]);
            location(starts[j] + 4 + a);
            s << L"    Models: " << models.count;
            for (size_t k = 0; k < models.count; ++k) {
                next_line(s);
                s << L"    File ID " << r.file(models[k]) << L"    type " << r.u32(models[k] + p + 4)
                  << L"    flags " << r.u32(models[k] + p);
            }
        }
    }
}

// Inverse of tokenizeBoneName: twelve five-bit letters and a numeric suffix.
std::wstring token(uint64_t value) {
    std::wstring name;
    for (auto letters = value & 0x0fffffffffffffffULL; letters; letters >>= 5) {
        const unsigned code = letters & 31;
        name += code && code <= 26 ? wchar_t(L'a' + code - 1) : L'_';
    }
    if (auto suffix = value >> 60) {
        if (suffix < 10) name += L'0';
        name += std::to_wstring(suffix);
    }
    return name.empty() ? L"(default)" : name;
}

void emotes(const Chunk& r, ExtractedEntry&, std::wostream& s) {
    const size_t p = r.pointer_size();
    const auto emotes = r.rows(r.root, 8 + r.array_ptr_size());
    s << L"Emote animations (emoc)    " << emotes.count << L" emotes"
      << L"\r\nIntro, loop, outro and offset in ms. Blend times in seconds.\r\n";
    for (size_t i = 0; i < emotes.count; ++i) {
        const auto timings = r.rows(emotes[i] + 8, p + 24);
        next_line(s);
        s << token(r.bytes().u64(emotes[i])) << L"    Variants: " << timings.count;
        for (size_t j = 0; j < timings.count; ++j) {
            const size_t t = timings[j] + p;
            next_line(s);
            s << L"    File ID " << r.file(timings[j]) << L"    intro " << r.u32(t + 8)
              << L"    loop " << r.u32(t + 12) << L"    outro " << r.u32(t + 16)
              << L"    offset " << r.u32(t + 20) << L"    blend " << r.f32(t) << L" / " << r.f32(t + 4);
        }
    }
}

void sequences(const Chunk& r, ExtractedEntry&, std::wostream& s) {
    const size_t p = r.pointer_size(), a = r.array_ptr_size();
    const auto sequences = r.rows(r.root, 8 + a);
    s << L"Animation sequences (anic)    " << sequences.count << L" sequences\r\n";
    size_t remaining_steps = 1000000;
    for (size_t i = 0; i < sequences.count; ++i) {
        const auto variants = r.rows(sequences[i] + 8, 20 + 3 * a);
        next_line(s);
        s << token(r.bytes().u64(sequences[i])) << L"    Variants: " << variants.count;
        for (size_t j = 0; j < variants.count; ++j) {
            const size_t v = variants[j];
            const auto stages = r.rows(v + 20, 3);
            const auto steps = r.rows(v + 20 + a, 9 + 2 * p);
            const auto triggers = r.rows(v + 20 + 2 * a, 9);
            if (steps.count > remaining_steps) throw PreviewFull{};
            remaining_steps -= steps.count;
            uint64_t duration = 0;
            for (size_t k = 0; k < steps.count; ++k) {
                const auto movement = r.pointer(steps[k] + 9 + p, 4);
                const auto action = r.pointer(steps[k] + 9, 4);
                if (movement || action) duration += r.u32(movement ? movement : action);
            }
            next_line(s);
            s << L"    " << token(r.bytes().u64(v)) << L"    " << duration << L" ms    Steps: " << steps.count
              << L"    Triggers: " << triggers.count << L"    Stages: " << stages.count
              << L"    Blend: " << r.f32(v + 12) << L" / " << r.f32(v + 16);
        }
    }
}

// A lone ANIM contains a serialized Granny clip, with offsets relative to
// the beginning of the inner byte array. Mesh models have an animation bank.
void animation(const Chunk& r, ExtractedEntry&, std::wostream& s) {
    const size_t p = r.pointer_size();
    if (r.sptr(r.root)) throw InvalidChunk{};
    const auto data = r.rows(r.root + p, 1);
    const auto relocations = r.rows(r.root + p + r.array_ptr_size(), 4);
    if (data.count < p + 16) throw InvalidChunk{};
    const core::Bytes clip(r.data() + data.first, data.count);
    const size_t name = p == 8 ? clip.u64(0) : clip.u32(0);
    if (name >= data.count) throw InvalidChunk{};
    const float duration = clip.f32(p), step = clip.f32(p + 4);
    if (!std::isfinite(duration) || duration < 0 || !std::isfinite(step) || step < 0)
        throw InvalidChunk{};
    s << L"Animation clip (MODL / ANIM)\r\nName: ";
    if (name) {
        for (size_t i = name; i < data.count && i - name < 256 && clip.u8(i); ++i)
            s << wchar_t(clip.u8(i));
    }
    s << L"\r\nDuration: " << duration << L" s";
    if (step > 0)
        s << L"\r\nFrames: " << std::round(double(duration) / step) << L"    FPS: " << 1.0 / step;
    s << L"\r\nOversampling: " << clip.f32(p + 8) << L"\r\nTrack groups: " << clip.u32(p + 12)
      << L"\r\nGranny data: " << data.count << L" bytes    Relocations: " << relocations.count;
}

} // namespace

bool preview_asset_pack(ExtractedEntry& entry) {
    struct Handler {
        const char* container;
        const char* chunk;
        uint16_t version;
        void (*read)(const Chunk&, ExtractedEntry&, std::wostream&);
    };
    static constexpr Handler handlers[] = {
        {"hvkC", "havk", 16, collision}, {"mpsd", "shad", 1, shadow},
        {"mMet", "Main", 0, metadata}, {"cmaC", "main", 1, collision_manifest},
        {"prlt", "mfst", 2, portals}, {"AFNT", "AFNT", 0, bitmap_fonts},
        {"emoc", "anim", 3, emotes}, {"anic", "seqn", 0, sequences},
        {"MODL", "ANIM", 25, animation}
    };
    const auto& d = entry.decompressed;
    core::PackfileHeader h;
    if (!core::read_header(d, h)) return false;
    if (std::memcmp(h.container, "MODL", 4) == 0) {
        const core::Bytes b(d);
        const size_t pos = h.header_size;
        if (!b.match(pos, "ANIM", 4) || pos + 8 + b.u32(pos + 4) != d.size()) return false;
    }
    for (const auto& handler : handlers) {
        if (std::memcmp(h.container, handler.container, 4)) continue;
        const std::wstring name(handler.container, handler.container + 4);
        entry.kind = PreviewKind::Text;
        entry.text_preview = L"Missing or malformed " + name + L" data.";
        for (const auto& c : core::chunks(d)) {
            if (std::memcmp(c.name, handler.chunk, 4)) continue;
            if (c.version != handler.version) {
                entry.text_preview = L"Unsupported " + name + L" chunk version " + std::to_wstring(c.version);
                return true;
            }
            std::wostringstream text;
            try {
                handler.read(Chunk(d, h.pointer_size, c), entry, text);
            } catch (const InvalidChunk&) {
                return true;
            } catch (const PreviewFull&) {
                text << L"\r\n... Preview truncated.";
            }
            entry.text_preview = std::move(text).str();
            return true;
        }
        return true;
    }
    return false;
}

} // namespace castlemist::extract
