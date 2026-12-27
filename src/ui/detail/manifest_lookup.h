#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <string_view>

namespace castlemist::ui {

enum class IdField { Any, Asset, File, Base };

struct ManifestId {
    IdField field = IdField::Any;
    uint32_t value = 0; // zero is reserved for missing or invalid IDs

    bool matches(uint32_t asset, uint32_t file, uint32_t base) const {
        if (!value) return false;
        switch (field) {
        case IdField::Asset: return value == asset;
        case IdField::File: return value == file;
        case IdField::Base: return value == base;
        default: return value == asset || value == file || value == base;
        }
    }
};

inline ManifestId parse_manifest_id(std::wstring_view text) {
    auto trim = [&] {
        while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) text.remove_prefix(1);
        while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) text.remove_suffix(1);
    };
    trim();
    auto prefix = [&](std::wstring_view label) {
        if (text.size() < label.size()) return false;
        for (size_t i = 0; i < label.size(); ++i) {
            wchar_t c = text[i];
            if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
            if (c != label[i]) return false;
        }
        text.remove_prefix(label.size());
        trim();
        return true;
    };
    ManifestId result;
    if (prefix(L"asset:")) result.field = IdField::Asset;
    else if (prefix(L"file:")) result.field = IdField::File;
    else if (prefix(L"base:")) result.field = IdField::Base;
    uint64_t number = 0;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9') return result;
        number = number * 10 + (c - L'0');
        if (number > UINT32_MAX) return result;
    }
    result.value = uint32_t(number);
    return result;
}

struct LanguageCoverage {
    uint32_t flags;
    size_t total, found;
    bool has_other_version;
};
using LanguageGroups = std::map<uint32_t, LanguageCoverage>;

// A fully resolved peer with the same flags is evidence that this archive
// contains the matching language tier. Minimal text groups have different flags.
inline bool language_pack_absent(const LanguageGroups& groups, uint32_t id) {
    auto it = groups.find(id);
    if (it == groups.end()) return false;
    const auto& group = it->second;
    if (!(group.flags & 8) || !group.total || group.found || group.has_other_version) return false;
    return std::any_of(groups.begin(), groups.end(), [&](const auto& pair) {
        const auto& peer = pair.second;
        return peer.flags == group.flags && peer.total && peer.total == peer.found;
    });
}

} // namespace castlemist::ui
