#pragma once

#include "detail/manifest_lookup.h"
#include "castlemist/native/gw2dat.h"

#include <windows.h>

namespace castlemist::ui {

constexpr UINT_PTR ID_TOOLS_MODEL_RENDERER = 1033;

// Keep IDs one-based up to the boundary with the Game 1:1 renderer.
inline uint32_t resolve_model_base(Gw2Dat& dat, ManifestId id, bool fileSelected) {
    if (!id.value || id.field == IdField::Asset) return 0;
    const bool file = id.field == IdField::File || (id.field == IdField::Any && fileSelected);
    const auto base = file ? get_by_base_id(dat, id.value) : id.value;
    return base <= dat.mft_data_list.size() ? base : 0;
}

void launch_model_renderer(HWND owner);
int run_model_renderer(int show, int argc, wchar_t** argv);

} // namespace castlemist::ui
