/// @file
/// @brief Versioned standalone GW2 packfile previews. The field meanings
/// and verified fallback layouts use gw2rustbrowser as a format reference.
#include "internal.h"
#include "asset_layout.h"
#include "castlemist/format/struct_template.h"
#include "castlemist/native/packfile_schema.hpp"
#include "castlemist/native/packfile_wire.hpp"
#include "castlemist/core/packfile.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <cmath>
#include <cwchar>
#include <dxgiformat.h>
#include <sstream>
#include <unordered_set>

namespace castlemist::extract {
namespace {

using namespace asset;

std::wstring token(uint64_t value);

void collision(Record root, ExtractedEntry& out, std::wostream& s) {
    const auto& r = root.chunk;
    const auto meshes = root.rows(root.has("collisions") ? "collisions" : "meshes");
    const auto blockers = root.has("blockers") ? root.rows("blockers") : Rows{};
    const auto states = root.has("animations") ? root.rows("animations") : Rows{};
    s << L"\r\nHavok collision (hvkC)\r\nMeshes: " << meshes.count
      << L"    Blockers: " << blockers.count << L"    States: " << states.count << L"\r\n";
    model::Extractor::MapCollision geometry;
    for (size_t i = 0; i < meshes.count; ++i) {
        const auto faces = meshes.record(i).rows("indices", "word");
        const auto vertices = meshes.record(i).rows("vertices", "float3");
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
        const auto parts = states.record(i).rows("collisionIndices", "dword");
        const auto fences = states.record(i).rows("blockerIndices", "dword");
        s << L"  " << token(states.record(i).token("sequence")) << L"    " << parts.count
          << L" meshes, " << fences.count << L" blockers\r\n";
    }
    if (states.count > 32) s << L"  ...\r\n";
    // Some entries only have blocker loops. Give their actual coordinates
    // in model units instead of submitting a model with an empty index buffer.
    if (geometry.indices.empty()) {
        for (size_t i = 0; i < blockers.count && i < 64; ++i) {
            const auto points = blockers.record(i).rows("vertices", "float3");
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

void shadow(Record root, ExtractedEntry& out, std::wostream& s) {
    const auto& r = root.chunk;
    const auto dims = root.address("shadowDims", "dword2"), tile = root.address("tileDims", "dword2");
    const size_t w = r.u32(dims), h = r.u32(dims + 4);
    const size_t tw = r.u32(tile), th = r.u32(tile + 4);
    if (!w || !h || !tw || !th || w > 65536 || h > 65536 || tw > 65536 || th > 65536)
        throw InvalidChunk{};
    const auto tiles = root.rows("tiles");
    const size_t columns = (w + tw - 1) / tw;
    if (tiles.count != columns * ((h + th - 1) / th) || tiles.count > 65536) throw InvalidChunk{};

    // Preserve the source aspect ratio while limiting the overview to 16 MiB.
    const size_t scale = (std::max(w, h) + 2047) / 2048;
    const size_t width = (w + scale - 1) / scale, height = (h + scale - 1) / scale;
    std::vector<uint8_t> pixels(width * height * 4);
    size_t uniform = 0, detail = 0;
    for (size_t i = 0; i < tiles.count; ++i) {
        const auto row = tiles.record(i);
        const auto mode = row.number("compressionMode");
        const auto data = row.rows("bytes", "byte");
        float level = 0;
        if (mode == 0 && data.count >= 4) {
            level = r.f32(data.first);
            ++uniform;
        } else if (mode == 2 && data.count) {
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
    const auto* eye = root.layout.find("shadowEye");
    const auto* dir = root.layout.find("shadowDir");
    if (eye && dir && root.pos + std::max(eye->offset, dir->offset) + 12 <= r.end) {
        const size_t e = root.address("shadowEye", "float3"), d = root.address("shadowDir", "float3");
        s << L"Light position: " << r.f32(e) << L", " << r.f32(e + 4) << L", " << r.f32(e + 8)
          << L"\r\nDirection: " << r.f32(d) << L", " << r.f32(d + 4) << L", " << r.f32(d + 8) << L"\r\n";
    }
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
constexpr auto preview_char_limit = 1024 * 1024;
void next_line(std::wostream& s) {
    if (s.tellp() >= preview_char_limit) throw PreviewFull{};
    s << L"\r\n";
}

void metadata(Record root, ExtractedEntry&, std::wostream& s) {
    const auto maps = root.rows("maps");
    s << L"Map metadata (mMet)    " << maps.count << L" maps\r\n\r\nMap ID\tMap type";
    for (size_t i = 0; i < maps.count; ++i) {
        next_line(s);
        s << maps.record(i).number("mapId") << L'\t' << maps.record(i).number("mapType");
    }
}

void bitmap_fonts(Record root, ExtractedEntry& out, std::wostream& s) {
    const auto& r = root.chunk;
    const auto fonts = root.rows("fonts");
    if (fonts.count > 4096) throw InvalidChunk{};
    s << L"Bitmap fonts (AFNT)    " << fonts.count << L" fonts\r\nGlyph file IDs by Unicode range";
    std::vector<core::BitmapFont> descriptors;
    descriptors.reserve(fonts.count);
    for (size_t i = 0; i < fonts.count; ++i) {
        next_line(s);
        const auto font = fonts.record(i);
        const auto& refs = font.field("glyphs", "array");
        if (refs.element != "filename" || refs.count != core::font_ranges.size()) throw InvalidLayout{};
        core::BitmapFont descriptor;
        descriptor.width = font.number("width"); descriptor.height = font.number("height");
        if (descriptor.width > 255 || descriptor.height > 255) throw InvalidLayout{};
        s << L"\r\nFont " << i << L"    " << descriptor.width << L" x " << descriptor.height;
        for (size_t j = 0; j < core::font_ranges.size(); ++j) {
            auto id = r.file(font.pos + refs.offset + j * r.pointer_size());
            descriptor.file_ids[j] = id;
            if (id) s << L"\r\n    " << id << L"    " << core::font_ranges[j].name;
        }
        descriptors.push_back(descriptor);
    }
    out.bitmap_fonts = std::move(descriptors);
}

void collision_manifest(Record root, ExtractedEntry&, std::wostream& s) {
    const auto& r = root.chunk;
    const auto entries = root.rows("files");
    s << L"Model collision manifest (cmaC)    " << entries.count << L" records"
      << L"\r\n\r\nModel file ID\tCollision file ID\tAsset path";
    for (size_t i = 0; i < entries.count; ++i) {
        next_line(s);
        const auto row = entries.record(i);
        s << row.file("modelFile") << L'\t' << row.file("collisionFile") << L'\t';
        if (row.has("modelFileStr")) {
            const auto field = row.address("modelFileStr", "wchar_ptr");
            if (auto name = r.pointer(field, 2))
                s << r.wstring(field, std::min<size_t>(1024, (r.end - name) / 2));
        }
        const auto scales = row.rows("scales", "float");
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

void portals(Record root, ExtractedEntry& out, std::wostream& s) {
    const auto& r = root.chunk;
    const auto maps = root.rows("mapArray");
    auto identifier = [&](Record row) {
        return row.has("mapGUID") ? guid(r, row.address("mapGUID", "byte16")) : std::to_wstring(row.number("mapId"));
    };
    s << L"Portal manifest (prlt)    " << maps.count << L" maps";
    auto location = [&](Record row) {
        const size_t pos = row.address("position", "float3");
        std::wostringstream text;
        text << L"(" << r.f32(pos) << L", " << r.f32(pos + 4) << L", " << r.f32(pos + 8)
             << L")    radius " << row.real("radius");
        return text.str();
    };
    // prlt/mfst is the PortalLoader's map -> start -> filenames hierarchy.
    // Retain all starts even when the text dump hits its limit. Tokens repeat,
    // including zero, so the two ordinal fields identify rows within this file.
    std::vector<ContentObject> objects;
    std::vector<uint32_t> files;
    std::unordered_set<uint32_t> seen;
    size_t references = 0, start_count = 0;
    bool abbreviated = false;
    auto room = [&] {
        if (s.tellp() < preview_char_limit) return true;
        abbreviated = true;
        return false;
    };
    for (size_t i = 0; i < maps.count; ++i) {
        const auto exits = maps.record(i).rows("mapRedirectorArray");
        const auto starts = maps.record(i).rows("mapStartArray");
        const auto map = identifier(maps.record(i));
        // Limit cumulative expansion of aliased arrays in malformed packs.
        start_count += starts.count;
        if (start_count > 250000) throw InvalidChunk{};
        if (room())
            s << L"\r\n\r\nMap " << i + 1 << L"   " << map << L"    Starts: " << starts.count << L"    Exits: " << exits.count;
        for (size_t j = 0; j < exits.count && room(); ++j) {
            s << L"\r\n  Exit " << exits.record(j).number("token") << L" -> " << identifier(exits.record(j));
            s << L"    " << location(exits.record(j));
        }
        for (size_t j = 0; j < starts.count; ++j) {
            const auto start = starts.record(j);
            const auto models = start.rows("modelArray");
            references += models.count;
            if (references > 4000000) throw InvalidChunk{};
            ContentObject object;
            object.type = uint32_t(i + 1);
            object.id = uint32_t(j + 1);
            object.data_id = start.number("token");
            object.name.assign(map.begin(), map.end());
            auto point = location(start);
            object.labels.emplace_back(point.begin(), point.end());
            if (room())
                s << L"\r\n  Start " << object.data_id << L"    " << point << L"    Models: " << models.count;
            for (size_t k = 0; k < models.count; ++k) {
                const auto file = models.record(k).file("filename");
                if (file) {
                    object.assets.push_back(file);
                    if (seen.insert(file).second) files.push_back(file);
                }
                // Reserve space for subsequent maps, exits and starts.
                if (references > 12000 || !room()) { abbreviated = true; continue; }
                s << L"\r\n    File ID " << file << L"    type " << models.record(k).number("type")
                  << L"    flags " << models.record(k).number("flags");
            }
            objects.push_back(std::move(object));
        }
    }
    if (abbreviated) {
        s << L"\r\nPortal listing abbreviated.";
        if (!files.empty()) s << L" Select a start for its complete file list.";
    }
    if (!files.empty()) {
        out.content_objects = std::move(objects);
        out.content_asset_ids = std::move(files);
        out.kind = PreviewKind::Content;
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

void emotes(Record root, ExtractedEntry&, std::wostream& s) {
    const auto emotes = root.rows(root.has("Animation") ? "Animation" : "animations");
    s << L"Emote animations (emoc)    " << emotes.count << L" emotes"
      << L"\r\nTimes in ms. Blend times in seconds.\r\n";
    for (size_t i = 0; i < emotes.count; ++i) {
        const auto row = emotes.record(i);
        const auto timings = row.rows(row.has("Timing") ? "Timing" : "timings");
        next_line(s);
        s << token(row.token(row.has("Token") ? "Token" : "token")) << L"    Variants: " << timings.count;
        for (size_t j = 0; j < timings.count; ++j) {
            const auto t = timings.record(j);
            next_line(s);
            s << L"    File ID " << t.file(t.has("ModelFile") ? "ModelFile" : "modelFileId");
            if (t.has("duration")) s << L"    duration " << t.number("duration");
            else s << L"    intro " << t.number("IntroDuration");
            if (t.has("loopDuration")) s << L"    loop " << t.number("loopDuration");
            if (t.has("LoopDuration")) s << L"    loop " << t.number("LoopDuration");
            if (t.has("OutroDuration")) s << L"    outro " << t.number("OutroDuration");
            if (t.has("StartOffset")) s << L"    offset " << t.number("StartOffset");
            s << L"    blend " << t.real(t.has("BlendIn") ? "BlendIn" : "blendInTime")
              << L" / " << t.real(t.has("BlendOut") ? "BlendOut" : "blendOutTime");
        }
    }
}

void animationTables(const std::vector<uint8_t>& bytes, int width, std::wostream& s) {
    for (const auto& c : core::chunks(bytes)) {
        const Name name(c.name, 4);
        Chunk chunk(bytes, width, c, nullptr);
        if (name == "cnfg" && c.version == 0) {
            chunk.require(c.root, 2*chunk.array_ptr_size());
            s << L"Aim IK configurations " << chunk.u32(c.root)
              << L"    Chain groups " << chunk.u32(c.root + chunk.array_ptr_size()) << L"\r\n";
        } else if (name == "mach" && c.version == 1) {
            Record root{chunk, chunk.layout(name), c.root};
            auto machines = root.rows("machines"), models = root.rows("models");
            s << L"State machines " << machines.count << L"    Model bindings " << models.count;
            for (size_t i = 0; i < std::min<size_t>(models.count, 128); ++i) {
                const auto row = models.record(i);
                next_line(s);
                s << L"    File ID " << row.file("modelFileId") << L"    Machine " << row.number("machineIndex");
            }
            if (models.count > 128) s << L"\r\n    ...";
            s << L"\r\n";
        } else if (name == "fall" && c.version == 0) {
            auto rows = Record{chunk, chunk.layout(name), c.root}.rows("fallbacks");
            s << L"Animation fallbacks " << rows.count;
            for (size_t i = 0; i < std::min<size_t>(rows.count, 128); ++i) {
                const auto row = rows.record(i);
                auto targets = row.rows("targetAnims","qword");
                next_line(s);
                s << L"    " << token(row.token("sourceAnim")) << L" ->";
                for (size_t j = 0; j < std::min<size_t>(targets.count, 16); ++j)
                    s << L"  " << token(chunk.bytes().u64(targets[j]));
            }
            if (rows.count > 128) s << L"\r\n    ...";
            s << L"\r\n";
        }
    }
}

void sequences(Record root, ExtractedEntry& entry, std::wostream& s) {
    const auto sequences = root.rows("sequences");
    s << L"Animation sequences (anic)    " << sequences.count << L" sequences\r\n";
    try { animationTables(entry.decompressed, root.chunk.pointer_size(), s); }
    catch (const InvalidChunk&) { s << L"An auxiliary animation table is incomplete.\r\n"; }
    s << L"\r\nSequences and timing\r\n";
    size_t remaining_steps = 1000000;
    for (size_t i = 0; i < sequences.count; ++i) {
        const auto variants = sequences.record(i).rows("animationData");
        next_line(s);
        s << token(sequences.record(i).token("sequence")) << L"    Variants: " << variants.count;
        for (size_t j = 0; j < variants.count; ++j) {
            const auto v = variants.record(j);
            const auto stages = v.rows("chargeStages");
            const auto steps = v.rows("steps");
            const auto triggers = v.rows("triggers");
            if (steps.count > remaining_steps) throw PreviewFull{};
            remaining_steps -= steps.count;
            uint64_t duration = 0;
            for (size_t k = 0; k < steps.count; ++k) {
                const auto step = steps.record(k);
                const auto movement = step.nested("move");
                const auto action = step.nested("action");
                if (movement.pos || action.pos) duration += (movement.pos ? movement : action).number("duration");
            }
            next_line(s);
            s << L"    " << token(v.token("token")) << L"    " << duration << L" ms    Steps: " << steps.count
              << L"    Triggers: " << triggers.count << L"    Stages: " << stages.count
              << L"    Blend: " << v.real("blendInTime") << L" / " << v.real("blendOutTime");
        }
    }
}

void material(const std::vector<uint8_t>& bytes, int width, std::wostream& s) {
    s << L"Material package (AMAT)\r\n";
    for (const auto& c : core::chunks(bytes)) {
        Chunk chunk(bytes, width, c, nullptr);
        if (!std::memcmp(c.name, "GRMT", 4) && c.version == 6) {
            Record root{chunk, chunk.layout("GRMT"), c.root};
            auto names = root.rows("texTokens", "token64");
            s << L"Texture slots " << root.number("texCount") << L"    Sort order " << root.number("sortOrder")
              << L"    Flags 0x" << std::hex << root.number("flags") << std::dec;
            for (size_t i = 0; i < names.count; ++i) {
                next_line(s);
                s << L"    Slot " << i << L"    " << token(chunk.bytes().u64(names[i]));
            }
            s << L"\r\n";
        }
        if (std::memcmp(c.name, "BGFX", 4) || c.version < 1 || c.version > 3) continue;
        Record root{chunk, chunk.layout(c.version == 3 ? "BGFX3" : "BGFX"), c.root};
        auto shaders = root.rows("shaders"), samplers = root.rows("samplers"), techniques = root.rows("techniques");
        s << L"\r\nBGFX v" << c.version << L"    Shaders " << shaders.count
          << L"    Samplers " << samplers.count << L"    Techniques " << techniques.count;
        for (size_t i = 0; i < techniques.count; ++i) {
            auto tech = techniques.record(i);
            auto passes = tech.rows("passes");
            next_line(s);
            s << L"Technique " << i << L"    Quality 0x" << std::hex << tech.number("quality") << std::dec
              << L"    Passes " << passes.count;
            for (size_t p = 0; p < passes.count; ++p) {
                auto effects = passes.record(p).rows("effects");
                next_line(s);
                s << L"  Pass " << p << L"    Effects " << effects.count;
                for (size_t k = 0; k < effects.count; ++k) {
                    auto row = effects.record(k);
                    auto variants = row.rows("vertexShaderVariants");
                    next_line(s);
                    s << L"    " << token(row.token("token")) << L"    State 0x" << std::hex
                      << row.token("renderState") << std::dec << L"    PS " << row.number("pixelShaderIndex");
                    for (size_t v = 0; v < std::min<size_t>(variants.count, 32); ++v) {
                        auto vs = variants.record(v);
                        s << L"    VS[" << vs.number("variant") << L"] " << vs.number("vertexShaderIndex");
                    }
                }
            }
        }
        s << L"\r\n\r\nDirect3D 11 shader programs";
        for (size_t i = 0; i < shaders.count; ++i) {
            auto row = shaders.record(i);
            next_line(s);
            s << L"    " << (row.number("isPixelShader") ? L"PS " : L"VS ") << i << L"    "
              << row.nested("dx11Shader").rows("data", "byte").count << L" bytes";
        }
        s << L"\r\n";
    }
}

// Older ANIM chunks are banks themselves. Newer ones can point at a bank
// or wrap a Granny byte stream, which has its own internal addressing.
void animation(Record root, ExtractedEntry&, std::wostream& s) {
    const auto& r = root.chunk;
    const size_t p = r.pointer_size();
    const auto bank = root.has("bank") ? root.nested("bank") : root;
    if (bank.pos) {
        s << L"Animation bank (MODL / ANIM)\r\nAnimations: " << bank.rows("animations", "ptr").count;
        if (bank.has("fallbacks")) s << L"\r\nFallbacks: " << bank.rows("fallbacks", "token64").count;
        return;
    }
    const auto anim = root.nested("anim");
    const auto data = anim.rows("animation", "byte");
    const auto relocations = anim.has("pointers") ? anim.rows("pointers", "dword") : Rows{};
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

std::vector<uint64_t> emote_tokens(Gw2Dat& dat) {
    using namespace asset;
    std::vector<uint64_t> result;
    // Stable file ID of the shared emote timing table (not an MFT index).
    const auto base = get_by_base_id(dat, 184803);
    if (!base || base > dat.mft_data_list.size()) return {};
    try {
        auto bytes = decompress_by_index(dat, base - 1);
        core::PackfileHeader h;
        if (!core::is_packfile(bytes, "emoc") || !core::read_header(bytes, h)) return {};
        auto doc = tpl::get_or_auto_load();
        for (const auto& c : core::chunks(bytes)) {
            if (std::memcmp(c.name, "anim", 4)) continue;
            auto type = doc ? schema::chunk_type(*doc, "emoc", "anim", std::to_string(c.version)) : "";
            if (type.empty() && c.version != 3) continue;
            Chunk chunk(bytes, h.pointer_size, c, type.empty() ? nullptr : doc.get());
            Record root{chunk, chunk.layout(type.empty() ? Name("emoc") : Name(type)), chunk.root};
            auto rows = root.rows(root.has("Animation") ? "Animation" : "animations");
            for (size_t i = 0; i < rows.count; ++i) {
                auto row = rows.record(i);
                result.push_back(row.token(row.has("Token") ? "Token" : "token"));
            }
        }
    } catch (const InvalidChunk&) { return {}; }
      catch (const InvalidLayout&) { return {}; }
      catch (const std::exception&) { return {}; }
    return result;
}

static bool preview(ExtractedEntry& entry, const nlohmann::json* doc, bool auto_load) {
    struct Handler {
        const char* container;
        const char* chunk;
        uint16_t builtin_version;
        void (*read)(Record, ExtractedEntry&, std::wostream&);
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
    if (core::is_packfile(d, "AMAT")) {
        entry.kind = PreviewKind::Text;
        std::wostringstream text;
        try { material(d, h.pointer_size, text); }
        catch (const PreviewFull&) { text << L"\r\n... Preview truncated."; }
        catch (const InvalidChunk&) { text << L"\r\nMalformed material table."; }
        catch (const InvalidLayout&) { text << L"\r\nUnsupported material layout."; }
        entry.text_preview = text.str() + L"\r\n" + core::chunk_listing(d);
        return true;
    }
    if (std::memcmp(h.container, "MODL", 4) == 0) {
        // An empty GEOM chunk does not make an animation-only file a model.
        // Use the same checked wire traversal as the other PF consumers.
        constexpr uint32_t anim = 0x4D494E41; // ANIM, little-endian
        if (!pfwire::is_single_payload_chunk(d, anim)) return false;
    }
    for (const auto& handler : handlers) {
        if (std::memcmp(h.container, handler.container, 4)) continue;
        const std::wstring name(handler.container, handler.container + 4);
        entry.kind = PreviewKind::Text;
        entry.text_preview = L"Missing or malformed " + name + L" data.";
        for (const auto& c : core::chunks(d)) {
            if (std::memcmp(c.name, handler.chunk, 4)) continue;
            const auto snapshot = auto_load ? tpl::get_or_auto_load() : nullptr;
            if (auto_load) doc = snapshot.get();
            const auto version = std::to_string(c.version);
            const auto type = doc ? schema::chunk_type(*doc, handler.container, handler.chunk, version) : "";
            const auto label = name + L" chunk version " + std::to_wstring(c.version);
            if (type.empty() && c.version != handler.builtin_version) {
                entry.text_preview = L"Unsupported " + label +
                    L". Generate a new gw2_packfile.json from Gw2-64.exe and load it via File > Load Struct JSON.";
                return true;
            }
            std::wostringstream text;
            text << label << (type.empty() ? L" (built-in)" : L" (JSON: " + std::wstring(type.begin(), type.end()) + L")")
                 << L"\r\n";
            try {
                Chunk chunk(d, h.pointer_size, c, type.empty() ? nullptr : doc);
                const auto& layout = chunk.layout(type.empty() ? Name(handler.container) : Name(type));
                handler.read({chunk, layout, chunk.root}, entry, text);
            } catch (const InvalidLayout&) {
                entry.text_preview = text.str() + L"Incompatible layout. Inspect this chunk in the Structure tab.";
                return true;
            } catch (const nlohmann::json::exception&) {
                entry.text_preview = text.str() + L"Invalid or incomplete JSON schema.";
                return true;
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

bool preview_asset_pack(ExtractedEntry& entry) {
    return preview(entry, nullptr, true);
}

bool preview_asset_pack(ExtractedEntry& entry, const nlohmann::json* doc) {
    return preview(entry, doc, false);
}

} // namespace castlemist::extract
