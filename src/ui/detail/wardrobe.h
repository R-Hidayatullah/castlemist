#pragma once

#include "castlemist/core/text.h"
#include "castlemist/extract/composite.h"
#include "castlemist/render/gw2bgfx_view.h"

#include <map>
#include <tuple>
#include <unordered_set>

namespace castlemist::ui {

struct WardrobeChoice {
    gw2bgfxview::Slot slot;
    uint32_t file, skin, icon, type, id;
    std::wstring name;

    bool matches(const std::wstring& query) const {
        if (query.empty()) return true;
        if (FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
                            name.c_str(), -1, query.c_str(), -1, nullptr, nullptr, nullptr, 0) >= 0)
            return true;
        return query.front() >= L'0' && query.front() <= L'9' &&
               (std::to_wstring(file) == query || (id && std::to_wstring(id) == query) ||
                (skin && std::to_wstring(skin) == query));
    }
};

// Match once per rig, never per keystroke. Only an exact component token
// and type can redirect a different race's model to the current rig.
inline std::vector<WardrobeChoice> buildWardrobe(Gw2Dat& dat, const db::ApiCatalog& api,
                                                const extract::composite::Catalog& catalog, int race) {
    using gw2bgfxview::Slot;
    using db::ApiCatalog;
    using Component = extract::composite::Component;
    std::vector<WardrobeChoice> rows;
    std::map<std::pair<uint64_t, uint8_t>, const Component*> active;
    std::unordered_map<uint32_t, const Component*> byBase;
    std::unordered_set<uint32_t> named;
    const bool fitted = race >= 0 && race < int(catalog.races.size());
    if (fitted) {
        for (const auto& piece : catalog.races[race].files)
            if (piece.model) active.try_emplace({piece.token, piece.type}, &piece);
        for (const auto& rig : catalog.races) {
            for (const auto& piece : rig.files) {
                auto it = active.find({piece.token, piece.type});
                const auto* target = it == active.end() ? nullptr : it->second;
                for (auto file : {piece.model, piece.overlap}) {
                    if (file) byBase.try_emplace(get_by_base_id(dat, file), target);
                }
            }
        }
        // Prefer the actual equipped model when there are shared aliases.
        for (const auto& piece : catalog.races[race].files)
            if (piece.model) byBase[get_by_base_id(dat, piece.model)] = &piece;
    }
    auto icon = [&](uint64_t key) {
        auto found = api.icons.find(key);
        return found == api.icons.end() ? 0u : found->second;
    };
    for (const auto& model : api.equipment) {
        const auto key = ApiCatalog::key(model.type, model.id);
        auto name = api.names.find(key);
        if (name == api.names.end()) continue;
        auto file = model.file;
        auto add = [&](Slot slot) {
            if (slot == Slot::Count) return;
            auto image = icon(key);
            if (!image && model.skin) image = icon(ApiCatalog::key(66, model.skin));
            rows.push_back({slot, file, model.skin, image, model.type, model.id, name->second});
            named.insert(file);
        };
        auto target = byBase.find(model.base);
        if (target != byBase.end()) {
            if (!target->second) continue;
            file = target->second->model;
            add(model.type == 51 ? Slot::Outfit : gw2bgfxview::componentSlot(target->second->type));
        } else if (model.kind == "Back") add(Slot::Back);
        else if (model.kind == "Outfit") add(Slot::Outfit);
        else if (model.kind == "Weapon/Shield") add(Slot::Shield);
        else if (model.kind.starts_with("Weapon/") || model.kind.empty()) {
            add(Slot::MainHand);
            add(Slot::OffHand);
            // Older indexes have names and icons but no equipment class.
            if (model.kind.empty()) { add(Slot::Back); add(Slot::Shield); }
        } else if (model.kind == "Armor/Coat") add(Slot::Chest);
        else if (model.kind == "Armor/Gloves") add(Slot::Gloves);
        else if (model.kind == "Armor/Boots") add(Slot::Boots);
        else if (model.kind == "Armor/Leggings") add(Slot::Legs);
        else if (model.kind == "Armor/Shoulders") add(Slot::Shoulders);
        else if (model.kind.starts_with("Armor/Helm")) add(Slot::Head);
    }
    if (fitted) {
        for (const auto& piece : catalog.races[race].files) {
            if (!piece.model || named.contains(piece.model)) continue;
            auto slot = gw2bgfxview::componentSlot(piece.type);
            if (slot == Slot::Count) continue;
            // Whole-body outfits occupy a chest record that hides the limbs.
            if (piece.type == 9 && piece.layout == 3 && (piece.hideFlags & 0x5800) == 0x5800)
                slot = Slot::Outfit;
            auto name = core::from_ascii(extract::composite::componentName(piece.token));
            rows.push_back({slot, piece.model, 0, 0, 0, 0, name.empty() ? L"Model" : name});
        }
    }
    // Many item IDs (rarities, levels) share a skin and name. Keep a single
    // row for those, preferring the skin, and retain distinct item names.
    auto key = [](const auto& row) { return std::tie(row.name, row.slot, row.file, row.skin); };
    std::sort(rows.begin(), rows.end(), [&](const auto& a, const auto& b) {
        if (key(a) != key(b)) return key(a) < key(b);
        if (a.type != b.type) return a.type > b.type;
        return a.id < b.id;
    });
    rows.erase(std::unique(rows.begin(), rows.end(), [&](const auto& a, const auto& b) {
        return key(a) == key(b);
    }), rows.end());
    return rows;
}

} // namespace castlemist::ui
