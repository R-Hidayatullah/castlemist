#pragma once

#include "http.h"
#include "castlemist/native/gw2dat.h"

#include <future>
#include <mutex>
#include <thread>
#include <windows.h>

namespace castlemist::web {

// Browser serializes requests. Keep the bgfx singleton, its hidden swapchain
// and the last model on one thread regardless of which HTTP worker accepts.
class ModelRenderer {
public:
    bool loaded(uint32_t id) const { return current == id; }
    Response request(Gw2Dat& dat, uint32_t id, bool frame, const Query& query);

private:
    HWND surface{};
    DWORD threadId{};
    uint32_t current = 0;
    std::mutex lock;
    std::packaged_task<Response()> pending;
    std::jthread worker;

    void start();
    Response load(Gw2Dat& dat, uint32_t id);
};

} // namespace castlemist::web
