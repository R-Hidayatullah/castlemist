#include "castlemist/extract/composite.h"
#include "castlemist/extract/texture_source.h"
#include "internal.h"

#include <cstring>
#include <mutex>

namespace castlemist::extract::composite {

std::shared_ptr<const Catalog> catalog(Gw2Dat& dat) {
    // Both the extraction worker and the UI use the same immutable body table.
    static std::mutex mutex;
    static std::string path;
    static uint32_t crc;
    static std::shared_ptr<const Catalog> cached;
    const auto base = get_by_base_id(dat, 154681);
    if (!base || base > dat.mft_data_list.size()) return std::make_shared<Catalog>();
    const auto& entry = dat.mft_data_list[base - 1];
    std::lock_guard lock(mutex);
    if (cached && path == dat.file_info.file_path && crc == entry.crc) return cached;
    try {
        auto parsed = readCatalog(decompress_by_index(dat, base - 1));
        cached = std::make_shared<Catalog>(std::move(parsed));
        path = dat.file_info.file_path;
        crc = entry.crc;
        return cached;
    } catch (const std::exception&) { return std::make_shared<Catalog>(); }
}

const Component* findModel(Gw2Dat& dat, const Catalog& catalog, uint32_t base, int& race) {
    // An MFT row can have several filenames. Only one need occur in cmpc.
    for (auto file : get_by_file_id(dat, base)) {
        if (!file) continue;
        if (auto* c = catalog.find(file, race)) return c;
    }
    return nullptr;
}

// Mesh UVs address the 1024-square composite. Source sheets include padding.
Atlas assemble(Gw2Dat& dat, const Catalog& catalog, const Component& piece, int race,
               int channel, uint32_t face) {
    Atlas out;
    if (race < 0 || race >= int(catalog.races.size()) || channel < 0 || channel > 2) return out;
    const auto& files = catalog.races[race].files;
    std::vector<const Component*> layers;
    // Exposed skin on a glove, boot or chest uses a different rectangle on
    // the same sheet. The first skin style supplies these uncovered areas.
    auto add = [&](int type) {
        for (const auto& c : files)
            if (c.type == type && c.color) { layers.push_back(&c); break; }
    };
    if (piece.type == 8) add(1);
    if (piece.type == 9) {
        add(0);
        if (piece.layout == 3) {
            // A full outfit also exposes feet, hands and legs.
            add(1);
            add(2);
            add(3);
        }
    }
    if (piece.type == 10) add(2);
    if (piece.type == 12) add(3);
    if (piece.type == 11 || piece.type == 6 || piece.type == 7) {
        const auto* f = face ? catalog.find(face, race) : nullptr;
        if (f && f->type == 5) layers.push_back(f);
        else add(5);
    }
    layers.push_back(&piece);
    std::vector<uint8_t> atlas(1024*1024*4, channel == 2 ? 0 : 255);
    if (channel == 1)
        for (size_t i = 0; i < atlas.size(); i += 4) atlas[i] = atlas[i+1] = 128;
    bool painted = false;
    for (auto* layer : layers) {
        auto file = channel ? layer->normal : layer->color;
        if (channel == 2) {
            // PackCompositeSkinPatternV20: chest, face, feet, hands, legs, ears.
            constexpr int pattern[] = {0, 2, 3, 4, -1, 1, -1, 5};
            if (layer->type >= std::size(pattern) || pattern[layer->type] < 0) continue;
            file = catalog.races[race].pattern[pattern[layer->type]];
        }
        if (!file) continue;
        atex::Image image;
        try {
            // Blit rectangles use full-resolution pixels even in reduced mode.
            auto source = load_texture_source(dat, file, true);
            const auto& t = source.texture;
            if (t.width > 4096 || t.height > 4096) continue;
            image = atex::decode(t, 0);
            out.texture.fileId = file;
            out.texture.baseId = source.baseId;
        } catch (const std::exception&) { continue; }
        if (image.width <= 0 || image.height <= 0 || image.rgba.size() != size_t(image.width)*image.height*4)
            continue;
        auto rects = catalog.layouts[layer->layout][regionIndex(layer->type)];
        if (rects.empty()) continue;
        // Full outfits are filed as chests but the source already uses
        // atlas coordinates for all equipment. Keep skin regions separate.
        bool outfit = layer->type == 9 && image.width == 1024 && image.height == 1024;
        if (outfit) {
            for (int i = 1; i <= 8; ++i) {
                const auto& extra = catalog.layouts[layer->layout][i];
                rects.insert(rects.end(), extra.begin(), extra.end());
            }
        }
        if (layer->type == 6) rects = {{0, 0, 1024, 512}};
        if (layer->type == 8 || layer->type == 10) {
            auto& extra = catalog.layouts[layer->layout][layer->type == 8 ? 3 : 4];
            rects.insert(rects.end(), extra.begin(), extra.end());
        }
        uint32_t left = outfit ? 0 : 1024, top = left;
        for (auto r : rects) {
            left = std::min(left, r.x);
            top = std::min(top, r.y);
        }
        if (channel == 0) {
            auto& regions = layer->type <= 5 || layer->type == 7 ? out.skin : out.equipment;
            regions.insert(regions.end(), rects.begin(), rects.end());
        }
        for (auto r : rects) {
            for (uint32_t y = 0; y < r.height && r.y-top+y < unsigned(image.height); ++y) {
                auto x = r.x-left;
                if (x >= unsigned(image.width)) continue;
                size_t width = std::min(r.width, unsigned(image.width)-x);
                std::memcpy(&atlas[((r.y+y)*1024+r.x)*4],
                            &image.rgba[((r.y-top+y)*image.width+x)*4], width*4);
                painted = true;
            }
        }
    }
    if (painted) {
        auto& tex = out.texture;
        tex.width = tex.height = 1024;
        tex.rgba = std::move(atlas);
        tex.fmt = "Composite";
        tex.channels = channel == 1 ? "RG" : "RGBA";
        tex.isNormal = channel == 1;
        tex.hasCutout = channel == 0 && compute_alpha_cutout(tex.rgba);
        tex.mipCount = 1;
    }
    return out;
}

} // namespace castlemist::extract::composite
