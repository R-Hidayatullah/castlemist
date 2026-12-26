/// @file Exact chunk version resolution shared by the Structure tab, index and previews.
#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace castlemist::schema {

// An empty string means there is no unambiguous schema for this version.
// A different version can have the same field names at different offsets.
inline std::string chunk_type(const nlohmann::json& doc, const std::string& container,
                              const std::string& chunk, const std::string& version) {
    using Json = nlohmann::json;
    auto lookup = [](const Json& parent, const std::string& key) -> const Json& {
        static const Json missing;
        const auto it = parent.find(key);
        return it == parent.end() ? missing : *it;
    };
    const auto& group = lookup(lookup(doc, "fileTypes"), container);
    for (const auto* registry : {&group, &lookup(doc, "chunks")}) {
        const auto& name = lookup(lookup(*registry, chunk), version);
        if (name.is_string()) return name.get<std::string>();
    }

    // The client can register several tables under the same chunk tag.
    // In particular Main/main are shared with content and navmesh tables.
    // Their usedBy values can be the chunk tag itself, not the PF container.
    const auto& tabs = lookup(lookup(doc, "strucTabs"), chunk);
    if (!tabs.is_array()) return {};
    std::string_view family;
    // MODL's SKEL table is registered under ROOT. The PHYS table also
    // has SKEL v0/v1, plus later versions that cannot describe a model.
    if (container == "MODL" && chunk == "SKEL") family = "ModelFileSkeleton";
    if (container == "MODL" && chunk == "ANIM") family = "ModelFileAnimation";
    if (container == "mMet" && chunk == "Main") family = "PackMapMetadata";
    if (container == "cmaC" && chunk == "main") family = "CollideModelManifest";
    std::string result;
    for (const auto& tab : tabs) {
        const auto& name = lookup(lookup(tab, "versions"), version);
        if (!name.is_string()) continue;
        const auto& type = name.get_ref<const std::string&>();
        bool matches = false;
        for (const auto& user : lookup(tab, "usedBy"))
            if (user == container) matches = true;
        if (!matches && !(family.empty() ? tabs.size() == 1 : type.starts_with(family))) continue;
        if (!result.empty() && result != type) return {};
        result = type;
    }
    return result;
}

} // namespace castlemist::schema
