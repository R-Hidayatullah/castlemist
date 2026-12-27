#pragma once

namespace castlemist::ui {

// The independent bgfx surface is a single-model/character viewer. A loaded
// map is not a bgfx model, even if a previous archive model is still cached.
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

} // namespace castlemist::ui
