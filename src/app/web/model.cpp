/// Game 1:1 runs the archive's compiled AMAT programs on the server. Only
/// camera/animation parameters and lossless frames cross the network.
#include "model.h"

#include "castlemist/format/struct_template.h"
#include "castlemist/format/wic_image.h"
#include "castlemist/render/gw2bgfx_view.h"

#include <charconv>
#include <climits>

namespace castlemist::web {
namespace {
namespace view = gw2bgfxview;
constexpr int defaultSize = 768;

template<typename T>
bool parameter(const Query& query, const char* name, T& value, T low, T high) {
    auto it = query.find(name);
    if (it == query.end()) return true;
    const auto& text = it->second;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && value >= low && value <= high;
}

struct Frame {
    int size = defaultSize, clip = -1;
    float yaw = 0, pitch = 0, zoom = 1, time = 0;

    bool parse(const Query& query) {
        return parameter(query, "size", size, 256, 1024) &&
               parameter(query, "clip", clip, -1, INT_MAX) &&
               parameter(query, "yaw", yaw, -6.284f, 6.284f) &&
               parameter(query, "pitch", pitch, -6.284f, 6.284f) &&
               parameter(query, "zoom", zoom, .15f, 5.f) &&
               parameter(query, "time", time, 0.f, 86400.f);
    }

    Response draw(HWND surface) const {
        if (clip >= view::animation_count()) return Response::error(404, "Animation not found");
        // Absolute values let two tabs interleave requests without accumulating
        // each other's camera deltas or advancing a paused animation.
        view::reset_view();
        view::orbit(yaw, pitch);
        view::zoom(zoom);
        if (clip != view::current_animation()) view::set_animation(clip);
        RECT rect{};
        GetClientRect(surface, &rect);
        if (rect.right != size || rect.bottom != size) {
            if (!SetWindowPos(surface, nullptr, 0, 0, size, size,
                              SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE))
                return Response::error(503, "Could not resize the Game 1:1 surface.");
            view::render_at(time); // flush the swapchain reset before readback
        }
        view::request_frame();
        view::render_at(time);
        auto png = wic::encode_opaque_png(size, size, view::captured_frame());
        if (png.empty()) return Response::error(503, "Could not capture the Game 1:1 frame.");
        return {"image/png", std::move(png)};
    }
};

Response describe() {
    using nlohmann::json;
    auto clips = json::array();
    for (int i = 0; i < view::animation_count(); ++i) {
        clips.push_back({{"name", view::animation_name(i)}, {"duration", view::animation_duration(i)}});
    }
    json info = {{"status", view::last_status()}, {"effects", view::uses_shader_time()},
                 {"clips", std::move(clips)}};
    return Response::text("application/json", info.dump(-1, ' ', false, json::error_handler_t::replace));
}
} // namespace

void ModelRenderer::start() {
    std::promise<DWORD> ready;
    auto id = ready.get_future();
    worker = std::jthread([this, ready = std::move(ready)](std::stop_token stop) mutable {
        MSG message{};
        PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE); // create the thread queue
        const DWORD owner = GetCurrentThreadId();
        std::stop_callback quit(stop, [owner] { PostThreadMessageW(owner, WM_QUIT, 0, 0); });
        ready.set_value(owner);
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (!message.hwnd && message.message == WM_APP) {
                std::packaged_task<Response()> job;
                {
                    std::lock_guard guard(lock);
                    job = std::move(pending);
                }
                if (job.valid()) job();
            } else {
                DispatchMessageW(&message);
            }
        }
        view::shutdown();
        if (surface) DestroyWindow(surface);
    });
    threadId = id.get();
}

Response ModelRenderer::load(Gw2Dat& dat, uint32_t id) {
    if (loaded(id)) return {};
    if (!surface) {
        surface = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, defaultSize, defaultSize,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!surface || !view::initialize(surface)) {
            if (surface) DestroyWindow(surface);
            surface = nullptr;
            return Response::error(503, "Game 1:1 could not start Direct3D 11 on the server.");
        }
    }
    current = 0;
    std::string error;
    if (!view::set_model(dat, id - 1, error, view::ModelPreset::FittedArchive)) {
        view::clear_model();
        view::render(); // retire any resources queued during the failed load
        return Response::error(422, "Game 1:1 could not load this model. " + error);
    }
    // Commit uploads even when the browser leaves after asking for metadata.
    view::render_at(0);
    current = id;
    return {};
}

Response ModelRenderer::request(Gw2Dat& dat, uint32_t id, bool frame, const Query& query) {
    Frame camera;
    if (frame && !camera.parse(query)) return Response::error(400, "Invalid model frame parameters");
    if (!view::available()) return Response::error(503, "Game 1:1 requires a build with bgfx.");
    if (!tpl::get_or_auto_load())
        return Response::error(503, "Install the data pack with gw2_packfile.json on the server.");
    if (!worker.joinable()) start();

    std::packaged_task<Response()> job([this, &dat, id, frame, camera] {
        auto result = load(dat, id);
        if (result.status != 200) return result;
        return frame ? camera.draw(surface) : describe();
    });
    auto result = job.get_future();
    {
        std::lock_guard guard(lock);
        pending = std::move(job);
        if (!PostThreadMessageW(threadId, WM_APP, 0, 0)) {
            pending = {};
            return Response::error(503, "Game 1:1 renderer unavailable.");
        }
    }
    return result.get();
}

} // namespace castlemist::web
