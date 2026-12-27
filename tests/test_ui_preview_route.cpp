#include "test_framework.h"
#include "detail/preview_route.h"

using namespace castlemist::ui;

CM_TEST(preview_route, map_takes_priority_over_cached_model) {
    CHECK(choose_game_preview_target(false, true, true) == GamePreviewTarget::MapScene);
    CHECK(choose_game_preview_target(false, true, false) == GamePreviewTarget::MapScene);
    CHECK(!supports_bgfx(GamePreviewTarget::MapScene));
}

CM_TEST(preview_route, model_is_available_when_map_is_hidden) {
    CHECK(choose_game_preview_target(false, false, true) == GamePreviewTarget::ArchiveModel);
    CHECK(supports_bgfx(GamePreviewTarget::ArchiveModel));
}

CM_TEST(preview_route, standalone_character_can_coexist_with_map) {
    CHECK(choose_game_preview_target(true, true, true) == GamePreviewTarget::Character);
    CHECK(choose_game_preview_target(true, false, false) == GamePreviewTarget::Character);
    CHECK(supports_bgfx(GamePreviewTarget::Character));
}

CM_TEST(preview_route, non_model_does_not_enable_bgfx) {
    CHECK(choose_game_preview_target(false, false, false) == GamePreviewTarget::None);
    CHECK(!supports_bgfx(GamePreviewTarget::None));
}

CM_TEST(preview_route, native_map_requires_current_map_not_cached_model) {
    CHECK(supports_native_map(GamePreviewTarget::MapScene,true));
    CHECK(!supports_native_map(GamePreviewTarget::MapScene,false));
    CHECK(!supports_native_map(GamePreviewTarget::ArchiveModel,true));
}
