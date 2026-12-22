#pragma once

#include "castlemist/native/granny_pose.hpp"
#include "castlemist/render/gw2bgfx_view.h"

#include <array>
#include <string_view>

namespace castlemist::gw2bgfxview::detail {

inline bool socket_slot(Slot slot) {
    return slot == Slot::MainHand || slot == Slot::OffHand ||
           slot == Slot::Shield || slot == Slot::Back;
}

inline int find_bone(const std::vector<granny::PoseBone>& bones, std::string_view name) {
    if (name.empty()) return -1;
    for (size_t i = 0; i < bones.size(); ++i)
        if (bones[i].name && name == bones[i].name) return static_cast<int>(i);
    return -1;
}

// Prefer the exact action point over the joint. A merged rig can have
// several hands in different namespaces. Let the user choose those explicitly.
inline int socket_bone(const std::vector<granny::PoseBone>& bones, Slot slot, bool weapon) {
    std::array<std::string_view, 3> names{};
    if (weapon) {
        switch (slot) {
        case Slot::OffHand: names = {"actionpoint:LGripHand", "actionpoint:RGripHand"}; break;
        case Slot::Shield: names = {"actionpoint:Shield", "actionpoint:LGripHand", "actionpoint:RGripHand"}; break;
        case Slot::Back: names = {"actionpoint:CStowBack", "actionpoint:RStowBack", "actionpoint:LStowBack"}; break;
        default: names = {"actionpoint:RGripHand", "actionpoint:LGripHand"}; break;
        }
    } else {
        switch (slot) {
        case Slot::MainHand: names = {"actionpoint:RightHand", "bone:WristR", "bone:HandR"}; break;
        case Slot::OffHand: names = {"actionpoint:LeftHand", "bone:WristL", "bone:HandL"}; break;
        case Slot::Shield: names = {"actionpoint:Shield", "actionpoint:LeftHand", "bone:WristL"}; break;
        case Slot::Back: names = {"actionpoint:CHolsterBack", "actionpoint:RHolsterBack", "bone:Spine03"}; break;
        default: return -1;
        }
    }
    for (auto name : names) {
        int index = find_bone(bones, name);
        if (index >= 0) return index;
    }
    // A fitted cape is authored in body space. Its own back holster is
    // already at the shoulder blades. Align the two holsters exactly once.
    if (weapon && slot == Slot::Back && find_bone(bones, "bone:COGCape") >= 0)
        return find_bone(bones, "actionpoint:CHolsterBack");
    return -1;
}

// Row vectors. First bring the item into grip space, then put the grip at
// the animated socket. The character's inverse bind would cancel its position.
inline void socket_matrix(const float* inverseGrip, const granny::PoseXform& socket, float out[16]) {
    granny::PoseBone source;
    source.invWorld = inverseGrip;
    granny::skinMatrix(source, socket, out);
}

} // namespace castlemist::gw2bgfxview::detail
