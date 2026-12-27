#pragma once

#include "wardrobe.h"
#include "castlemist/format/content_map.h"
#include "castlemist/render/skin_infusion.h"

#include <nlohmann/json.hpp>
#include <stdexcept>

namespace castlemist::ui {

struct CharacterPiece {
    gw2bgfxview::Slot slot;
    uint32_t item, skin;
    db::DyeIds dyes{};
};

struct CharacterImport {
    std::wstring rig;
    std::vector<CharacterPiece> pieces;
    uint32_t infusion = 0;
    bool secondSet = false;
};

// Accept one /v2/characters/:id object or the minimal tools/gw2_api.py export.
inline CharacterImport readCharacter(const nlohmann::json& doc) {
    using Json = nlohmann::json;
    using gw2bgfxview::Slot;
    auto id = [](const Json& value) -> uint32_t {
        if (value.is_null()) return 0;
        if (value.is_number_unsigned() && value <= UINT32_MAX) return value.get<uint32_t>();
        throw std::invalid_argument("Invalid API ID");
    };
    CharacterImport out;
    out.rig = core::from_ascii(doc.at("race").get<std::string>() + doc.at("gender").get<std::string>());
    const Json* rows = doc.contains("equipment") ? &doc.at("equipment") : nullptr;
    if (doc.contains("equipment_tabs") && doc.at("equipment_tabs").is_array()) {
        for (const auto& tab : doc.at("equipment_tabs")) {
            if (tab.value("is_active", false) || (doc.contains("active_equipment_tab") &&
                tab.contains("tab") && tab.at("tab") == doc.at("active_equipment_tab"))) {
                rows = &tab.at("equipment");
                break;
            }
        }
    }
    if (!rows || !rows->is_array()) throw std::invalid_argument("Missing equipment");
    const std::map<std::string, Slot> slots{
        {"Helm", Slot::Head}, {"Coat", Slot::Chest}, {"Leggings", Slot::Legs},
        {"Boots", Slot::Boots}, {"Shoulders", Slot::Shoulders}, {"Gloves", Slot::Gloves},
        {"Backpack", Slot::Back}, {"WeaponA1", Slot::MainHand}, {"WeaponA2", Slot::OffHand},
        {"WeaponB1", Slot::MainHand}, {"WeaponB2", Slot::OffHand}
    };
    std::vector<CharacterPiece> secondary;
    bool firstSet = false;
    for (const auto& row : *rows) {
        const auto name = row.value("slot", "");
        const auto location = row.value("location", "");
        if (!slots.contains(name) || location == "Armory" || location == "LegendaryArmory") continue;
        CharacterPiece piece{slots.at(name), id(row.at("id")), row.contains("skin") ? id(row.at("skin")) : 0};
        if (!piece.item && !piece.skin) continue;
        if (row.contains("dyes") && !row.at("dyes").is_null()) {
            const auto& dyes = row.at("dyes");
            if (!dyes.is_array() || dyes.size() > piece.dyes.size()) throw std::invalid_argument("Invalid dyes");
            for (size_t i = 0; i < dyes.size(); ++i) piece.dyes[i] = id(dyes[i]);
        }
        if (name.starts_with("WeaponB")) secondary.push_back(piece);
        else {
            if (name.starts_with("WeaponA")) firstSet = true;
            out.pieces.push_back(piece);
        }
    }
    if (!firstSet && !secondary.empty()) {
        out.secondSet = true;
        out.pieces.insert(out.pieces.end(), secondary.begin(), secondary.end());
    }
    // Rings and accessories can change the skin without having any wardrobe
    // mesh. Match the weapon set selected above and ignore aquatic gear.
    for (const auto& row : *rows) {
        if (!row.contains("infusions") || row.at("infusions").is_null()) continue;
        const auto name = row.value("slot", "");
        const auto location = row.value("location", "");
        if (location == "Armory" || location == "LegendaryArmory") continue;
        if (!slots.contains(name) && name != "Ring1" && name != "Ring2" &&
            name != "Accessory1" && name != "Accessory2" && name != "Amulet") continue;
        if (name.starts_with(out.secondSet ? "WeaponA" : "WeaponB")) continue;
        const auto& infusions = row.at("infusions");
        if (!infusions.is_array()) throw std::invalid_argument("Invalid infusions");
        for (const auto& value : infusions) {
            auto item = id(value);
            if (!out.infusion && gw2bgfxview::find_skin_infusion(item)) out.infusion = item;
        }
    }
    return out;
}

// Resolve against the fitted wardrobe. Item rows may have been deduplicated
// with the skin row, so use the public default_skin before looking for item IDs.
inline std::vector<const WardrobeChoice*> matchPiece(const CharacterPiece& piece, const db::ApiCatalog& api,
                                                     const std::vector<WardrobeChoice>& wardrobe) {
    using gw2bgfxview::Slot;
    auto skin = piece.skin;
    if (!skin && api.item_skins.contains(piece.item)) skin = api.item_skins.at(piece.item);
    std::vector<const WardrobeChoice*> matches;
    for (auto& row : wardrobe) {
        if (piece.slot != row.slot && !(piece.slot == Slot::OffHand && row.slot == Slot::Shield)) continue;
        if (skin ? row.type != cmap::CONTENT_TYPE_SKIN || row.id != skin
                 : row.type != cmap::CONTENT_TYPE_ITEM || row.id != piece.item) continue;
        matches.push_back(&row);
    }
    return matches;
}

} // namespace castlemist::ui
