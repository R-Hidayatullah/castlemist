#include "test_framework.h"
#include "castlemist/render/path_trace.h"
#include "castlemist/render/gw2bgfx_view.h"
#include "castlemist/format/struct_template.h"
#include "castlemist/format/wic_image.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace castlemist::pathtrace;
namespace view = castlemist::gw2bgfxview;

namespace {
Frame fixture() {
    Frame frame;
    frame.width = 9;
    frame.height = 7;
    frame.bgra.assign(63, 0xff808080);
    frame.bgra[30] = 0xff20242b;
    return frame;
}
const Mesh plane{{{-1,-1,2},{1,-1,2},{1,1,2}}, {{-1,-1,2},{1,1,2},{-1,1,2}}};
}

CM_TEST(path_trace, progressive_deterministic_and_preserves_uncovered_pixels) {
    auto frame = fixture();
    std::vector<uint32_t> pixels;
    int count = 0;
    auto error = render(plane, frame, 4, {}, [&](int pass, const auto& image) {
        CHECK_EQ(pass, ++count);
        CHECK_EQ(image.size(), frame.bgra.size());
        CHECK_EQ(image.front(), frame.bgra.front());
        CHECK_EQ(image[30], frame.bgra[30]);
        pixels = image;
    });
    CHECK(error.empty());
    CHECK_EQ(count, 4);
    CHECK_NE(pixels[31], frame.bgra[31]);
    CHECK(render(plane, frame, 4, {}, [&](int pass, const auto& image) {
        if (pass == 4) CHECK(pixels == image);
    }).empty());
    frame.modelToView[3][0] = 20.f;
    CHECK_FALSE(render(plane, frame, 1, {}, [](int, const auto&) {}).empty());
}

CM_TEST(path_trace, hidden_geometry_occludes_light_and_cancellation_stops_passes) {
    // A box behind the near clip plane is invisible to the camera but
    // intercepts every light path. Include enough faces for a BVH split.
    auto frame = fixture();
    frame.nearZ = 1.9f;
    Mesh box = plane;
    auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {
        box.push_back({a,b,c});
        box.push_back({a,c,d});
    };
    quad({-1,-1,1},{-1,1,1},{1,1,1},{1,-1,1});
    for (float s : {-1.f, 1.f}) {
        quad({s,-1,1},{s,1,1},{s,1,2},{s,-1,2});
        quad({-1,s,1},{1,s,1},{1,s,2},{-1,s,2});
    }
    std::stop_source cancel;
    int last = 0;
    CHECK(render(box, frame, 32, cancel.get_token(), [&](int pass, const auto& image) {
        CHECK((image[31] & 255) < 90);
        last = pass;
        if (pass == 2) cancel.request_stop();
    }).empty());
    CHECK_EQ(last, 2);
    frame.bgra.clear();
    CHECK_FALSE(render(box, frame, 1, {}, [](int, const auto&) {}).empty());
}

CM_TEST(path_trace, png_exports_bgra_as_opaque_without_flipping_rows) {
    wchar_t path[MAX_PATH]{};
    CHECK(GetTempFileNameW(std::filesystem::temp_directory_path().c_str(), L"cmr", 0, path));
    struct Cleanup {
        const wchar_t* path;
        ~Cleanup() { DeleteFileW(path); }
    } cleanup{path};
    CHECK(castlemist::wic::save_opaque_png(path, 1, 2, {0x00123456, 0x804411ff}));
    std::ifstream file(std::filesystem::path(path), std::ios::binary);
    std::vector<uint8_t> data(std::istreambuf_iterator<char>(file), {});
    auto decoded = castlemist::wic::decode(data.data(), data.size());
    CHECK(decoded && decoded->width == 1 && decoded->height == 2);
    CHECK(decoded->rgba == std::vector<uint8_t>({0x12, 0x34, 0x56, 255, 0x44, 0x11, 0xff, 255}));
    auto png = castlemist::wic::encode_opaque_png(1, 2, {0x00123456, 0x804411ff});
    auto memory = castlemist::wic::decode(png.data(), png.size());
    CHECK(memory && memory->width == 1 && memory->height == 2 && memory->rgba == decoded->rgba);
    CHECK(castlemist::wic::encode_opaque_png(2, 2, {0}).empty());
}

CM_TEST(path_trace, archive_frame_matches_the_game_camera) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    const auto base = get_by_base_id(dat, 1875296);
    if (!base) SKIP("model absent from archive");
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    struct Window {
        HWND hwnd = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 192, 144,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~Window() { view::shutdown(); if (hwnd) DestroyWindow(hwnd); }
    } window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    Mesh mesh;
    CHECK(view::set_trace_model(dat, base - 1, mesh, error));
    CHECK(!mesh.empty());
    std::vector<uint32_t> gameFrames[2];
    for (int angle = 0; angle < 2; ++angle) {
        Frame frame;
        CHECK(view::capture_trace_frame(frame));
        gameFrames[angle] = frame.bgra;
        CHECK_EQ(frame.width, 192);
        CHECK_EQ(frame.height, 144);
        int changed = 0, covered = 0;
        CHECK(render(mesh, frame, 1, {}, [&](int, const auto& image) {
            for (size_t i = 0; i < image.size(); ++i) {
                if ((frame.bgra[i] & 0xffffff) == frame.background) CHECK_EQ(image[i], frame.bgra[i]);
                else ++covered;
                changed += image[i] != frame.bgra[i];
            }
        }).empty());
        CHECK(covered > 150);
        CHECK(changed > covered * .8);
        if (auto prefix = std::getenv("GW2_TEST_FRAME_PREFIX"); prefix && angle == 0) {
            const std::filesystem::path game = std::string(prefix) + "game.png";
            const std::filesystem::path traced = std::string(prefix) + "traced.png";
            CHECK(castlemist::wic::save_opaque_png(game.c_str(), frame.width, frame.height, frame.bgra));
            CHECK(render(mesh, frame, 8, {}, [&](int n, const auto& pixels) {
                if (n == 8)
                    CHECK(castlemist::wic::save_opaque_png(traced.c_str(), frame.width, frame.height, pixels));
            }).empty());
        }
        view::orbit(.7f, .3f);
        view::zoom(.85f);
    }
    // Check the web preset against untraced Game 1:1 at both camera angles.
    CHECK(view::set_model(dat, base - 1, error, view::ModelPreset::FittedArchive));
    view::orbit(.7f, .3f);
    view::zoom(.85f);
    view::request_frame();
    view::render_at(0);
    CHECK(view::captured_frame() == gameFrames[1]);
    view::reset_view();
    view::request_frame();
    view::render_at(0);
    CHECK(view::captured_frame() == gameFrames[0]);
}
