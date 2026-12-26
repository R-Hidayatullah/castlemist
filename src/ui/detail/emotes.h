#pragma once

#include "castlemist/native/gw2model.hpp"
#include <map>
#include <unordered_set>

namespace castlemist::ui {

// Match only clips this rig actually decoded. Multi-part sequences often
// have separate intro, loop and exit clips. Prefer the loop for preview.
inline std::map<std::string, int> emoteClips(const std::vector<uint64_t>& tokens,
                                             int count, const char* (*name)(int)) {
    std::unordered_set<uint64_t> table(tokens.begin(), tokens.end());
    std::map<std::string, int> choices;
    std::map<std::string, int> priority;
    for (int i = 0; i < count; ++i) {
        std::string clip = name(i);
        clip.erase(clip.find_last_not_of(" ") + 1);
        for (char& c : clip) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        int rank = 2;
        if (clip.ends_with("04") || clip.ends_with("08") || clip.ends_with("12")) {
            rank = clip.ends_with("08") ? 3 : clip.ends_with("04") ? 1 : 0;
            clip.resize(clip.size() - 2);
        }
        if (clip.empty() || !table.contains(model::tokenizeBoneName(clip))) continue;
        if (clip.starts_with("uge") && clip.size() > 3) clip.erase(0, 3);
        if (!choices.contains(clip) || priority[clip] < rank) {
            choices[clip] = i;
            priority[clip] = rank;
        }
    }
    return choices;
}

} // namespace castlemist::ui
