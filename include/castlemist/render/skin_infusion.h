#pragma once

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace castlemist::gw2bgfxview {

// Public item IDs from the GW2 items catalog. Stat variants share a look.
// The colors and patterns are preview approximations for exposed skin.
struct SkinInfusion {
    enum Pattern { Tint, Stars, Mineral, Embers };
    const wchar_t* name;
    std::array<uint32_t, 8> items;
    COLORREF color;
    Pattern pattern = Tint;
};

inline constexpr SkinInfusion skinInfusions[] = {
    {L"Abyssal Infusion", {94010,94024,94028,94039,94078,94079,94090,94091}, RGB(34,25,67)},
    {L"Celestial Infusion (Blue)", {81761,81779,81811,81878,81919,81991,85989,86347}, RGB(39,83,188), SkinInfusion::Stars},
    {L"Celestial Infusion (Red)", {81783,81792,81814,81927,82062,82070,85646,85833}, RGB(146,43,167), SkinInfusion::Stars},
    {L"Crystal Infusion", {88770,88732,88876,88603,88771,88871,88683,88522}, RGB(199,140,247), SkinInfusion::Mineral},
    {L"Deldrimor Stoneskin Infusion", {94481,94484,94487,94543,94572,94583,94584,94609}, RGB(144,139,133), SkinInfusion::Mineral},
    {L"Ember Infusion", {89010,89015,89021,89038,89040,89046,89060,89065}, RGB(87,44,38), SkinInfusion::Embers},
    {L"Frost Legion Infusion", {93720,93758,93773,93775,93829,93858,93906,93920}, RGB(133,209,255), SkinInfusion::Mineral},
    {L"Mystic Infusion", {90966,90977,90982,91050,91054,91086,91099,91111}, RGB(177,134,255)},
    {L"Phospholuminescent Infusion", {79639,79653,79661,79665,79669,79674,85863,85885}, RGB(169,255,98)},
    {L"Polyluminescent Undulating Infusion (Black)", {81624,81709,81810,81877,82013,82039,85974,86248}, RGB(47,47,53)},
    {L"Polyluminescent Undulating Infusion (Green)", {81612,81678,81727,81948,81988,82055,85682,86183}, RGB(64,245,83)},
    {L"Polyluminescent Undulating Infusion (Orange)", {81809,81847,81864,81881,81911,81930,85694,86310}, RGB(255,118,24)},
    {L"Polyluminescent Undulating Infusion (Teal)", {81641,81653,81655,81777,81858,81959,86068,86312}, RGB(21,218,211)},
    {L"Winter's Heart Infusion", {79943,79957,79959,79978,79994,80063,85718,85734}, RGB(214,244,255)}
};

inline const SkinInfusion* find_skin_infusion(uint32_t item) {
    for (const auto& infusion : skinInfusions)
        if (std::find(infusion.items.begin(), infusion.items.end(), item) != infusion.items.end())
            return &infusion;
    return nullptr;
}

} // namespace castlemist::gw2bgfxview
