# =============================================================================
# castlemist unit tests
#
# One executable per layer, so a failure names the layer immediately and a test
# binary only links what it is actually testing -- a `core` failure can never be
# caused by a Direct3D device that would not create.
#
#   ctest --preset debug
#   build/debug/bin/cm_test_native.exe method0   # run one group directly
#
# Tests that need a real Gw2.dat, a sound device or a GPU skip themselves rather
# than fail; see docs/testing.md.
# =============================================================================

add_library(castlemist_test_framework STATIC framework/test_main.cpp)
target_include_directories(castlemist_test_framework
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/framework")

# -----------------------------------------------------------------------------
# castlemist_add_test(<layer> SOURCES <files...> DEPS <targets...>
#                             [PRIVATE_HEADERS <dirs...>])
#
# PRIVATE_HEADERS grants access to a layer's internal headers (internal.h,
# detail/state.h, detail/app_state.h) for the tests that exercise the seams
# between a layer's own files.
# -----------------------------------------------------------------------------
function(castlemist_add_test layer)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPS;PRIVATE_HEADERS" ${ARGN})
    set(_target cm_test_${layer})

    add_executable(${_target} ${ARG_SOURCES})
    target_link_libraries(${_target} PRIVATE castlemist_test_framework ${ARG_DEPS})
    castlemist_link_runtime(${_target})
    if (ARG_PRIVATE_HEADERS)
        target_include_directories(${_target} PRIVATE ${ARG_PRIVATE_HEADERS})
    endif()
    set_target_properties(${_target} PROPERTIES FOLDER "castlemist/tests")

    add_test(NAME ${layer} COMMAND ${_target})
    set_tests_properties(${layer} PROPERTIES TIMEOUT 120)
endfunction()

castlemist_add_test(native
    SOURCES test_native_method0.cpp test_native_atex.cpp test_native_dat.cpp
            test_native_samples.cpp
            test_native_amat.cpp test_native_pose.cpp
            test_native_variant.cpp
    DEPS    castlemist::native)

castlemist_add_test(core
    SOURCES test_core_bitmap_glyphs.cpp
            test_core_npc_data.cpp
            test_core_bytes.cpp
            test_core_packfile.cpp
            test_core_text.cpp
            test_core_env.cpp
    DEPS    castlemist::core)

castlemist_add_test(format
    SOURCES test_format_dds.cpp
            test_format_chat_link.cpp
            test_format_strs.cpp
            test_format_template_generator.cpp
    DEPS    castlemist::format)

# gen-template through gw2dat_cli itself: a missing --out and an invalid exe both fail
# with a JSON error and leave an existing template alone. (tools/ is added after tests/;
# the generator expression is resolved once both are.)
if (CASTLEMIST_BUILD_TOOLS)
    add_test(NAME cli_gen_template
             COMMAND "${CMAKE_COMMAND}" -DCLI=$<TARGET_FILE:gw2dat_cli>
                     -DDIR=${CMAKE_BINARY_DIR}/tests/cli_gen_template
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/gen_template.cmake")
    set_tests_properties(cli_gen_template PROPERTIES TIMEOUT 60)

    find_package(Python3 QUIET COMPONENTS Interpreter)
    if (Python3_Interpreter_FOUND)
        if (CASTLEMIST_RC)
            add_test(NAME cli_web
                     COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/web.py"
                             $<TARGET_FILE:castlemist> $<TARGET_FILE:gw2index>)
            set_tests_properties(cli_web PROPERTIES TIMEOUT 60)
        endif()
        add_test(NAME cli_api_character
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/api_character.py")
        add_test(NAME cli_map_overlays
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/map_overlays.py")
        add_test(NAME cli_topography
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/topography.py"
                         $<TARGET_FILE:gw2dat_cli>)
        set_tests_properties(cli_topography PROPERTIES TIMEOUT 60)
        add_test(NAME cli_decoder_options
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/decoder_options.py"
                         $<TARGET_FILE:gw2dat_cli>)
        set_tests_properties(cli_decoder_options PROPERTIES TIMEOUT 60)
        add_test(NAME cli_texture_index
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/texture_index.py"
                         $<TARGET_FILE:gw2index>)
        set_tests_properties(cli_texture_index PROPERTIES TIMEOUT 60)
        add_test(NAME cli_manifest_index
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/manifest_index.py"
                         $<TARGET_FILE:gw2index>)
        set_tests_properties(cli_manifest_index PROPERTIES TIMEOUT 60)
        add_test(NAME cli_asset_types
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/asset_types.py"
                         $<TARGET_FILE:gw2index> $<TARGET_FILE:gw2dat_cli>)
        set_tests_properties(cli_asset_types PROPERTIES TIMEOUT 60)
        add_test(NAME cli_asset_names
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/asset_names.py"
                         $<TARGET_FILE:gw2index> $<TARGET_FILE:gw2names>)
        set_tests_properties(cli_asset_names PROPERTIES TIMEOUT 60)
        add_test(NAME cli_hero_ui_ids
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cli/hero_ui_ids.py"
                         $<TARGET_FILE:gw2dat_cli>)
        set_tests_properties(cli_hero_ui_ids PROPERTIES TIMEOUT 60)
    endif()
endif()

castlemist_add_test(db
    SOURCES test_db_index.cpp test_db_update_tracker.cpp test_db_npc_browser.cpp
    DEPS    castlemist::db ext::sqlite)

castlemist_add_test(media
    SOURCES test_media_audio.cpp
    DEPS    castlemist::media)

castlemist_add_test(extract
    SOURCES test_extract_classify.cpp test_asset_formats.cpp
            test_extract_summary.cpp test_extract_pimg.cpp test_extract_terrain.cpp
            test_homestead_preview.cpp
    DEPS    castlemist::extract
    PRIVATE_HEADERS "${PROJECT_SOURCE_DIR}/src/extract")

# End-to-end extraction against a real Gw2.dat. Skips itself when the archive is
# absent, so it is safe to leave enabled; GW2_TEST_DAT overrides the location.
castlemist_add_test(dat
    SOURCES test_extract_dat.cpp
    DEPS    castlemist::extract)
set_tests_properties(dat PROPERTIES TIMEOUT 600)

castlemist_add_test(sim
    SOURCES test_sim_cloth.cpp
    DEPS    castlemist::sim)

castlemist_add_test(render
    SOURCES test_render_math.cpp test_render_terrain.cpp test_render_preview_rig.cpp test_render_character.cpp test_render_native_map_plan.cpp
            test_path_trace.cpp
    DEPS    castlemist::render
    PRIVATE_HEADERS "${PROJECT_SOURCE_DIR}/src/render")

if (NOT CASTLEMIST_SHARED_LAYERS)
    target_compile_definitions(cm_test_render PRIVATE CASTLEMIST_TEST_TERRAIN_WARP)
endif()

castlemist_add_test(ui
    SOURCES test_ui_layout.cpp test_ui_hero_art.cpp test_ui_hero_surface.cpp test_ui_preview_route.cpp
            test_ui_manifest_lookup.cpp
    DEPS    castlemist::ui
    PRIVATE_HEADERS "${PROJECT_SOURCE_DIR}/src/ui")
