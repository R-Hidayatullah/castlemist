#pragma once

#include <cstdint>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

struct Gw2Dat;

namespace castlemist::pathtrace {

struct Triangle {
    glm::vec3 a, b, c;
};
using Mesh = std::vector<Triangle>;

/// One frozen Game 1:1 frame. Camera space is left handed, in model radii.
struct Frame {
    int width = 0, height = 0;
    std::vector<uint32_t> bgra;
    glm::mat4 modelToView{1};
    float scaleX = 1, scaleY = 1, nearZ = .02f, farZ = 9;
    uint32_t background = 0x20242b;
};

/// Called synchronously after each complete pass. The pixels are borrowed.
using Progress = std::function<void(int samples, const std::vector<uint32_t>& pixels)>;
/// Empty result on success or cancellation, otherwise a diagnostic for the viewer.
std::string render(const Mesh& mesh, const Frame& frame, int samples, std::stop_token stop,
                   const Progress& progress);

} // namespace castlemist::pathtrace

namespace castlemist::gw2bgfxview {

/// Load a standalone model in bind pose and retain its opaque triangles for tracing.
bool set_trace_model(Gw2Dat& dat, uint32_t mft_index, pathtrace::Mesh& mesh, std::string& error);
/// Refit a static model to the current viewport and turn long end-on meshes.
void reset_trace_view(const pathtrace::Mesh& mesh);
/// Called only on the bgfx thread, before starting a CPU render.
bool capture_trace_frame(pathtrace::Frame& frame);

} // namespace castlemist::gw2bgfxview
