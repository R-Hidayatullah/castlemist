#pragma once

namespace castlemist::ui {

// Route map scenes to their own progressive loader, never to set_model().
enum class GamePreviewTarget { None, MapScene, ArchiveModel, Character };

constexpr GamePreviewTarget choose_game_preview_target(bool character,
                                                        bool map_shown,
                                                        bool archive_model) {
    if (character) return GamePreviewTarget::Character;
    if (map_shown) return GamePreviewTarget::MapScene;
    if (archive_model) return GamePreviewTarget::ArchiveModel;
    return GamePreviewTarget::None;
}

constexpr bool supports_bgfx(GamePreviewTarget target) {
    return target == GamePreviewTarget::ArchiveModel || target == GamePreviewTarget::Character;
}

constexpr bool supports_native_map(GamePreviewTarget target, bool current_map) {
    return target == GamePreviewTarget::MapScene && current_map;
}

} // namespace castlemist::ui
