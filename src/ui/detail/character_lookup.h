#pragma once

#include "castlemist/format/chat_link.h"

#include <string_view>

namespace castlemist::ui {

// The chat inspector accepts partial payloads for diagnosis. Equipping a
// piece needs a complete, unambiguous ID, including the reserved zero byte.
struct CharacterLookup {
    uint32_t id = 0;
    bool skinLink = false;
};

inline CharacterLookup characterLookup(std::wstring_view text) {
    constexpr auto space = L" \r\t\n\u00a0";
    auto first = text.find_first_not_of(space);
    if (first == text.npos) return {};
    text = text.substr(first, text.find_last_not_of(space) - first + 1);
    if (text.find_first_not_of(L"0123456789") == text.npos) {
        uint32_t id = 0;
        for (auto c : text) {
            unsigned digit = c - L'0';
            if (id > (UINT32_MAX - digit) / 10) return {};
            id = id * 10 + digit;
        }
        return {id, false};
    }
    if (text.starts_with(L"[&") && text.ends_with(L"]")) {
        text.remove_prefix(2);
        text.remove_suffix(1);
    } else if (text.starts_with(L"&")) {
        text.remove_prefix(1);
    }
    if (text.ends_with(L"=")) text.remove_suffix(1);
    if (text.size() != 7 || text.back() != L'A' ||
        text.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/") != text.npos)
        return {};
    auto decoded = chat::decode(std::string(text.begin(), text.end()));
    if (!decoded.ok || decoded.header != 0x0a || decoded.raw.size() != 5 ||
        decoded.raw.back() || !decoded.primary_id) return {};
    return {decoded.primary_id, true};
}

} // namespace castlemist::ui
