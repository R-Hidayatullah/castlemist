#include "sound_script.h"
#include "castlemist/native/gw2model.hpp"
#include <algorithm>
#include <cmath>
#include <tuple>

namespace castlemist::extract {

using model::tokenizeBoneName;

uint64_t SoundScript::resolve(uint64_t cue) const {
    if (samples.contains(cue)) return cue;
    const auto handler = handlers.find(cue);
    if (handler == handlers.end()) return 0;
    if (handler->second && samples.contains(handler->second)) return handler->second;

    // These handlers assemble names from runtime properties. Preview the
    // local player, normal terrain and a generic swing. The last four bits
    // encode the numbered variation, separate from the twelve letters.
    const uint64_t suffix = cue & (uint64_t{15} << 60);
    const auto base = cue ^ suffix;
    if (suffix) {
        for (const char* kind : {"", "tl", "mtl", "cst"}) {
            if (base == tokenizeBoneName(std::string("hswoosh")+kind))
                return tokenizeBoneName(std::string("lswsh")+kind) | suffix;
        }
        return 0;
    }
    auto property = [&](const char* name, const char* fallback) {
        auto it = properties.find(tokenizeBoneName(name));
        return it == properties.end() ? tokenizeBoneName(fallback) : it->second;
    };
    for (const auto& [level, weight, intensity] : {
            std::tuple{"sm","l",1}, {"md","m",3}, {"lg","h",5}}) {
        if (cue == tokenizeBoneName(std::string("hcrtfoot")+level)) {
            const auto foot = property("foottype", "sf");
            const auto size = property("sizetype", "m");
            std::string name = "crtfoot";
            name += foot == tokenizeBoneName("hd") ? "hd" : foot == tokenizeBoneName("hf") ? "hf" :
                    foot == tokenizeBoneName("rk") ? "rk" : "sf";
            name += weight;
            name += size == tokenizeBoneName("l") ? "l" : size == tokenizeBoneName("s") ? "s" : "m";
            return tokenizeBoneName(name);
        }
        for (const char* kind : {"bodyfall", "landfall"})
            if (cue == tokenizeBoneName(std::string("h")+kind+level))
                return tokenizeBoneName(kind) | (uint64_t(intensity) << 60);
    }
    // Water and movement handlers forward their sample name to a mixer.
    for (const char* name : {"wtrstrokesm","wtrstrokemd","wtrstrokelg","wtrstrokexs",
                             "wtrkicksm","wtrkicklg","wtrjabsm","wtrjablg","wtrjumpsm",
                             "wtrjumpmd","wtrjumplg","wtrdripssm","wtrdripslg"})
        if (cue == tokenizeBoneName(std::string("h")+name)) return tokenizeBoneName(name);
    return 0;
}

void SoundScript::bind(ModelPreview& model, Gw2Dat& dat) const {
    model.soundVariants.clear();
    std::unordered_map<uint64_t, uint64_t> resolved;
    for (size_t i = 0; i < model.soundTracks.size(); ++i) {
        auto& track = model.soundTracks[i];
        track.events.clear();
        const auto& clip = model.animClips[i];
        if (!(clip.duration > 0) || !std::isfinite(clip.duration)) continue;
        auto add = [&](float seconds, uint64_t cue) {
            if (seconds > clip.duration) return;
            auto [it, first] = resolved.try_emplace(cue);
            if (first) {
                const auto name = resolve(cue);
                auto group = samples.find(name);
                if (!name || group == samples.end()) return;
                auto& files = model.soundVariants[name];
                if (files.empty()) {
                    for (auto file : group->second)
                        if (get_by_base_id(dat, file)) files.push_back(file);
                    if (files.empty()) { model.soundVariants.erase(name); return; }
                }
                it->second = name;
            }
            if (it->second) track.events.push_back({seconds, it->second});
        };
        if (auto key = markers.find(track.token); key != markers.end()) {
            for (const auto& marker : key->second) add(marker.seconds, marker.cue);
        } else if (!track.contacts.empty()) {
            const auto step = tokenizeBoneName(clip.name.find("walk") != std::string::npos
                                                 ? "grssfwkto" : "grssfrnto");
            for (float phase : track.contacts) add(phase * clip.duration, step);
        }
        std::stable_sort(track.events.begin(), track.events.end(),
                         [](const auto& a, const auto& b) { return a.seconds < b.seconds; });
    }
}

} // namespace castlemist::extract
