#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace castlemist::model {

// Test only the interval advanced by a rendered frame. Both endpoints are
// clip-local. A wrap visits the tail before the head, including time zero.
// A seek between draws never enters this interval.
template<class Events, class Emit>
void visit_events(const Events& events, float before, float after, bool starting, Emit emit) {
    if (!std::isfinite(before) || !std::isfinite(after)) return;
    if (after < before) {
        for (const auto& e : events) if (e.seconds > before) emit(e);
        for (const auto& e : events) if (e.seconds <= after) emit(e);
    } else {
        for (const auto& e : events)
            if ((e.seconds > before || (starting && before == 0)) && e.seconds <= after) emit(e);
    }
}

// ANIM sometimes contains nearly identical contact pairs for two variants
// of a stride. Collapse those pairs independently for each foot.
struct FootContacts {
    std::vector<float> phases;

    void add(float phase) {
        if (phase >= 0 && phase <= 1) phases.push_back(phase == 1 ? 0 : phase);
    }
    void finish() {
        std::sort(phases.begin(), phases.end());
        auto last = phases.begin();
        for (float phase : phases)
            if (last == phases.begin() || phase - last[-1] > .05f) *last++ = phase;
        phases.erase(last, phases.end());
        if (phases.size() > 1 && phases.front()+1-phases.back() <= .05f) phases.pop_back();
    }
    bool crossed(float from, float to) const {
        for (float phase : phases)
            if (to < from ? phase > from || phase <= to : phase > from && phase <= to) return true;
        return false;
    }
};

} // namespace castlemist::model
