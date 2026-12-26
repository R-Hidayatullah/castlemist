/// @file
/// @brief The "Game 1:1" surface: GW2's own shaders, geometry and state, on a
///        bgfx device of its own, inside one of the app's child windows.
///
/// The drawing logic here is the same as tools/viewer/gw2bgfx/viewer.cpp -- the
/// AMAT shader blobs go to bgfx::createShader as stored, the effect's
/// renderState goes into the state word the client would have built, vertex
/// buffers upload without repacking, and the layout is what
/// GrFvf_BuildVertexLayout produces. What is new is the lifetime: the tool owns
/// a process, this owns a window, so resources are created and destroyed per
/// model rather than leaked until exit.
///
/// castlemist::render is untouched by this file.

#include "castlemist/render/gw2bgfx_view.h"

#ifndef CASTLEMIST_HAVE_BGFX

// Configured without external/bgfx. Everything still links; the UI asks
// available() and hides the mode.
namespace castlemist::gw2bgfxview {
static const std::string kUnavailable = "built without bgfx (external/bgfx missing)";
bool available() { return false; }
bool initialize(HWND) { return false; }
void shutdown() {}
void on_resize(int, int) {}
bool set_paper_doll_background(unsigned, unsigned, const std::vector<uint8_t>&) { return false; }
void clear_paper_doll_background() {}
void reset_paper_doll_view() {}
void refresh_paper_doll_surface() {}
bool set_model(Gw2Dat&, uint32_t, std::string& error) { error = kUnavailable; return false; }
void clear_model() {}
bool has_model() { return false; }
CharacterMode character_mode() { return CharacterMode::Game; }
bool set_character_mode(CharacterMode) { return false; }
bool equip(Gw2Dat&, Slot, const Equipment&, std::string& error) { error = kUnavailable; return false; }
void unequip(Slot) {}
Equipment equipped(Slot) { return {}; }
COLORREF skin_color() { return CLR_INVALID; }
void set_skin_color(COLORREF) {}
bool can_color(Slot) { return false; }
unsigned dye_mask(Slot) { return 0; }
bool has_mount_dyes() { return false; }
extract::DyeColors mount_colors() { return extract::original_colors; }
void set_mount_colors(const extract::DyeColors&) {}
std::vector<std::wstring> character_races(Gw2Dat&) { return {}; }
std::vector<WardrobeEntry> wardrobe(int, Slot) { return {}; }
uint32_t wardrobe_variant(uint32_t file) { return file; }
int character_race() { return -1; }
bool create_character(Gw2Dat&, int, std::string& error) { error = kUnavailable; return false; }
bool uses_shader_time() { return false; }
std::vector<std::string> bone_names() { return {}; }
std::vector<std::string> equipment_bone_names(Slot) { return {}; }
int base_draw_count() { return 0; }
bool base_draw_visible(int) { return false; }
void set_base_draw_visible(int, bool) {}
void set_mesh_overrides(const model::MeshOverrides&) {}
void request_frame() {}
const std::vector<uint32_t>& captured_frame() { static const std::vector<uint32_t> empty; return empty; }
void orbit(float, float) {}
void zoom(float) {}
void reset_view() {}
void set_rotation_trim(float, float, float) {}
void rotation_trim(float out[3]) { out[0] = out[1] = out[2] = 0.0f; }
void set_force_two_sided(bool) {}
bool force_two_sided() { return false; }
bool has_skeleton() { return false; }
bool is_animating() { return false; }
int skeleton_bone_count() { return 0; }
int animation_count() { return 0; }
const char* animation_name(int) { return ""; }
float animation_duration(int) { return 0.0f; }
uint32_t animation_bank_file(int) { return 0; }
void set_animation(int) {}
int current_animation() { return -1; }
void set_anim_time(float) {}
float anim_time() { return 0.0f; }
void set_playing(bool) {}
bool is_playing() { return false; }
int skinned_draw_count() { return 0; }
void render() {}
const std::string& last_status() { return kUnavailable; }
} // namespace castlemist::gw2bgfxview

#else

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <span>
#include <tuple>
#include <vector>

#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <bx/math.h>

#include "castlemist/extract/entry_extractor.h"
#include "castlemist/extract/texture_source.h"
#include "castlemist/extract/model_effects.h"
#include "castlemist/render/model_renderer.h"
#include "detail/particles.h"
#include "castlemist/format/dds.h"
#include "castlemist/format/struct_template.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/native/granny_pose.hpp"
#include "castlemist/native/gw2_atex.hpp"
#include "castlemist/native/gw2model.hpp"

#include "amat_load.h"
#include "bgfx_draw.h"
#include "gr_fvf.h"
#include "gr_token.h"
#include "detail/equipment.h"
#include "detail/cloth_geometry.h"
#include "detail/character_preview.h"
#include "detail/paper_doll_background.h"
#include "detail/composite.h"

using namespace gw2bgfx;
namespace mdl = castlemist::model;

namespace castlemist::gw2bgfxview {
namespace {

struct Vec4 {
    float v[4];
};

constexpr uint32_t kAssetSamplerFlags = BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC;
constexpr bgfx::ViewId kOpaqueView = 0;
constexpr bgfx::ViewId kPreviewView = 1;

/// Reset flags for the surface. Deliberately NOT `BGFX_RESET_VSYNC`.
///
/// This view lives in a child window and is painted from `WM_PAINT` on the UI
/// thread, so `bgfx::frame()` runs there too. With vsync on, every frame blocks
/// that thread until the next vblank -- about 16 ms.
///
/// That was survivable while the surface only painted on demand: one blocked
/// frame per mouse-drag step is invisible. It stopped being survivable once
/// animation playback started driving a repaint every 16 ms from TIMER_ANIM,
/// because then the UI thread is inside `frame()` essentially all the time. The
/// whole window goes treacly: dragging to rotate stutters or appears to stop
/// outright, and clicking a different entry in the list feels dead.
///
/// The animation timer already paces playback at ~60 fps, so vsync was only
/// adding a blocking wait on top of a cadence that existed anyway. Dropping it
/// gives the message loop its thread back. Tearing is not a concern for a
/// composited child window presenting at the timer's rate.
constexpr uint32_t kResetFlags = BGFX_RESET_MAXANISOTROPY;

/// The paper-doll studio rig, evaluated -- the values the engine supplies that
/// do not come out of the archive. Measured from the client; see
/// docs/research/gw2-engine-uniform-values.md.
const std::map<std::string, Vec4> kEngineUniforms = {
    {"shRed",   {{0.19360f, 0.08209f, 0.13942f, 0.66239f}}},
    {"shGreen", {{0.22712f, 0.09183f, 0.18630f, 0.65143f}}},
    {"shBlue",  {{0.29937f, 0.11538f, 0.25859f, 0.69094f}}},
    {"shSun",       {{-0.46890f, -0.60577f, -0.64279f, 0.0f}}},
    {"shSunColor",  {{0.95120f, 0.99645f, 1.05000f, 1.05f}}},
    {"shSunData",   {{-0.46890f, -0.60577f, -0.64279f, -1.0f}}},
    {"BacklightColor",     {{1.5f, 1.5f, 1.5f, 1.5f}}},
    {"BacklightDirection", {{0.66341f, 0.38302f, -0.64279f, 0.0f}}},
    // Character PS 37 (AMAT base 156199) linearly interpolates x,y,z
    // at light levels 0, .5, 1. Use an identity curve without a map override.
    {"CharLightCurve", {{0.0f, 0.5f, 1.0f, 0.0f}}},
    // Sylvari PS 96 (AMAT 808176) weights glow by saturate(1 - x).
    // Equipment preview uses daylight here.
    {"TimeOfDay", {{1.0f, 0.0f, 0.0f, 0.0f}}},
    // Vegetation doubles this per-instance tint (RGB for leaves, W for bark).
    {"ModelColor", {{0.5f, 0.5f, 0.5f, 0.5f}}},
    // Shadowing off: zero here plus a white gSs15 collapses the chain to
    // "fully lit", the right answer with no shadow-caster pass.
    {"WorldToShadowA", {{0, 0, 0, 0}}},
    {"WorldToShadowB", {{0, 0, 0, 0}}},
    {"WorldToShadowC", {{0, 0, 0, 0}}},
    {"WorldToShadowD", {{0, 0, 0, 0}}},
    {"LightCount",            {{0, 0, 0, 0}}},
    {"LightPointAndSpotData", {{0, 0, 0, 0}}},
    // A VECTOR; broadcasting one value wrecks the specular exponent.
    {"LightBuffer",  {{0.25f, 4.0f, 1.0f / 128.0f, 128.0f}}},
    {"TexelOffset",  {{0, 0, 0, 0}}},
    {"AlphaRef",     {{0.25f, 0.25f, 0.25f, 0.25f}}},
    // fxclr defaults to 0 = "fully faded out", and the stipple-discard shaders
    // then discard every pixel.
    {"fxclr",          {{1, 1, 1, 1}}},
    {"StippleDensity", {{0, 0, 0, 0}}},
    {"StencilId",      {{0, 0, 0, 0}}},
    {"FogColorNearMinusFar", {{0, 0, 0, 0}}},
    {"FogColorFar",          {{0, 0, 0, 0}}},
    {"FogColorHeight",       {{0, 0, 0, 0}}},
    {"FogDepthCue",          {{0, 0, 0, 0}}},
    {"FogParam0",            {{0, 0, 0, 0}}},
    {"TexTransform0A", {{1, 0, 0, 0}}}, {"TexTransform0B", {{0, 1, 0, 0}}},
    {"TexTransform1A", {{1, 0, 0, 0}}}, {"TexTransform1B", {{0, 1, 0, 0}}},
    {"TexTransform2A", {{1, 0, 0, 0}}}, {"TexTransform2B", {{0, 1, 0, 0}}},
    {"TexTransform3A", {{1, 0, 0, 0}}}, {"TexTransform3B", {{0, 1, 0, 0}}},
};

/// Routes bgfx's diagnostics somewhere visible. Without this bgfx logs through
/// bx::debugPrintf, i.e. OutputDebugString, and a failed init says nothing at
/// all. Note BX_TRACE is compiled out unless bgfx was built with
/// BX_CONFIG_DEBUG=1, so in a release build only fatal() ever fires.
struct Callback : public bgfx::CallbackI {
    std::vector<uint32_t> pixels;
    virtual ~Callback() {}
    void fatal(const char* path, uint16_t line, bgfx::Fatal::Enum code, const char* str) override {
        std::fprintf(stderr, "[gw2bgfx FATAL %d] %s:%u: %s\n", (int)code, path, line, str);
    }
    void traceVargs(const char* path, uint16_t line, const char* fmt, va_list ap) override {
        std::fprintf(stderr, "[gw2bgfx] %s:%u: ", path, line);
        std::vfprintf(stderr, fmt, ap);
    }
    void profilerBegin(const char*, uint32_t, const char*, uint16_t) override {}
    void profilerBeginLiteral(const char*, uint32_t, const char*, uint16_t) override {}
    void profilerEnd() override {}
    uint32_t cacheReadSize(uint64_t) override { return 0; }
    bool cacheRead(uint64_t, void*, uint32_t) override { return false; }
    void cacheWrite(uint64_t, const void*, uint32_t) override {}
    void screenShot(const char*, uint32_t width, uint32_t height, uint32_t pitch,
                    const void* data, uint32_t size, bool flip) override {
        if (!data || pitch < width * 4 || size_t(pitch) * height > size) return;
        pixels.resize(size_t(width) * height);
        for (uint32_t y = 0; y < height; ++y) {
            const auto* row = static_cast<const uint8_t*>(data) + (flip ? height - 1 - y : y) * pitch;
            std::memcpy(pixels.data() + size_t(y) * width, row, width * 4);
        }
    }
    void captureBegin(uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, bool) override {}
    void captureEnd() override {}
    void captureFrame(const void*, uint32_t) override {}
};
Callback g_callback;

struct TextureBinding {
    uint8_t slot;
    bgfx::UniformHandle sampler;
    bgfx::TextureHandle texture;
    uint32_t flags;
};

/// One drawable submesh, fully resolved.
struct Draw {
    bgfx::VertexBufferHandle vb = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle ib = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    std::vector<BgfxBlobUniform> vsU, psU;
    std::vector<TextureBinding> textures;
    bool packedNormal = false;
    bgfx::TextureHandle diffuse = BGFX_INVALID_HANDLE, normal = BGFX_INVALID_HANDLE;
    bool visible = true;
    uint64_t visBone = 0;
    bool particles = false;
    bool particleNoise = false;
    bool unmaskedBacklight = false;
    bool samplesScene = false;
    uint32_t sortLayer = 0, sortOrder = 0;
    std::map<uint32_t, std::optional<Vec4>> matConsts;
    size_t meshIndex = 0;
    uint32_t materialIndex = 0;
    /// The state the client would compose for a single-sided surface -- the
    /// effect's cull bits included.
    uint64_t state = 0;
    /// The same state composed with the engine's two-sided bit set, i.e. with
    /// the cull OR skipped. See State::forceTwoSided.
    uint64_t stateTwoSided = 0;
    uint32_t indexCount = 0;

    /// @brief Skeleton bone index per BONE-BINDING SLOT; -1 where unresolved.
    ///
    /// This indirection is the whole trick of GW2 skinning and it is easy to get
    /// wrong. A vertex's `GR_FVF_GROUP` component is four RAW uint8s that index
    /// this geoset's own `boneBindings` table -- NOT the skeleton. Each binding
    /// is a token64 that names a bone, matched through
    /// `castlemist::model::tokenizeBoneName`. So `grbones` is uploaded per draw,
    /// indexed by binding slot, and holds only the bones this geoset actually
    /// touches (2..55 on real models) rather than the whole 294/302-bone rig.
    ///
    /// The engine agrees: `GrFvf.cpp` drops `GR_FVF_GROUP` entirely for geosets
    /// with more than 255 bone bindings, which is exactly the point at which a
    /// uint8 slot index would stop addressing a 255-entry `mat4[255]` palette.
    std::vector<int> boneSlots;

    /// True when the game would skin this draw: the FVF carries both weights and
    /// indices, a rig resolved, and the slot count fits the palette. Drives the
    /// vertex-shader variant, so it is decided at load, not per frame.
    bool skinned = false;

    /// @brief Rig bone this WHOLE geoset hangs off, for a rigid attach; -1 if none.
    ///
    /// A geoset with bone bindings but NO per-vertex weights/indices is GW2's
    /// rigid attach -- a weapon blade, a shoulder pad, a helmet, a belt buckle.
    /// It is the majority case on armour: on model 291977, four of nine geosets
    /// are rigid and only five carry a vertex skin feed.
    ///
    /// The client draws these with a rigid vertex shader, which declares no
    /// `grbones` at all (BgfxDraw_MeshDrawLoop @ 0x140AB2CA0 picks variant 1
    /// only when the mesh flags carry BOTH 0x2 and 0x4). It still animates them,
    /// because every surface carries its OWN transform -- the draw context takes
    /// `surface->transform` from surface+8 -- and for a rigid piece the engine
    /// puts the attach bone's animated world matrix there.
    ///
    /// So the bone folds into this draw's `World`/`WorldView` instead of into a
    /// palette. Without it the piece stays at bind pose while the smooth-skinned
    /// geosets around it animate: the sword hangs in the air, the pauldron slides
    /// off the shoulder. That is the "only part of the model animates" failure.
    int rigidBone = -1;
};

// Parts own their GPU resources. A failed replacement only releases the candidate.
struct Part {
    Equipment item;
    render::ParticleSystem effects;
    mdl::VisibilityBank visibility;
    mdl::MeshOverrides overrides;
    bool effectsStarted = false;
    std::vector<Draw> draws;
    std::map<std::pair<uint32_t, bool>, bgfx::TextureHandle> texByFileId;
    std::vector<uint16_t> whiteTextures;
    bgfx::TextureHandle atlas[3] = {BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE};
    // Rebuild skin tones from original pixels even after repeated changes.
    std::vector<uint8_t> diffuse;
    std::vector<detail::Region> skinRegions;
    bool colorable = false;
    unsigned dyeMask = 0;
    std::optional<extract::MountDyes> mount;
    int socket = -1, grip = -1;
    mdl::Skeleton rig;
    std::vector<granny::PoseBone> bones;
    std::vector<granny::PoseBone> skinBinds;
    std::vector<granny::PoseXform> pose;
    granny::Anim clip;
    float phase = 0;
    std::unordered_map<std::string, int> tracks;
    float world[16]{};
    int skipped = 0, missingTextures = 0;
    int skinned = 0, rigid = 0;
    Part() = default;
    Part(const Part&) = delete;
    Part& operator=(const Part&) = delete;
    ~Part();
};

struct State {
    bool inited = false;
    HWND hwnd = nullptr;
    int width = 16, height = 16;
    bool sizeDirty = false;
    bool paperDollRefresh = false;
    std::unique_ptr<std::FILE, decltype(&std::fclose)> trace{nullptr, &std::fclose};

    std::unique_ptr<Part> body;
    std::map<Slot, std::unique_ptr<Part>> parts;
    std::vector<std::pair<Part*, Draw*>> ordered;
    std::shared_ptr<const detail::Catalog> catalog = std::make_shared<detail::Catalog>();
    int race = -1;
    CharacterMode mode = CharacterMode::Game;
    detail::CharacterPreview preview;
    detail::PaperDollBackground paperDollBackground;
    COLORREF skinColor = CLR_INVALID;
    bool timeDependent = false;
    bool hasParticles = false;
    bgfx::TextureHandle texWhite = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle texCube = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle texFarDepth = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle opaqueScene = BGFX_INVALID_HANDLE;
    bool usesFarDepth = false;
    float encodedFarDepth = 0;
    /// bgfx dedupes uniforms by name internally, but the host still needs a
    /// handle per name to call setUniform. Kept for the device's lifetime.
    std::map<std::string, bgfx::UniformHandle> uniforms;

    /// Bounding-sphere centre in the MODEL's own space, kept so the render-space
    /// centre can be re-derived whenever `base` changes. Storing only the mapped
    /// result meant a trim change left the pivot behind in the old space.
    float centreModel[3] = {0, 0, 0};
    /// The same point through `base`. This is what the trackball pivots about.
    float centre[3] = {0, 0, 0};
    float radius = 1.0f;
    /// Model -> render space (axis conversion + the per-model trim), WITHOUT
    /// the trackball. `world` below is this with the rotation folded in.
    float base[16];
    float world[16];
    float rotTrim[3] = {0, 0, 0};

    /// Trackball orientation, accumulated as a matrix.
    ///
    /// Not Euler yaw/pitch. With angles the camera's up vector has to be
    /// derived from the pitch, and past +-90 deg it inverts: horizontal drags
    /// suddenly spin the other way and the model appears to jump around. This
    /// is the same model castlemist::render uses -- rotate the OBJECT by a
    /// composed increment and leave the camera still -- so the two views
    /// respond to the mouse identically, which is the point of having both.
    float rot[16];
    /// Camera distance as a multiple of the bounding radius, like
    /// castlemist::render's g_dist, so zoom feels the same in both views.
    float distMul = 3.0f;

    /// Draw every surface two-sided instead of honouring the effect's cull bits.
    ///
    /// The client decides this per surface, from the runtime material word's
    /// 0x4000 bit, and that word cannot be rebuilt from the archive yet (see the
    /// note at the `surf.materialFlags` assignment in setModel). With it stuck at
    /// zero NOTHING is two-sided, so every effect's cull applies -- and since
    /// `shaderPassFlags` bit 0 is set on essentially every GW2 effect, that is
    /// CULL_CCW everywhere. GW2 armour is full of single-sided sheet geometry
    /// (capes, tabards, skirts, loincloths, hair cards), and a sheet whose back
    /// faces are culled simply is not there from the other side: orbit under a
    /// character and the underside of the skirt or cape vanishes.
    ///
    /// Defaulting this on is the lesser error. Drawing a genuinely single-sided
    /// surface two-sided costs some fill rate and can show interior facets;
    /// culling a genuinely two-sided one deletes geometry outright, and a
    /// reference view you cannot orbit under is not much of a reference. Toggle
    /// it off (middle-click the surface) for true 1:1 culling.
    bool forceTwoSided = true;

    /// @name Animation
    /// @{
    /// The resolved rig. Owns the bone names and float arrays that `poseBones`
    /// points into, so it must not be reassigned while `poseBones` is alive.
    mdl::Skeleton skel;
    /// Views into `skel.bones`, built once per model (see granny_pose.hpp).
    std::vector<castlemist::granny::PoseBone> poseBones;
    /// Decoded clips. Filtered to the valid ones, in file order -- the SAME
    /// filter castlemist::render's ModelPreview applies, so clip N means the
    /// same clip in both views and one UI selection can drive both.
    std::vector<castlemist::granny::Anim> clips;
    /// Parallel to `clips`: 0 = the model's own ANIM chunk, else the fileId of
    /// the imported animation bank the clip came from.
    std::vector<uint32_t> clipBank;
    /// Track-name lookup for the selected clip; rebuilt on selection, not per
    /// frame (a 400-track rig would otherwise rehash every name every frame).
    std::unordered_map<std::string, int> trackByName;
    int clipIndex = -1;   ///< -1 = bind pose.
    float animTime = 0.0f;
    double effectTime = 0;
    uint64_t lastEffectTick = 0;
    bool playing = false;
    /// Frame clock for `playing`. bgfx has no per-frame delta of its own here.
    uint64_t lastTickMs = 0;
    /// Per-bone model-space pose, recomputed once per frame and shared by every
    /// draw -- the rig is posed once, not once per geoset.
    std::vector<castlemist::granny::PoseXform> pose;
    int skinnedDraws = 0;
    int rigidDraws = 0;
    /// @}

    std::string status;
};
State g;

void openTrace() {
    const wchar_t* path = _wgetenv(L"CASTLEMIST_BGFX_TRACE");
    if (path && *path) g.trace.reset(_wfopen(path, L"a"));
}

void trace(const char* format, ...) {
    if (!g.trace) return;
    va_list args;
    va_start(args, format);
    std::vfprintf(g.trace.get(), format, args);
    va_end(args);
}

std::vector<uint8_t> decomp(Gw2Dat& dat, uint32_t idx, size_t maxBytes = SIZE_MAX) {
    const MftData& e = dat.mft_data_list[idx];
    std::vector<uint8_t> raw = read_entry_bytes(dat.file_info.file_path, e);
    return castlemist::cmp::decode_archive_bytes(raw, e.compression_flag != 0, maxBytes);
}

bgfx::UniformHandle uniformFor(const BgfxBlobUniform& u) {
    auto it = g.uniforms.find(u.name);
    if (it != g.uniforms.end()) return it->second;

    bgfx::UniformType::Enum type = bgfx::UniformType::Vec4;
    if (u.isSampler())      type = bgfx::UniformType::Sampler;
    else if (u.type() == 3) type = bgfx::UniformType::Mat3;
    else if (u.type() == 4) type = bgfx::UniformType::Mat4;

    bgfx::UniformHandle h = bgfx::createUniform(u.name.c_str(), type, std::max<uint8_t>(1, u.num));
    g.uniforms[u.name] = h;
    return h;
}

Part::~Part() {
    for (auto handle : atlas)
        if (bgfx::isValid(handle)) bgfx::destroy(handle);
    for (Draw& d : draws) {
        if (bgfx::isValid(d.vb)) bgfx::destroy(d.vb);
        if (bgfx::isValid(d.ib)) bgfx::destroy(d.ib);
        if (bgfx::isValid(d.program)) bgfx::destroy(d.program);
    }
    // Textures are shared between draws via the fileId cache, so they are freed
    // here rather than per draw. The 1x1 stand-ins are not in this map.
    for (auto& kv : texByFileId)
        if (bgfx::isValid(kv.second) && kv.second.idx != g.texWhite.idx) bgfx::destroy(kv.second);
}

void destroyDraws() {
    g.race = -1;
    if (g.mode == CharacterMode::Wireframe) bgfx::setDebug(BGFX_DEBUG_NONE);
    g.mode = CharacterMode::Game;
    g.skinColor = CLR_INVALID;
    g.timeDependent = false;
    g.hasParticles = false;
    g.trace.reset();
    g.usesFarDepth = false;
    g.ordered.clear();
    g.parts.clear();
    g.body.reset();

    // The rig belongs to the model, not the device: drop it with the draws so a
    // model swap cannot leave the next one posed by the previous one's clips, or
    // leave `poseBones` pointing into a freed bone array.
    g.poseBones.clear();
    g.skel = mdl::Skeleton{};
    g.clips.clear();
    g.clipBank.clear();
    g.effectTime = 0;
    g.lastEffectTick = 0;
    g.trackByName.clear();
    g.pose.clear();
    g.clipIndex = -1;
    g.animTime = 0.0f;
    g.playing = false;
    g.skinnedDraws = 0;
    g.rigidDraws = 0;
}

/// Halves an RGBA8 image with a 2x2 box filter. Used to continue a mip chain
/// past where the file stops: GW2's atex chains bottom out at 4x4, but bgfx
/// sizes a mipped texture for the full chain down to 1x1 and samples whatever
/// is in the tail levels.
std::vector<uint8_t> boxHalve(const std::vector<uint8_t>& src, int w, int h) {
    const int nw = w > 1 ? w >> 1 : 1, nh = h > 1 ? h >> 1 : 1;
    std::vector<uint8_t> dst((size_t)nw * nh * 4);
    for (int y = 0; y < nh; ++y) {
        const int y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
        for (int x = 0; x < nw; ++x) {
            const int x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1);
            const uint8_t* a = &src[((size_t)y0 * w + x0) * 4];
            const uint8_t* b = &src[((size_t)y0 * w + x1) * 4];
            const uint8_t* c = &src[((size_t)y1 * w + x0) * 4];
            const uint8_t* d = &src[((size_t)y1 * w + x1) * 4];
            uint8_t* o = &dst[((size_t)y * nw + x) * 4];
            for (int k = 0; k < 4; ++k)
                o[k] = (uint8_t)((a[k] + b[k] + c[k] + d[k] + 2) >> 2);
        }
    }
    return dst;
}

// bgfx allocates a complete mip chain. Preserve stored levels and extend the tail.
template <typename ReadMip>
bgfx::TextureHandle uploadRgba(int width, int height, bool mipped, uint64_t flags, ReadMip readMip,
                               bgfx::TextureHandle existing = BGFX_INVALID_HANDLE) {
    const auto handle = bgfx::isValid(existing) ? existing :
        bgfx::createTexture2D((uint16_t)width, (uint16_t)height, mipped, 1, bgfx::TextureFormat::RGBA8, flags);
    if (!bgfx::isValid(handle)) return handle;
    try {
        int prevWidth = width, prevHeight = height;
        std::vector<uint8_t> previous;
        for (uint8_t level = 0;; ++level) {
            auto pixels = readMip(level, width, height);
            if (pixels.empty()) {
                if (previous.empty()) throw std::runtime_error("missing top texture mip");
                pixels = boxHalve(previous, prevWidth, prevHeight);
            }
            bgfx::updateTexture2D(handle, 0, level, 0, 0, (uint16_t)width, (uint16_t)height,
                                  bgfx::copy(pixels.data(), (uint32_t)pixels.size()));
            if (!mipped || (width == 1 && height == 1)) break;
            previous = std::move(pixels);
            prevWidth = width;
            prevHeight = height;
            width = std::max(1, width / 2);
            height = std::max(1, height / 2);
        }
    } catch (...) {
        if (!bgfx::isValid(existing)) bgfx::destroy(handle);
        throw;
    }
    return handle;
}

// Standalone models have no map reflection probe. Approximate a studio
// using the preview's key and backlight. Metals sample (rgb / a)^2 from
// this cube, while skin also samples raw RGB in the roughest mips.
bgfx::TextureHandle studioReflections() {
    constexpr uint16_t size = 64;
    auto cube = bgfx::createTextureCube(size, true, 1, bgfx::TextureFormat::RGBA8);
    if (!bgfx::isValid(cube)) return cube;
    const auto& key = kEngineUniforms.at("shSun");
    const auto& rim = kEngineUniforms.at("BacklightDirection");
    const auto& colour = kEngineUniforms.at("shSunColor");
    const float peak = std::max({colour.v[0], colour.v[1], colour.v[2]});
    for (uint8_t face = 0; face < 6; ++face) {
        uint8_t mip = 0;
        for (uint16_t n = size; n; n /= 2, ++mip) {
            const auto* data = bgfx::alloc(4 * n * n);
            auto* dst = data->data;
            const float sharpness = float(n) / size;
            for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
                const float u = (2*x + 1.0f) / n - 1, v = (2*y + 1.0f) / n - 1;
                const render::Vec3 faces[] = {{1,-v,-u}, {-1,-v,u}, {u,1,v},
                                              {u,-1,-v}, {u,-v,1}, {-u,-v,-1}};
                const auto dir = render::norm(faces[face]);
                auto reflection = [&](const Vec4& light) {
                    float d = render::dot(dir, {light.v[0], light.v[1], light.v[2]});
                    return sharpness * std::pow(std::max(0.0f, d), 48.0f * sharpness);
                };
                const float direct = reflection(key), back = reflection(rim);
                const float fill = 0.25f + sharpness * (0.15f + 0.25f * dir.y);
                const float scale = std::max(1.0f, fill + direct * peak + back);
                for (int c = 0; c < 3; ++c)
                    *dst++ = uint8_t(255 * (fill + direct * colour.v[c] + back) / scale);
                *dst++ = uint8_t(255 / scale);
            }
            bgfx::updateTextureCube(cube, 0, face, mip, 0, 0, n, n, data);
        }
    }
    return cube;
}

/// Model -> render space. GW2 authors Z-up; the view is Y-up. Doing the change
/// of basis once, in the world matrix, hands the shader geometry already in the
/// renderer's space.
void buildBase() {
    float axisFix[16];
    bx::mtxIdentity(axisFix);
    axisFix[0] = 1.0f; axisFix[1] = 0.0f; axisFix[2]  = 0.0f;  // e_x -> ( 1, 0, 0)
    axisFix[4] = 0.0f; axisFix[5] = 0.0f; axisFix[6]  = -1.0f; // e_y -> ( 0, 0,-1)
    axisFix[8] = 0.0f; axisFix[9] = 1.0f; axisFix[10] = 0.0f;  // e_z -> ( 0, 1, 0)

    float trim[16];
    bx::mtxRotateXYZ(trim, bx::toRad(g.rotTrim[0]), bx::toRad(g.rotTrim[1]), bx::toRad(g.rotTrim[2]));
    bx::mtxMul(g.base, trim, axisFix);

    // The pivot moves with the basis. Re-deriving it here rather than at load
    // time is the whole point: changing the trim (the right-click flip) rebuilds
    // `base`, and a centre still measured through the OLD base leaves the
    // trackball rotating about a point the model no longer occupies -- the model
    // then swings in a wide arc across the viewport instead of turning in place.
    const bx::Vec3 c =
        bx::mul(bx::Vec3(g.centreModel[0], g.centreModel[1], g.centreModel[2]), g.base);
    g.centre[0] = c.x;
    g.centre[1] = c.y;
    g.centre[2] = c.z;
}

/// Folds the trackball into the world matrix, rotating about the model's own
/// centre rather than the origin -- a model whose bounds sit far off origin
/// (GW2 armour sits ~38 units below it) would otherwise swing around the scene
/// instead of turning in place.
void buildWorld() {
    float toOrigin[16], back[16], tmp[16], spin[16];
    bx::mtxTranslate(toOrigin, -g.centre[0], -g.centre[1], -g.centre[2]);
    bx::mtxTranslate(back, g.centre[0], g.centre[1], g.centre[2]);
    bx::mtxMul(tmp, toOrigin, g.rot);
    bx::mtxMul(spin, tmp, back);
    bx::mtxMul(g.world, g.base, spin);
}

} // namespace

bool available() { return true; }

bool initialize(HWND target_window) {
    if (g.inited) return true;
    if (!target_window) { g.status = "no surface window"; return false; }

    RECT rc{};
    GetClientRect(target_window, &rc);
    g.hwnd = target_window;
    g.width = std::max<int>(16, rc.right - rc.left);
    g.height = std::max<int>(16, rc.bottom - rc.top);

    bgfx::Init init;
    // Direct3D 11 explicitly: the backend the client ships, so the one whose
    // state translation this is matching.
    init.type = bgfx::RendererType::Direct3D11;
    init.resolution.width = (uint32_t)g.width;
    init.resolution.height = (uint32_t)g.height;
    init.resolution.reset = kResetFlags;
    init.platformData.nwh = target_window;
    init.callback = &g_callback;
    if (!bgfx::init(init)) {
        g.status = "bgfx::init failed (see stderr)";
        return false;
    }
    for (auto view : {kOpaqueView, kPreviewView}) {
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242bff, 1.0f, 0);
    }

    // White at gSs15 means unshadowed.
    {
        const bgfx::Memory* mem = bgfx::alloc(4);
        mem->data[0] = mem->data[1] = mem->data[2] = 255; mem->data[3] = 255;
        g.texWhite = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0, mem);

        g.texCube = studioReflections();
    }

    bx::mtxIdentity(g.rot);
    buildBase();
    buildWorld();
    g.inited = true;
    g.status = "bgfx ready";
    return true;
}

void shutdown() {
    if (!g.inited) return;
    destroyDraws();
    g.preview.release();
    g.paperDollBackground.release();
    for (auto& kv : g.uniforms)
        if (bgfx::isValid(kv.second)) bgfx::destroy(kv.second);
    g.uniforms.clear();
    if (bgfx::isValid(g.texWhite)) bgfx::destroy(g.texWhite);
    if (bgfx::isValid(g.texCube)) bgfx::destroy(g.texCube);
    if (bgfx::isValid(g.texFarDepth)) bgfx::destroy(g.texFarDepth);
    if (bgfx::isValid(g.opaqueScene)) bgfx::destroy(g.opaqueScene);
    g.opaqueScene = BGFX_INVALID_HANDLE;
    g.texWhite = BGFX_INVALID_HANDLE;
    g.texCube = BGFX_INVALID_HANDLE;
    g.texFarDepth = BGFX_INVALID_HANDLE;
    g.encodedFarDepth = 0;
    bgfx::shutdown();
    g.inited = false;
    g.hwnd = nullptr;
    g.sizeDirty = false;
    g.paperDollRefresh = false;
}

void on_resize(int width, int height) {
    if (width <= 0 || height <= 0) return; // minimised: resetting to 0x0 kills the swap chain
    if (width == g.width && height == g.height) return;
    g.width = width;
    g.height = height;
    g.sizeDirty = true;
}

bool set_paper_doll_background(unsigned w, unsigned h, const std::vector<uint8_t>& rgba) {
    if (!g.inited) return false;
    const bool ok = g.paperDollBackground.set(w,h,rgba);
    g.paperDollRefresh = true;
    // If the new shader is unavailable, match the backdrop's centre color.
    if (!ok && w && h && w<=2048 && h<=2048 && rgba.size()==size_t(w)*h*4) {
        const auto* p=rgba.data()+4*(size_t(h/2)*w+w/2);
        uint32_t color=(uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|255u;
        bgfx::setViewClear(kPreviewView,BGFX_CLEAR_COLOR|BGFX_CLEAR_DEPTH,color,1.0f,0);
    } else bgfx::setViewClear(kPreviewView,BGFX_CLEAR_COLOR|BGFX_CLEAR_DEPTH,0x20242bff,1.0f,0);
    return ok;
}
void clear_paper_doll_background() {
    if (g.inited) {
        g.paperDollBackground.clear();
        g.paperDollRefresh = true;
        bgfx::setViewClear(kPreviewView,BGFX_CLEAR_COLOR|BGFX_CLEAR_DEPTH,0x20242bff,1.0f,0);
    }
}

void refresh_paper_doll_surface() {
    if (!g.inited || !g.hwnd) return;
    // A reparent can retain an old front buffer even if the new dimensions
    // happen to match. Request a reset and a follow-up frame after presentation.
    g.sizeDirty = true;
    g.paperDollRefresh = true;
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void clear_model() {
    if (!g.inited) return;
    destroyDraws();
    g.status = "no model";
}

bool has_model() { return g.body && (!g.body->draws.empty() || g.race >= 0); }
bool uses_shader_time() { return g.timeDependent || (g.hasParticles && render::show_effects()); }

void request_frame() {
    // The pinned build runs the renderer on the API thread.
    g_callback.pixels.clear();
    if (g.inited) bgfx::requestScreenShot(BGFX_INVALID_HANDLE, "castlemist");
}
const std::vector<uint32_t>& captured_frame() { return g_callback.pixels; }

void orbit(float d_yaw, float d_pitch) {
    // Compose the drag as a rotation applied AFTER the current orientation --
    // the same free trackball castlemist::render::orbit uses. No clamped axis
    // and no gimbal lock, so a drag means the same thing whichever way the
    // model is already facing.
    float ry[16], rx[16], inc[16], out[16];
    bx::mtxRotateY(ry, d_yaw);
    bx::mtxRotateX(rx, d_pitch);
    bx::mtxMul(inc, ry, rx);
    bx::mtxMul(out, g.rot, inc);
    std::memcpy(g.rot, out, sizeof(out));
    buildWorld();
}

void zoom(float factor) { g.distMul = std::clamp(g.distMul * factor, 0.2f, 20.0f); }

void reset_view() {
    bx::mtxIdentity(g.rot);
    g.distMul = 3.0f;
    buildWorld();
}

void reset_paper_doll_view() {
    if (!g.inited) return;
    reset_view();
    // Approximate Hero portrait framing, not a recovered native camera value.
    g.distMul = 2.15f;
}

void set_rotation_trim(float x_deg, float y_deg, float z_deg) {
    g.rotTrim[0] = x_deg;
    g.rotTrim[1] = y_deg;
    g.rotTrim[2] = z_deg;
    if (g.inited) { buildBase(); buildWorld(); }
}

void rotation_trim(float out_deg[3]) {
    out_deg[0] = g.rotTrim[0];
    out_deg[1] = g.rotTrim[1];
    out_deg[2] = g.rotTrim[2];
}

// Both states are composed at load, so this is just a pick at submit -- no
// reload, and it can be flipped between frames.
void set_force_two_sided(bool on) { g.forceTwoSided = on; }
bool force_two_sided() { return g.forceTwoSided; }

bool has_skeleton() { return !g.skel.bones.empty(); }
int skeleton_bone_count() { return (int)g.skel.bones.size(); }
int skinned_draw_count() { return g.skinnedDraws; }
int animation_count() { return (int)g.clips.size(); }

const char* animation_name(int i) {
    return (i >= 0 && i < (int)g.clips.size()) ? g.clips[i].name.c_str() : "";
}
float animation_duration(int i) {
    return (i >= 0 && i < (int)g.clips.size()) ? g.clips[i].duration : 0.0f;
}
uint32_t animation_bank_file(int i) {
    return (i >= 0 && i < (int)g.clipBank.size()) ? g.clipBank[i] : 0u;
}
int current_animation() { return g.clipIndex; }

void set_animation(int clip_index) {
    if (clip_index < -1 || clip_index >= (int)g.clips.size()) clip_index = -1;
    g.clipIndex = clip_index;
    g.animTime = 0.0f;
    g.lastTickMs = GetTickCount64();
    // Cache the clip's track lookup here rather than in render(): a 400-track rig
    // would otherwise rehash every track name on every frame.
    g.trackByName.clear();
    if (clip_index >= 0) g.trackByName = castlemist::granny::trackIndexByName(g.clips[clip_index]);
}

void set_anim_time(float seconds) { g.animTime = seconds; }
float anim_time() { return g.animTime; }

void set_playing(bool playing) {
    g.playing = playing;
    // Reset the clock on every transition, so a pause does not bank elapsed wall
    // time and jump the pose forward when playback resumes.
    g.lastTickMs = GetTickCount64();
}
bool is_playing() { return g.playing; }

bool is_animating() {
    return g.playing && g.clipIndex >= 0 && g.clipIndex < (int)g.clips.size() &&
           !g.poseBones.empty();
}

const std::string& last_status() { return g.status; }

namespace {

void resolveRig(Gw2Dat& dat, const nlohmann::json& tpl, mdl::Model& model,
                mdl::Skeleton& skel, std::vector<granny::PoseBone>& bones) {
    mdl::Model extRig;
    const mdl::Skeleton* srcSkel = &model.skeleton;
    if (model.skeleton.bones.empty() && model.skeleton.externalRef != 0) {
        try {
            uint32_t rigBase = get_by_base_id(dat, model.skeleton.externalRef);
            if (rigBase && rigBase - 1 < dat.mft_data_list.size()) {
                std::vector<uint8_t> rigBytes = decomp(dat, rigBase - 1);
                extRig = mdl::Extractor(rigBytes, tpl).extract();
                if (!extRig.skeleton.bones.empty()) {
                    srcSkel = &extRig.skeleton;
                    if (model.anim.imports.empty()) model.anim.imports = std::move(extRig.anim.imports);
                }
            }
        } catch (const std::exception&) { /* no rig: draw unskinned */ }
    }
    skel = *srcSkel;
    bones.resize(skel.bones.size());
    for (size_t i = 0; i < skel.bones.size(); ++i) {
        const mdl::Bone& b = skel.bones[i];
        bones[i] = {b.name.c_str(), b.parent, b.localPos, b.localQuat, b.scaleShear, b.invWorld};
    }
}

bool hasDetailedGeometry(const std::vector<mdl::GeosetRaw>& geosets) {
    return std::any_of(geosets.begin(), geosets.end(), [](const auto& gs) {
        return !gs.lodProxy && !gs.indices.empty() && !gs.vertexBytes.empty();
    });
}

bool buildDraws(Gw2Dat& dat, const nlohmann::json& tpl, const mdl::Model& model,
                const std::vector<mdl::GeosetRaw>& geosets, const mdl::Skeleton& rig,
                Part& part, std::string& error) {
    // boneBindings token64 -> skeleton index, via the engine's own bone-name
    // tokenizer. Built once for the model and shared by every geoset.
    std::unordered_map<uint64_t, int> tokMap;
    tokMap.reserve(rig.bones.size() * 2);
    for (size_t i = 0; i < rig.bones.size(); ++i)
        tokMap[mdl::tokenizeBoneName(rig.bones[i].name)] = (int)i;

    auto loadTexture = [&](uint32_t fileId, bool diffuse) -> bgfx::TextureHandle {
        // A file can also occur in a mask or normal slot of another draw.
        const bool tint = diffuse && part.item.color != CLR_INVALID;
        const auto key = std::make_pair(fileId, tint);
        auto it = part.texByFileId.find(key);
        if (it != part.texByFileId.end()) return it->second;
        bgfx::TextureHandle h = BGFX_INVALID_HANDLE;
        try {
            auto source = extract::load_texture_source(dat, fileId, texture_full_res());
            const size_t row = source.baseId - 1;
            if (!source.dds.empty()) {
                auto& bytes = source.dds;
                const auto texture = dds::parse_texture_2d(bytes);
                if (!texture) throw std::runtime_error("invalid or unsupported 2D DDS layout");
                const uint64_t flags = kAssetSamplerFlags | (texture->srgb ? BGFX_TEXTURE_SRGB : 0);
                if (texture->block_compressed) {
                    h = bgfx::createTexture(bgfx::copy(bytes.data(), (uint32_t)bytes.size()), flags);
                } else {
                    h = uploadRgba(texture->info.width, texture->info.height, texture->mips.size() > 1,
                                   flags, [&](size_t level, int, int) {
                        if (level >= texture->mips.size()) return std::vector<uint8_t>{};
                        auto pixels = dds::rgba8_mip(bytes, *texture, level);
                        if (tint) detail::recolor(pixels, part.item.color);
                        return pixels;
                    });
                    if (diffuse && bgfx::isValid(h)) part.colorable = true;
                }
                trace("  texture file %u row %zu DDS %ux%u stored mips %zu DXGI %u %s%s\n",
                      fileId, row, texture->info.width, texture->info.height, texture->mips.size(),
                      texture->info.dxgi_format, texture->srgb ? "sRGB" : "linear",
                      texture->force_opaque ? " opaque X" : "");
                if (!bgfx::isValid(h)) trace("  texture file %u DDS GPU upload failed\n", fileId);
            } else {
                const auto& t = source.texture;
                auto im = castlemist::atex::decode(t, 0);
                if (im.width > 0 && im.height > 0) {
                    const bool white = im.width <= 4 && im.height <= 4 && !tint &&
                        std::all_of(im.rgba.begin(), im.rgba.end(), [](uint8_t v) { return v == 255; });
                    h = uploadRgba(im.width, im.height, true, kAssetSamplerFlags,
                                   [&](size_t level, int width, int height) {
                        if (level == 0) {
                            if (tint) detail::recolor(im.rgba, part.item.color);
                            return std::move(im.rgba);
                        }
                        if (level >= t.mips.size()) return std::vector<uint8_t>{};
                        auto mip = castlemist::atex::decode(t, level);
                        if (tint) detail::recolor(mip.rgba, part.item.color);
                        return mip.width == width && mip.height == height
                                   ? std::move(mip.rgba) : std::vector<uint8_t>{};
                    });
                    if (white && bgfx::isValid(h)) part.whiteTextures.push_back(h.idx);
                    if (diffuse && bgfx::isValid(h)) part.colorable = true;
                }
                trace("  texture file %u row %zu ATEX %s %dx%d stored mips %zu linear RGBA8\n",
                      fileId, row, t.fmt_name.c_str(), im.width, im.height, t.mips.size());
            }
        } catch (const std::exception& ex) {
            trace("  texture file %u failed: %s\n", fileId, ex.what());
        }
        if (!bgfx::isValid(h)) {
            trace("  texture file %u uses white stand-in\n", fileId);
            h = g.texWhite;
            ++part.missingTextures;
        }
        part.texByFileId[key] = h;
        return h;
    };

    // Opaque render mode -- a render-mode token, not a material id, and the one
    // the paper-doll writes when not fading.
    const uint64_t effectToken = 0x914C6A8A883B1EEull;
    const int maxQuality = 4;

    std::map<uint32_t, AmatPackage> amatByMaterial;
    int& skipped = part.skipped;

    // Cloud materials have no static geoset. Reuse the original AMAT
    // selection and sampler bindings, then supply transient billboard vertices.
    std::vector<mdl::GeosetRaw> clouds;
    if (!model.effects.clouds.empty() && part.effects.clouds.empty()) {
        ModelPreview fx;
        fx.joints.resize(rig.bones.size());
        for (size_t i = 0; i < rig.bones.size(); ++i)
            std::copy_n(rig.bones[i].worldPos, 3, fx.joints[i].pos);
        extract::copy_effects(model.effects, rig, fx);
        part.effects.init(fx);
        part.effects.addSurface(model.meshes);
        for (const auto& c : fx.clouds) {
            if (std::any_of(clouds.begin(), clouds.end(),
                            [&](const auto& g) { return g.materialIndex == c.materialIndex; })) continue;
            if (std::none_of(c.emitterIndices.begin(), c.emitterIndices.end(), [&](uint32_t i) {
                return i < fx.emitters.size() && fx.emitters[i].hasPlane && fx.emitters[i].spawnPeriod > 0;
            })) continue;
            clouds.emplace_back().materialIndex = c.materialIndex;
        }
        if (g.trace) for (size_t i = 0; i < std::min<size_t>(fx.emitters.size(), 4); ++i) {
            auto& e = fx.emitters[i];
            const auto* o = part.effects.attachments[i].pos;
            trace(" emitter %zu joint %d at %g,%g,%g transform %g,%g,%g size %g,%g UV %g,%g,%g,%g\n",
                  i, e.boneJoint, o[0], o[1], o[2], e.transform[3], e.transform[7], e.transform[11],
                  e.scaleInitial[0][0], e.scaleInitial[1][0], e.texCoordRect[0], e.texCoordRect[1],
                  e.texCoordRect[2], e.texCoordRect[3]);
        }
    }
    const bool detailed = hasDetailedGeometry(geosets);
    for (size_t mesh = 0; mesh < geosets.size() + clouds.size(); ++mesh) {
        const bool particle = mesh >= geosets.size();
        const auto& gs = particle ? clouds[mesh - geosets.size()] : geosets[mesh];
        if (detailed && gs.lodProxy) {
            trace(" mesh %zu omitted distance proxy\n", mesh);
            continue;
        }
        auto skip = [&](const char* reason) {
            ++skipped;
            trace(" mesh %zu material %u skipped: %s\n", mesh, gs.materialIndex, reason);
        };
        if (!particle && (gs.vertexBytes.empty() || gs.indices.empty())) { skip("empty geometry"); continue; }

        bgfx::VertexLayout layout;
        if (!particle) {
            layout = grFvfBuildVertexLayout(gs.fvf);
            if (!grFvfStrideMatches(gs.fvf, layout) || gs.stride() != layout.getStride()) {
                skip("vertex stride mismatch");
                continue;
            }
        }

        const mdl::Material* mat = nullptr;
        for (const auto& m : model.materials)
            if (m.index == gs.materialIndex) { mat = &m; break; }
        if (!mat) { skip("material missing"); continue; }

        auto ai = amatByMaterial.find(gs.materialIndex);
        if (ai == amatByMaterial.end()) {
            AmatPackage pkg;
            uint32_t fnBase = mat->materialFile ? get_by_base_id(dat, mat->materialFile) : 0;
            if (fnBase && fnBase - 1 < dat.mft_data_list.size()) {
                try {
                    std::vector<uint8_t> amatBytes = decomp(dat, fnBase - 1);
                    pkg = convertAmat(mdl::Extractor(amatBytes, tpl).extractAmatTree());
                } catch (const std::exception& e) { pkg.error = e.what(); }
            } else {
                pkg.error = "material has no AMAT file";
            }
            ai = amatByMaterial.emplace(gs.materialIndex, std::move(pkg)).first;
        }
        const AmatPackage& pkg = ai->second;
        if (!pkg.ok()) { skip(pkg.error.c_str()); continue; }

        const int tech = amatSelectTechnique(pkg, maxQuality);

        // Skinning needs BOTH halves of the vertex feed: `GR_FVF_WEIGHTS` (4 x
        // uint8 normalized) and `GR_FVF_GROUP` (4 x uint8 RAW slot indices).
        // Testing `!= 0` on the pair treated a weights-only geoset as skinned
        // and bound the game's skinned vertex shader to a buffer with no bone
        // indices at all. That combination is not hypothetical: `GrFvf.cpp`
        // DROPS `GR_FVF_GROUP` when a geoset has more than 255 bone bindings,
        // leaving exactly weights-without-indices.
        const bool hasSkinFeed = (gs.fvf & GR_FVF_WEIGHTS) && (gs.fvf & GR_FVF_GROUP);

        // Resolve this geoset's binding slots to rig bones. Done for EVERY
        // geoset, not just the ones with a vertex skin feed: a geoset's bindings
        // are what attach it to the rig, and a geoset without weights still has
        // them (see Draw::rigidBone). Resolving only the skinned ones is what
        // left rigid pieces frozen at bind pose.
        //
        // A slot count past the palette's 255 entries cannot be addressed by a
        // uint8 index, which is the same limit the engine enforces by dropping
        // GROUP -- that cap belongs to the vertex-indexed path only, so it is
        // applied below rather than here.
        std::vector<int> boneSlots;
        if (!rig.bones.empty() && !gs.boneBindings.empty()) {
            boneSlots.assign(gs.boneBindings.size(), -1);
            for (size_t k = 0; k < gs.boneBindings.size(); ++k) {
                auto it = tokMap.find(mdl::bindingToken(gs, k, geosets));
                if (it != tokMap.end()) boneSlots[k] = it->second;
            }
        }
        // An unresolvable rig means the palette would be all identity, so ask
        // for a rigid variant instead and let the geometry draw in bind pose
        // rather than binding a skinned shader to a palette that says nothing.
        const auto missing = std::count(boneSlots.begin(), boneSlots.end(), -1);
        const bool resolved = size_t(missing) < boneSlots.size();
        const bool skinned = hasSkinFeed && resolved && boneSlots.size() <= 255;
        if (!particle && part.item.fileId && part.socket < 0 &&
            (!resolved || missing || (hasSkinFeed && !skinned))) {
            skip("skin bindings do not match the character rig");
            continue;
        }

        // Rigid attach: no per-vertex feed, so there is no palette to index --
        // the geoset hangs off ONE bone and the client hands it that bone's
        // matrix as the surface transform. Take the first binding that resolved,
        // which on real geosets is the only one (probe: `skin` column = rigid,
        // `binds` = 1). Same rule model_preview.cpp applies for the D3D view, so
        // both surfaces agree on which pieces follow the rig.
        int rigidBone = -1;
        if (!skinned)
            for (int bi : boneSlots)
                if (bi >= 0) { rigidBone = bi; break; }
        // Preserve the packed tangent-frame bit on rigid draws. Variant 2
        // unpacks normal/tangent/bitangent as 2 * input.zyx - 1. Variant 0
        // expects signed float vectors. A usable skin still takes precedence.
        const uint32_t variant = vsVariantFromMeshFlags(gs.fvf, skinned ? 0u : 2u, false);

        // Pass 0 is the one that paints; later passes need a depth prepass we
        // do not run.
        AmatSelection sel = amatSelectEffect(pkg, tech, 0, effectToken, variant);
        trace(" mesh %zu material %u technique %d requested token 0x%llX pass 0 variant %u\n",
              mesh, gs.materialIndex, tech, (unsigned long long)effectToken, variant);
        if (!sel.ok) { skip("no usable effect"); continue; }
        trace("  selected token 0x%llX VS %u PS %u pass flags 0x%X effect state 0x%016llX\n",
              (unsigned long long)sel.effect->token, sel.vertexShaderIndex, sel.pixelShaderIndex,
              sel.effect->shaderPassFlags, (unsigned long long)sel.effect->renderState);

        const AmatShaderBinary& vsBin = pkg.shaders[sel.vertexShaderIndex].dx11Shader;
        const AmatShaderBinary& psBin = pkg.shaders[sel.pixelShaderIndex].dx11Shader;

        const auto vsInfo = inspectBgfxBlob(vsBin.data);
        const auto psInfo = inspectBgfxBlob(psBin.data);
        if (!vsInfo.valid || vsInfo.kind != 'V' || vsInfo.version != 11 ||
            !psInfo.valid || psInfo.kind != 'F' || psInfo.version != 11) {
            skip("missing or incompatible DX11 shader pair");
            continue;
        }
        bgfx::ShaderHandle vsh = bgfx::createShader(bgfx::copy(vsBin.data.data(), (uint32_t)vsBin.data.size()));
        bgfx::ShaderHandle fsh = bgfx::createShader(bgfx::copy(psBin.data.data(), (uint32_t)psBin.data.size()));
        if (!bgfx::isValid(vsh) || !bgfx::isValid(fsh)) {
            if (bgfx::isValid(vsh)) bgfx::destroy(vsh);
            if (bgfx::isValid(fsh)) bgfx::destroy(fsh);
            skip("shader creation failed");
            continue;
        }

        Draw d;
        d.visBone = gs.visBone;
        d.packedNormal = (gs.fvf & (GR_FVF_TANGENT_FRAME | GR_FVF_NORMAL_COMPRESSED)) != 0;
        d.meshIndex = particle ? mesh : gs.sourceIndex;
        d.sortLayer = mat->sortLayer;
        d.sortOrder = mat->sortOrder;
        d.materialIndex = gs.materialIndex;
        d.program = bgfx::createProgram(vsh, fsh, true);
        if (!bgfx::isValid(d.program)) { skip("program creation failed"); continue; }

        d.vsU = parseBgfxBlobUniforms(vsBin.data);
        d.psU = parseBgfxBlobUniforms(psBin.data);
        pairConstantTokens(d.vsU, vsBin.constants);
        pairConstantTokens(d.psU, psBin.constants);
        for (const auto& u : d.vsU) uniformFor(u);
        for (const auto& u : d.psU) uniformFor(u);

        const auto hasUniform = [&](const char* name) {
            return std::any_of(d.psU.begin(), d.psU.end(),
                               [name](const auto& u) { return !u.isSampler() && u.name == name; });
        };
        const bool screenSpace = hasUniform("ScreenDims") && hasUniform("TexelOffset");
        // Bind the reflected register, including addressing/filter flags per
        // use. One cached texture can be clamped in one draw and tiled in another.
        auto bindStage = [&](const char* stage, const AmatShaderBinary& bin,
                             const std::vector<BgfxBlobUniform>& uniforms) {
            for (const auto& u : uniforms) {
                if (!u.isSampler() || u.regIndex >= bgfx::getCaps()->limits.maxTextureSamplers) continue;
                const auto it = std::find_if(bin.samplers.begin(), bin.samplers.end(), [&](const auto& s) {
                    return s.textureIndex != UINT32_MAX && s.textureSlot == u.regIndex;
                });
                const auto slot = uint8_t(u.regIndex);
                bgfx::TextureHandle h = g.texWhite;
                uint32_t flags = 0;
                if (it == bin.samplers.end()) {
                    ++part.missingTextures;
                    trace("  %s unresolved sampler %s slot %u (white)\n", stage, u.name.c_str(), slot);
                } else {
                    const auto& s = *it;
                    if (s.stateIndex < pkg.samplerStates.size()) flags = pkg.samplerStates[s.stateIndex];
                    if (s.textureIndex < mat->textures.size()) {
                        const auto& tex = mat->textures[s.textureIndex];
                        uint32_t fileId = tex.fileId;
                        // ModelTextureData with a null filename can request a
                        // character composite via the Token64 blitId instead.
                        const int channel = extract::composite::channel(tex.blitId);
                        if (!fileId && channel == 0) fileId = part.item.baseAtlas;
                        if (!fileId && channel == 1) fileId = part.item.normalAtlas;
                        if (fileId) {
                            h = loadTexture(fileId, channel == 0 ||
                                (channel < 0 && stage[0] == 'P' && slot == 0 && s.textureIndex == 0));
                        } else if (channel >= 0 && bgfx::isValid(part.atlas[channel])) {
                            h = part.atlas[channel];
                            trace("  %s slot %u composite channel %d\n", stage, slot, channel);
                        } else {
                            ++part.missingTextures;
                            trace("  missing atlas token 0x%llX\n", (unsigned long long)tex.blitId);
                        }
                        trace("  %s slot %u material index %u file %u%s sampler 0x%X\n", stage, slot,
                              s.textureIndex, fileId, h.idx == g.texWhite.idx ? " (white stand-in)" : "", flags);
                        if (stage[0] == 'P') {
                            if (channel == 0 || (channel < 0 && s.textureIndex == 0)) d.diffuse = h;
                            if (channel == 1) d.normal = h;
                        }
                        // Skin shaders multiply the backlight by the green
                        // channel of the last mask (after specular or glow).
                        if (stage[0] == 'P' && (slot == 3 || slot == 4) &&
                            s.textureIndex + 1 == mat->textures.size() && hasUniform("BacklightColor"))
                            d.unmaskedBacklight = h.idx == g.texWhite.idx ||
                                std::find(part.whiteTextures.begin(), part.whiteTextures.end(), h.idx) != part.whiteTextures.end();
                    } else {
                        if (screenSpace && s.textureIndex == 35 && slot == 12) {
                            if (!bgfx::isValid(g.texFarDepth))
                                g.texFarDepth = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::R32F,
                                                                     BGFX_SAMPLER_POINT);
                            if (bgfx::isValid(g.texFarDepth)) {
                                h = g.texFarDepth;
                                g.usesFarDepth = true;
                                flags = BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
                            }
                        } else if (screenSpace && s.textureIndex == 36 && slot == 14) {
                            // Resolved at submit time, after the opaque view is set up.
                            d.samplesScene = true;
                        } else if (s.textureIndex == 33 || slot == 13) {
                            h = g.texCube;
                        }
                        trace("  %s slot %u global %u %s sampler 0x%X\n", stage, slot, s.textureIndex,
                              d.samplesScene && slot == 14 ? "opaque scene" :
                              h.idx == g.texCube.idx ? "studio cube" :
                              h.idx == g.texFarDepth.idx ? "far depth" : "white 2D", flags);
                    }
                }
                d.textures.push_back({slot, uniformFor(u), h, flags});
            }
        };
        bindStage("VS", vsBin, d.vsU);
        bindStage("PS", psBin, d.psU);

        for (const auto& cst : mat->constants) {
            if (!cst.name) continue;
            const Vec4 value{{cst.value[0], cst.value[1], cst.value[2], cst.value[3]}};
            auto [it, unique] = d.matConsts.try_emplace(cst.name, value);
            if (!unique) {
                it->second.reset();
                trace("  duplicate material constant token 0x%08X\n", cst.name);
            }
        }

        GrSurfaceState surf;
        surf.materialToken = effectToken;
        // NOT mat->materialFlags. That is ModelMaterialDataV*::materialFlags, a
        // file-format field; GrSurfaceState::materialFlags is the runtime word
        // *(surface->material + 28), which BgfxDraw_ComputeDepthState reads as a
        // state override mask (0x200 = force DEPTH_TEST_GREATER, 0x800 = kill
        // the RGB write mask). Feeding the file field in reads 0xA08 on every
        // material of some models: nothing is drawn at all. Zero means "no
        // overrides", which for pass 0 is LEQUAL + depth write + RGB|A.
        surf.materialFlags = 0;
        d.state = grComposeDrawState(*sel.effect, 0, surf).state;

        // The same composition with the engine's two-sided bit, for
        // State::forceTwoSided. Composing it rather than masking the cull field
        // out of `d.state` afterwards keeps this on the client's own path:
        // BgfxShader_SelectEffect (0x140BFDC40) guards the cull OR with
        // `(materialFlags & 0x4000) == 0` and ORs `effect.renderState` in
        // unconditionally afterwards, so masking would also strip any cull bits
        // that came from renderState -- which the client would have kept.
        // 0x4000 touches nothing else: neither grWriteMask (0x800 / 0x400) nor
        // grComputeDepthState (0x80 / 0x100 / 0x200 / 0x1000 / 0x2000) reads it.
        GrSurfaceState surfTwoSided = surf;
        surfTwoSided.materialFlags = 0x4000u;
        d.stateTwoSided = grComposeDrawState(*sel.effect, 0, surfTwoSided).state;

        d.skinned = skinned && sel.variant == kVsSkinned &&
            std::any_of(d.vsU.begin(), d.vsU.end(), [](const auto& u) { return u.name == "grbones"; });
        if (skinned && !d.skinned) {
            trace("  no skinned variant for mesh %zu, selected variant %u\n", mesh, sel.variant);
            if (part.item.fileId && part.socket < 0) {
                bgfx::destroy(d.program);
                skip("skin requires grbones");
                continue;
            }
        }
        d.rigidBone = rigidBone;
        if (skinned) d.boneSlots = std::move(boneSlots);

        if (particle) {
            // Only draw textured, blended plane effects. A missing sprite
            // would otherwise cover the model with solid white squares.
            const bool sprite = std::any_of(d.textures.begin(), d.textures.end(), [](const auto& b) {
                return b.slot == 0 && b.texture.idx != g.texWhite.idx;
            });
            if (!sprite || !(d.state & BGFX_STATE_BLEND_MASK)) {
                bgfx::destroy(d.program);
                continue;
            }
            d.particles = true;
            d.particleNoise = hasUniform("scalep") && hasUniform("scaleb") &&
                              std::any_of(d.vsU.begin(), d.vsU.end(),
                                         [](const auto& u) { return u.name == "TexTransform3A"; });
            part.draws.push_back(std::move(d));
            continue;
        }

        const bgfx::Memory* vmem = bgfx::copy(gs.vertexBytes.data(), (uint32_t)gs.vertexBytes.size());
        d.vb = bgfx::createVertexBuffer(vmem, layout);
        const bgfx::Memory* imem = bgfx::copy(gs.indices.data(), (uint32_t)(gs.indices.size() * 2));
        d.ib = bgfx::createIndexBuffer(imem);
        if (!bgfx::isValid(d.vb) || !bgfx::isValid(d.ib)) {
            if (bgfx::isValid(d.vb)) bgfx::destroy(d.vb);
            if (bgfx::isValid(d.ib)) bgfx::destroy(d.ib);
            bgfx::destroy(d.program);
            skip("geometry buffer creation failed");
            continue;
        }
        if (d.skinned) ++part.skinned;
        else if (rigidBone >= 0) ++part.rigid;
        d.indexCount = (uint32_t)gs.indices.size();
        part.draws.push_back(std::move(d));
    }

    if (part.draws.empty()) {
        error = "No drawable geosets (" + std::to_string(part.skipped) + " skipped)";
        if (part.item.fileId && part.socket < 0) error += ". Check the skin rig or choose a socket.";
        return false;
    }
    return true;
}

// Refractive shaders composite the opaque scene themselves and can have
// blending disabled. Draw them after solids and before blended overlays.
void orderDraws() {
    g.ordered.clear();
    g.timeDependent = false;
    g.hasParticles = false;
    g.skinnedDraws = g.rigidDraws = 0;
    auto append = [](Part& part) {
        g.timeDependent |= part.clip.valid && part.clip.duration > 0;
        auto time = [](const auto& u) { return u.name == "Time"; };
        for (auto& d : part.draws) {
            g.ordered.emplace_back(&part, &d);
            g.hasParticles |= d.particles;
            g.timeDependent |= std::any_of(d.vsU.begin(), d.vsU.end(), time) ||
                               std::any_of(d.psU.begin(), d.psU.end(), time);
        }
        g.skinnedDraws += part.skinned;
        g.rigidDraws += part.rigid;
    };
    if (g.body) append(*g.body);
    for (auto& [slot, part] : g.parts) {
        // Retain the underlying armor and its dyes while previewing a full outfit.
        if (g.parts.contains(Slot::Outfit) && slot >= Slot::Shoulders && slot <= Slot::Boots) continue;
        append(*part);
    }
    auto key = [](const Draw& d) {
        const int pass = (d.state & BGFX_STATE_BLEND_MASK) ? 2 : d.samplesScene ? 1 : 0;
        return std::tuple{pass, d.sortLayer, d.sortOrder};
    };
    std::stable_sort(g.ordered.begin(), g.ordered.end(), [&](auto a, auto b) {
        return key(*a.second) < key(*b.second);
    });
}
} // namespace

std::vector<std::wstring> character_races(Gw2Dat& dat) {
    g.catalog = extract::composite::catalog(dat);
    std::vector<std::wstring> names;
    for (auto& race : g.catalog->races) names.push_back(race.name);
    return names;
}

int character_race() { return g.race; }

CharacterMode character_mode() { return g.mode; }

bool set_character_mode(CharacterMode mode) {
    if (!g.inited || g.race < 0 || mode < CharacterMode::Full || mode > CharacterMode::Game) return false;
    if (mode <= CharacterMode::Wireframe && !g.preview.prepare(g.status)) return false;
    bgfx::setDebug(mode == CharacterMode::Wireframe ? BGFX_DEBUG_WIREFRAME : BGFX_DEBUG_NONE);
    g.mode = mode;
    return true;
}

uint32_t wardrobe_variant(uint32_t file) {
    if (g.race < 0 || g.race >= int(g.catalog->races.size()) || !file) return file;
    int race = g.race;
    const auto* src = g.catalog->find(file, race);
    if (src && race != g.race)
        for (const auto& dst : g.catalog->races[g.race].files)
            if (dst.model && dst.type == src->type && dst.token == src->token) return dst.model;
    return file;
}

std::vector<WardrobeEntry> wardrobe(int race, Slot slot) {
    std::vector<WardrobeEntry> entries;
    if (race < 0 || race >= int(g.catalog->races.size())) return entries;
    for (const auto& c : g.catalog->races[race].files)
        if (c.model && detail::componentSlot(c.type) == slot)
            entries.push_back({c.model, detail::componentName(c.token)});
    return entries;
}

namespace {

void tintRegions(std::vector<uint8_t>& atlas, const std::vector<detail::Region>& regions,
                 COLORREF color, bool skin) {
    if (color == CLR_INVALID) return;
    for (auto r : regions) {
        for (uint32_t y = r.y; y < r.y + r.height; ++y) {
            auto row = std::span(atlas).subspan((y * 1024 + r.x) * 4, r.width * 4);
            detail::recolor(row, color, skin);
        }
    }
}

void uploadSkin(Part& part) {
    if (part.diffuse.empty()) return;
    auto atlas = part.diffuse;
    tintRegions(atlas, part.skinRegions, g.skinColor, true);
    part.atlas[0] = uploadRgba(1024, 1024, true, kAssetSamplerFlags,
        [&](size_t level, int, int) { return level ? std::vector<uint8_t>{} : std::move(atlas); },
        part.atlas[0]);
}

// Component textures are padded sheets. Mesh UVs address a 1024-square
// composite. Copy the occupied rectangles without stretching the padding.
void buildAtlas(Gw2Dat& dat, Part& part, const detail::Component& piece, int race, bool glow) {
    for (int channel = 0; channel < (glow ? 3 : 2); ++channel) {
        if ((channel == 0 && part.item.baseAtlas) || (channel == 1 && part.item.normalAtlas)) continue;
        auto layer = extract::composite::assemble(dat, *g.catalog, piece, race, channel,
                                                  equipped(Slot::Face).fileId, part.item.color == CLR_INVALID,
                                                  part.item.skinId, part.item.dyes, part.item.apiDyes);
        auto& atlas = layer.texture.rgba;
        if (atlas.empty()) continue;
        trace(" composite %s file %u channel %d base %u\n", detail::componentName(piece.token).c_str(),
              layer.texture.fileId, channel, layer.texture.baseId);
        if (channel == 0) {
            part.skinRegions = std::move(layer.skin);
            part.colorable = !layer.equipment.empty();
            if (part.colorable && piece.type >= 8)
                for (size_t i = 0; i < piece.dye_masks.size(); ++i)
                    if (piece.dye_masks[i]) part.dyeMask |= 1u << i;
            tintRegions(atlas, layer.equipment, part.item.color, false);
        }
        if (channel == 0 && !part.skinRegions.empty()) {
            part.diffuse = std::move(atlas);
            uploadSkin(part);
        } else {
            part.atlas[channel] = uploadRgba(1024, 1024, true, kAssetSamplerFlags,
                [&](size_t level, int, int) { return level ? std::vector<uint8_t>{} : std::move(atlas); });
        }
    }
}

} // namespace

COLORREF skin_color() { return g.skinColor; }

void set_skin_color(COLORREF color) {
    if (g.skinColor == color) return;
    g.skinColor = color;
    for (auto& [slot, part] : g.parts) uploadSkin(*part);
}

bool can_color(Slot slot) {
    auto it = g.parts.find(slot);
    return it != g.parts.end() && it->second->colorable;
}

unsigned dye_mask(Slot slot) {
    auto it = g.parts.find(slot);
    return it == g.parts.end() ? 0 : it->second->dyeMask;
}

bool has_mount_dyes() { return g.body && g.body->mount.has_value(); }
extract::DyeColors mount_colors() {
    return has_mount_dyes() ? g.body->mount->colors : extract::original_colors;
}
void set_mount_colors(const extract::DyeColors& colors) {
    if (has_mount_dyes()) g.body->mount->colors = colors;
}

static bool loadBase(Gw2Dat& dat, uint32_t mft_index, int race, std::string& error) {
    if (!g.inited) { error = "bgfx surface not initialised"; return false; }
    destroyDraws();
    openTrace();
    trace("model MFT row %u\n", mft_index);

    auto tplPtr = castlemist::tpl::get_or_auto_load();
    if (!tplPtr) {
        error = "no struct template loaded (File -> Load Struct JSON...)";
        g.status = error;
        return false;
    }
    const nlohmann::json& tpl = *tplPtr;

    if (mft_index >= dat.mft_data_list.size()) { error = "MFT index out of range"; g.status = error; return false; }

    std::vector<mdl::GeosetRaw> geosets;
    mdl::Model model;
    try {
        std::vector<uint8_t> modlBytes = decomp(dat, mft_index);
        mdl::Extractor ex(modlBytes, tpl);
        model = ex.extract();
        geosets = ex.extractGeosetsRaw();
    } catch (const std::exception& e) {
        error = std::string("model load failed: ") + e.what();
        g.status = error;
        return false;
    }
    if (geosets.empty() && race < 0) { error = "model has no geosets"; g.status = error; return false; }

    resolveRig(dat, tpl, model, g.skel, g.poseBones);
    if (race >= 0 && g.poseBones.empty()) { error = "The character skeleton is unavailable."; return false; }
    granny::composePose(g.poseBones, nullptr, 0, g.pose);
    // Character rigs often have their head on the negative Z side of the
    // root. Derive the default from the resolved rig, including external SKEL.
    int head = detail::find_bone(g.poseBones, "bone:Head");
    int root = detail::find_bone(g.poseBones, "bone:root");
    g.rotTrim[0] = head >= 0 && root >= 0 && g.pose[head].pos[2] < g.pose[root].pos[2]
                       ? 180.0f : 0.0f;
    g.rotTrim[1] = g.rotTrim[2] = 0;

    // Decode the embedded clips. `ptrSize` is per clip and must be passed
    // through: a 64-bit packfile's blob reads Duration out of the Name
    // pointer's high dword otherwise (see granny_anim.hpp). Keeping only the
    // valid ones matches ModelPreview's filter, which is what keeps clip
    // indices identical between this view and castlemist::render.
    //
    // Skipped entirely without a rig. Decoding is not cheap -- a boss's ANIM
    // chunk is 1.78 MB over 10 clips, and set_model runs on the UI thread inside
    // WM_PAINT -- and with no bones there is nothing any of it could pose.
    // Plenty of rigged-looking assets land here: an armour piece keeps its bone
    // bindings but references no skeleton, because the character assembly
    // supplies one at runtime.
    //
    // Before decoding, follow the model's external animation banks. A rigged
    // MODL typically carries one static zeropose and names the files holding
    // its actual locomotion in ModelFileAnimationBank.imports; skipping them is
    // why a character used to load with a rig and nothing to play.
    auto body = std::make_unique<Part>();
    body->visibility.rest = model.restVisibility();
    if (!g.skel.bones.empty()) {
        mdl::resolveAnimImports(model, tpl, [&](uint32_t fileId) {
            std::vector<uint8_t> bytes;
            uint32_t base = get_by_base_id(dat, fileId);
            if (base && base - 1 < dat.mft_data_list.size()) bytes = decomp(dat, base - 1);
            return bytes;
        });
        for (const mdl::AnimClip& c : model.anim.clips) {
            if (c.rawGranny.empty()) continue;
            castlemist::granny::Anim a =
                castlemist::granny::parse(c.rawGranny.data(), c.rawGranny.size(), c.ptrSize);
            if (a.valid) {
                g.clips.push_back(std::move(a));
                body->visibility.clips.push_back(c.visibility);
                g.clipBank.push_back(c.bankFileId);
            }
        }
    }

    // Bounding sphere, for framing.
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    if (race >= 0) {
        for (size_t j = 0; j < g.pose.size(); ++j) {
            if (!g.skel.bones[j].name.starts_with("bone:")) continue;
            for (int axis = 0; axis < 3; ++axis) {
                lo[axis] = std::min(lo[axis], g.pose[j].pos[axis]);
                hi[axis] = std::max(hi[axis], g.pose[j].pos[axis]);
            }
        }
    }
    const bool detailed = hasDetailedGeometry(geosets);
    for (const auto& gs : geosets) {
        if (detailed && gs.lodProxy) continue;
        for (int i = 0; i < 3; ++i) {
            lo[i] = std::min(lo[i], gs.minB[i]);
            hi[i] = std::max(hi[i], gs.maxB[i]);
        }
    }
    g.centreModel[0] = (lo[0] + hi[0]) * 0.5f;
    g.centreModel[1] = (lo[1] + hi[1]) * 0.5f;
    g.centreModel[2] = (lo[2] + hi[2]) * 0.5f;
    // Standalone shields and thin blades authored along -Y otherwise
    // open edge-on. Face their +X side toward the camera, tip at the top.
    const int tip = detail::find_bone(g.poseBones, "actionpoint:FXTip");
    const int grip = detail::find_bone(g.poseBones, "actionpoint:RGripHand");
    const bool blade = tip >= 0 && grip >= 0 && g.pose[tip].pos[1] < lo[1] + (hi[1]-lo[1])*0.1f &&
                       hi[0]-lo[0] < hi[2]-lo[2] && hi[2]-lo[2] < hi[1]-lo[1];
    const bool shield = detail::find_bone(g.poseBones, "actionpoint:ShieldGrip") >= 0 &&
                        detail::find_bone(g.poseBones, "actionpoint:CStowBack") >= 0;
    if (race < 0 && root < 0 && (blade || shield)) {
        g.rotTrim[0] = 90;
        g.rotTrim[2] = -90;
    }
    g.radius = 0.0f;
    for (int i = 0; i < 3; ++i) g.radius = std::max(g.radius, (hi[i] - lo[i]) * 0.5f);
    if (!(g.radius > 0.0f)) g.radius = 1.0f;

    // buildBase maps centreModel through the new basis. The pivot is measured
    // through `base` only -- never through the trackball -- or it would chase
    // its own result.
    buildBase();
    // A new model gets a fresh orientation; leaving the old trackball on would
    // show the next model at whatever angle the last one was left at.
    bx::mtxIdentity(g.rot);
    g.distMul = 3.0f;
    buildWorld();

    if (race < 0) {
        bool composite = false, glow = false;
        for (const auto& mat : model.materials)
            for (const auto& tex : mat.textures) {
                int channel = extract::composite::channel(tex.blitId);
                composite |= !tex.fileId && channel >= 0;
                glow |= !tex.fileId && channel == 2;
            }
        if (composite) {
            g.catalog = extract::composite::catalog(dat);
            int owner = -1;
            if (auto piece = extract::composite::findModel(dat, *g.catalog, mft_index + 1, owner))
                buildAtlas(dat, *body, *piece, owner, glow);
        }
    }
    if (race < 0 && !buildDraws(dat, tpl, model, geosets, g.skel, *body, error)) {
        g.status = error;
        return false;
    }
    for (const auto& draw : body->draws) {
        if (std::any_of(draw.psU.begin(), draw.psU.end(), [](const auto& u) {
                return extract::mount_dye_row(u.name) >= 0;
            })) {
            body->mount = extract::MountDyes{db::default_dyes(mft_index + 1, L"")};
            break;
        }
    }
    g.body = std::move(body);
    g.race = race;
    orderDraws();
    int skipped = g.body->skipped;
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%zu draws from %zu geosets%s%s", g.body->draws.size(), geosets.size(),
                  skipped ? (" (" + std::to_string(skipped) + " skipped)").c_str() : "",
                  g.skel.bones.empty()
                      ? (g.clips.empty() ? "" : " -- clips present but no rig in this file")
                      : (" -- rig " + std::to_string(g.skel.bones.size()) + " bones, " +
                         std::to_string(g.skinnedDraws) + " skinned, " +
                         std::to_string(g.rigidDraws) + " rigid, " +
                         std::to_string(g.clips.size()) + " clips").c_str());
    g.status = buf;
    return true;
}

bool set_model(Gw2Dat& dat, uint32_t mft_index, std::string& error) {
    return loadBase(dat, mft_index, -1, error);
}

bool create_character(Gw2Dat& dat, int race, std::string& error) {
    character_races(dat);
    if (race < 0 || race >= int(g.catalog->races.size())) { error = "Unknown character rig."; return false; }
    const auto& config = g.catalog->races[race];
    const uint32_t base = get_by_base_id(dat, config.skeleton);
    const auto previous = g.mode;
    if (!base || !loadBase(dat, base - 1, race, error)) return false;
    if (previous != CharacterMode::Game) set_character_mode(previous);
    // A matching set is available on each of the playable rigs. Keep the
    // face separate so it can be replaced without replacing the helmet.
    std::string warnings;
    for (Slot slot : {Slot::Face, Slot::Ears, Slot::Chest, Slot::Legs, Slot::Boots, Slot::Gloves,
                      Slot::Shoulders, Slot::Head}) {
        auto options = wardrobe(race, slot);
        if (slot == Slot::Ears) {
            // Charr store the horns and both pairs of ears in a single component.
            const auto preferred = config.name.starts_with(L"Charr") ? "cappedhornea" : "defaultea";
            auto first = std::find_if(options.begin(), options.end(),
                                      [&](const auto& o) { return o.name == preferred; });
            if (first != options.end()) std::iter_swap(first, options.begin());
        }
        bool loaded = false;
        for (auto& choice : options) {
            if (slot != Slot::Face && slot != Slot::Ears && !choice.name.starts_with("chaintvabi")) continue;
            Equipment item;
            item.fileId = choice.fileId;
            std::string reason;
            if (equip(dat, slot, item, reason)) { loaded = true; break; }
            if (slot == Slot::Face) break;
        }
        if (!loaded) warnings += " " + std::to_string(int(slot));
    }
    g.status = std::to_string(g.parts.size()) + " pieces, " + std::to_string(g.ordered.size()) +
               " draws, " + std::to_string(g.clips.size()) + " clips";
    if (!warnings.empty()) g.status += ". Missing slots" + warnings;
    if (g.parts.empty()) { error = "Could not load any wardrobe parts."; return false; }
    return true;
}

bool equip(Gw2Dat& dat, Slot slot, const Equipment& item, std::string& error) {
    error.clear();
    if (!has_model() || !has_skeleton()) { error = "Choose a base model with a skeleton."; return false; }
    if (slot < Slot::MainHand || slot >= Slot::Count || !item.fileId) {
        error = "Invalid slot or model file ID.";
        return false;
    }
    const auto base = get_by_base_id(dat, item.fileId);
    auto tpl = castlemist::tpl::get_or_auto_load();
    if (!tpl || !base || base > dat.mft_data_list.size()) {
        error = "Model file ID or packfile template unavailable.";
        return false;
    }
    openTrace();
    trace("equip slot %d file %u base %u\n", int(slot), item.fileId, base);
    auto part = std::make_unique<Part>();
    part->item = item;
    try {
        auto header = decomp(dat, base - 1, 12);
        if (header.size() < 12 || std::memcmp(header.data() + 8, "MODL", 4) != 0) {
            error = "The selected file is not a MODL. Check the ID type.";
            return false;
        }
        auto bytes = decomp(dat, base - 1);
        mdl::Extractor ex(bytes, *tpl);
        auto model = ex.extract();
        auto geosets = ex.extractGeosetsRaw();
        resolveRig(dat, *tpl, model, part->rig, part->bones);
        if (slot == Slot::Hair) detail::appendCloth(model, geosets, "Head");
        if (slot == Slot::Back && detail::find_bone(part->bones, "bone:COGCape") >= 0)
            detail::appendCloth(model, geosets, "COGCape");
        if (geosets.empty()) { error = "This file has no model geometry."; return false; }
        part->visibility.rest = model.restVisibility();
        if (detail::socket_slot(slot) || !item.socket.empty()) {
            part->socket = item.socket.empty() ? detail::socket_bone(g.poseBones, slot, false)
                                               : detail::find_bone(g.poseBones, item.socket);
            if (part->socket < 0) {
                error = "Character socket missing. Choose a bone from the list.";
                return false;
            }
            part->grip = item.grip.empty() ? detail::socket_bone(part->bones, slot, true)
                                           : detail::find_bone(part->bones, item.grip);
            if (!item.grip.empty() && part->grip < 0) {
                error = "The selected grip is missing from this item.";
                return false;
            }
            // A weapon may have its own articulated rig and a looping held pose.
            for (const auto& c : model.anim.clips) {
                if (c.rawGranny.empty()) continue;
                auto clip = granny::parse(c.rawGranny.data(), c.rawGranny.size(), c.ptrSize);
                if (!clip.valid || !clip.name.starts_with(slot == Slot::Back ? "Stowed" : "Drawn")) continue;
                part->clip = std::move(clip);
                part->visibility.rest = c.visibility;
                part->tracks = granny::trackIndexByName(part->clip);
                break;
            }
        } else if (!part->bones.empty()) {
            // A fitted skin can supply its own bind matrices. Keep the
            // character's slot indices and animated transforms, but start
            // from the mesh's bind space even on the first frame.
            part->skinBinds = g.poseBones;
            for (auto& bind : part->skinBinds) {
                int source = detail::find_bone(part->bones, bind.name);
                if (source >= 0) bind.invWorld = part->bones[source].invWorld;
            }
        }
        const detail::Component* piece = nullptr;
        if (part->socket < 0) {
            character_races(dat);
            int race = g.race;
            piece = g.catalog->find(item.fileId, race);
            bool glow = false;
            for (const auto& m : model.materials)
                for (const auto& tex : m.textures) glow |= tex.blitId == 0x5cc2dbbd87;
            if (piece) buildAtlas(dat, *part, *piece, race, glow);
        }
        const auto& rig = part->socket >= 0 ? part->rig : g.skel;
        if (!buildDraws(dat, *tpl, model, geosets, rig, *part, error)) return false;
        if (piece && piece->model == item.fileId && piece->overlap && piece->overlap != item.fileId) {
            auto extra = get_by_base_id(dat, piece->overlap);
            if (extra && extra <= dat.mft_data_list.size()) {
                auto overlap = decomp(dat, extra - 1);
                mdl::Extractor mesh(overlap, *tpl);
                buildDraws(dat, *tpl, mesh.extract(), mesh.extractGeosetsRaw(), rig, *part, error);
            }
        }
    } catch (const std::exception& e) {
        error = std::string("Cannot equip model: ") + e.what();
        return false;
    }
    g.status = std::to_string(part->draws.size()) + " draws, " + std::to_string(part->skipped) +
               " skipped, " + std::to_string(part->missingTextures) + " missing textures. ";
    if (part->socket >= 0) {
        g.status += part->grip >= 0 ? part->bones[part->grip].name : "Model origin";
        g.status += std::string(" -> ") + g.poseBones[part->socket].name;
        if (part->clip.valid) g.status += " (" + part->clip.name + ")";
    } else {
        g.status += "Bound to character skeleton";
    }
    trace(" %s\n", g.status.c_str());
    const bool newFace = slot == Slot::Face && equipped(slot).fileId != item.fileId;
    g.parts[slot] = std::move(part);
    orderDraws();
    if (newFace) {
        // Scalp, ears and helmets can sample the face region of their own atlas.
        const auto faceStatus = g.status;
        for (auto dependent : {Slot::Hair, Slot::Ears, Slot::Head}) {
            const auto worn = equipped(dependent);
            std::string reason;
            if (worn.fileId) equip(dat, dependent, worn, reason);
        }
        g.status = faceStatus;
    }
    return true;
}

void unequip(Slot slot) {
    if (g.parts.erase(slot)) {
        orderDraws();
        g.status = "Removed equipment";
    }
}
Equipment equipped(Slot slot) {
    auto it = g.parts.find(slot);
    return it == g.parts.end() ? Equipment{} : it->second->item;
}
std::vector<std::string> bone_names() {
    std::vector<std::string> names;
    for (const auto& bone : g.skel.bones) names.push_back(bone.name);
    return names;
}
std::vector<std::string> equipment_bone_names(Slot slot) {
    std::vector<std::string> names;
    if (auto it = g.parts.find(slot); it != g.parts.end() && it->second->socket >= 0)
        for (const auto& bone : it->second->rig.bones) names.push_back(bone.name);
    return names;
}
int base_draw_count() { return g.body ? int(g.body->draws.size()) : 0; }
bool base_draw_visible(int draw) {
    return draw >= 0 && draw < base_draw_count() && g.body->draws[draw].visible;
}
void set_base_draw_visible(int draw, bool visible) {
    if (draw >= 0 && draw < base_draw_count()) g.body->draws[draw].visible = visible;
}
void set_mesh_overrides(const mdl::MeshOverrides& overrides) {
    if (g.body && g.race < 0) g.body->overrides = overrides;
}

namespace {
const mdl::Visibility& activeVisibility(const Part& part) {
    return part.visibility.select(&part == g.body.get() ? g.clipIndex : -1);
}

void advanceParticles(Part& part, float dt, float phase) {
    if (part.effects.clouds.empty()) return;
    if (!render::show_effects()) {
        part.effects.particles.clear();
        part.effectsStarted = false;
        return;
    }
    part.effects.setPose(part.socket >= 0 ? part.pose : g.pose);
    // Pre-roll in bounded steps so slower emitters appear on first paint.
    if (!part.effectsStarted)
        for (int i = 0; i < 3; ++i) part.effects.advance(0.4f, g.radius, activeVisibility(part), phase);
    else
        part.effects.advance(dt, g.radius, activeVisibility(part), phase);
    part.effectsStarted = true;
}

bool bindParticles(const render::ParticleSystem& fx, const Draw& draw, const float* world) {
    // Some AMAT planes light a facing normal. Others interpolate two
    // atlas frames or use the extra UV channels for scrolling noise.
    struct Vertex { float x, y, z, nx, ny, nz, r, g, b, a, u, v, u1, v1, u2, v2, u3, v3; };
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord3, 2, bgfx::AttribType::Float)
        .end();
    auto matches = [&](const auto& p) {
        return p.material == int(draw.materialIndex) && fx.emitters[p.emitter].hasPlane;
    };
    auto count = uint32_t(std::count_if(fx.particles.begin(), fx.particles.end(), matches));
    if (!count) return false;
    count = bgfx::getAvailTransientVertexBuffer(count * 6, layout) / 6;
    if (!count) return false;
    bgfx::TransientVertexBuffer buffer;
    bgfx::allocTransientVertexBuffer(&buffer, count * 6, layout);
    auto* dst = reinterpret_cast<Vertex*>(buffer.data);
    for (const auto& p : fx.particles) {
        if (!matches(p)) continue;
        auto q = fx.sprite(p);
        // The scrolling noise plane uses the scale as a radius. UV0 still
        // covers just one cell of its flame mask.
        if (draw.particleNoise) { q.sx *= 2; q.sy *= 2; }
        auto center = bx::mul(bx::Vec3(q.center.x, q.center.y, q.center.z), world);
        float c = std::cos(q.rotation), s = std::sin(q.rotation);
        auto corner = [&](float x, float y, float u, float v) {
            Vertex vertex{center.x + c*x - s*y, center.y + s*x + c*y, center.z, 0, 0, -1,
                          q.rgba[0], q.rgba[1], q.rgba[2], q.rgba[3], u, v,
                          u + (q.nextU - q.u0), v + (q.nextV - q.v0), q.blend, 0, 0, 0};
            if (draw.particleNoise) {
                vertex.u1 = p.frameSeed;
                vertex.v1 = 1 - p.frameSeed;
                vertex.u2 = p.frameSeed;
                vertex.u3 = p.frameSeed;
                vertex.v3 = p.age;
            }
            return vertex;
        };
        auto a = corner(-q.sx, -q.sy, q.u0, q.v1), b = corner(q.sx, -q.sy, q.u1, q.v1);
        auto d = corner(q.sx, q.sy, q.u1, q.v0), e = corner(-q.sx, q.sy, q.u0, q.v0);
        *dst++ = a; *dst++ = b; *dst++ = d;
        *dst++ = a; *dst++ = d; *dst++ = e;
        if (!--count) break;
    }
    bgfx::setVertexBuffer(0, &buffer);
    return true;
}
// Slot 14 needs a snapshot that cannot include the glass itself. Both
// attachments follow the backbuffer through resizes. Only the colour is read.
bool prepareOpaqueScene() {
    if (!bgfx::isValid(g.opaqueScene)) {
        const bgfx::TextureHandle targets[] = {
            bgfx::createTexture2D(bgfx::BackbufferRatio::Equal, false, 1,
                                  bgfx::TextureFormat::BGRA8, BGFX_TEXTURE_RT),
            bgfx::createTexture2D(bgfx::BackbufferRatio::Equal, false, 1,
                                  bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT_WRITE_ONLY)
        };
        if (bgfx::isValid(targets[0]) && bgfx::isValid(targets[1]))
            g.opaqueScene = bgfx::createFrameBuffer(2, targets, true);
        if (!bgfx::isValid(g.opaqueScene)) {
            for (auto target : targets)
                if (bgfx::isValid(target)) bgfx::destroy(target);
            trace(" opaque scene unavailable, skipping refraction\n");
            return false;
        }
    }
    bgfx::setViewFrameBuffer(kOpaqueView, g.opaqueScene);
    bgfx::setViewRect(kOpaqueView, 0, 0, uint16_t(g.width), uint16_t(g.height));
    bgfx::touch(kOpaqueView);
    return true;
}
} // namespace

void render() {
    if (!g.inited) return;

    // WM_SIZE may arrive while the old host is still active. Always use the
    // actual drawable client rectangle for both reset and projection.
    RECT client{};
    if (g.hwnd && GetClientRect(g.hwnd, &client)) {
        if (client.right <= client.left || client.bottom <= client.top) return;
        on_resize(client.right - client.left, client.bottom - client.top);
    }
    const bool presentAgain = g.sizeDirty || g.paperDollRefresh;
    g.paperDollRefresh = false;
    auto finishFrame = [&] {
        bgfx::frame();
        // A swapchain transition/background upload needs another present even
        // if animation is stopped. Never require mouse orbit to show it.
        if (presentAgain && g.hwnd && IsWindowVisible(g.hwnd))
            InvalidateRect(g.hwnd, nullptr, FALSE);
    };
    if (g.sizeDirty) {
        if (!g.trace) openTrace();
        bgfx::reset((uint32_t)g.width, (uint32_t)g.height, kResetFlags);
        g.sizeDirty = false;
    }
    bgfx::setViewRect(kPreviewView, 0, 0, uint16_t(g.width), uint16_t(g.height));
    bgfx::touch(kPreviewView);
    g.paperDollBackground.draw(kPreviewView);

    if (g.ordered.empty()) { g.trace.reset(); finishFrame(); return; }

    const float width = float(g.width), height = float(g.height);
    // The screen-space UVs refer to this render viewport.
    const float screenDims[4] = {1.0f / width, 1.0f / height, width, height};
    const auto now = GetTickCount64();
    const float dt = g.lastEffectTick ? std::min(0.1f, float(now - g.lastEffectTick) * 0.001f)
                                       * render::animation_speed() : 0;
    g.lastEffectTick = now;
    g.effectTime += dt;
    const float time = static_cast<float>(g.effectTime);
    trace(" frame viewport %dx%d time %.3f\n", g.width, g.height, time);

    // The camera does not move: it sits back along -Z with a plain +Y up, and
    // the trackball turns the model instead (see State::rot). That is what
    // castlemist::render does, and it is why the up vector can be a constant --
    // there is no pole for it to flip across.
    const float camDist = g.radius * g.distMul;
    const float eye[3] = {g.centre[0], g.centre[1], g.centre[2] - camDist};
    const float up[3] = {0.0f, 1.0f, 0.0f};

    float view[16], proj[16], viewProj[16];
    bx::mtxLookAt(view, bx::Vec3(eye[0], eye[1], eye[2]),
                  bx::Vec3(g.centre[0], g.centre[1], g.centre[2]), bx::Vec3(up[0], up[1], up[2]));
    // Near/far bracketed to the model so the depth buffer keeps its precision.
    // Generous on the far side: the trackball can swing a long model's far end
    // well past the centre, and clipping it looks like geometry going missing.
    const float zn = std::max(camDist - g.radius * 2.0f, g.radius * 0.02f);
    const float zf = camDist + g.radius * 6.0f;
    if (g.usesFarDepth) {
        // The original depth-fade shaders decode the sampled red channel as
        // depth = sample * ScreenDims.w - ScreenDims.z. R32F preserves the
        // encoded background value when it exceeds one on wide viewports.
        const float encoded = (zf + width) / height;
        if (encoded != g.encodedFarDepth) {
            bgfx::updateTexture2D(g.texFarDepth, 0, 0, 0, 0, 1, 1, bgfx::copy(&encoded, sizeof(encoded)));
            g.encodedFarDepth = encoded;
        }
        trace(" slot 12 background depth %g encoded %g\n", zf, encoded);
    }
    const float aspect = float(g.width) / float(g.height > 0 ? g.height : 1);
    bx::mtxProj(proj, 60.0f, aspect, zn, zf, bgfx::getCaps()->homogeneousDepth);
    bx::mtxMul(viewProj, view, proj);

    // GW2's shaders want the transpose of what bx builds: bx is row-vector
    // (`v * M`), GW2's HLSL multiplies `mul(M, v)`. Uploaded as bx builds them,
    // every vertex lands off screen.
    float viewProjT[16], viewT[16], projT[16];
    bx::mtxTranspose(viewProjT, viewProj);
    bx::mtxTranspose(projT, proj);
    // The SKINNED vertex shader asks for `View`, where the plain one asks for
    // `World` -- both at cbuffer offset 160. It was not in the fed set at all, so
    // a skinned draw got whatever was left in that register.
    bx::mtxTranspose(viewT, view);

    // ------------------------------------------------------------------
    // Pose the rig once for the whole frame. Every skinned draw reads the same
    // per-bone result and only differs in which slots it picks out of it.
    //
    // The palette is WORLD-space, not model-space. GW2's skinned vertex shader
    // declares no `World` and no `WorldView` -- only `View` and `ViewProjection`
    // (verified on the real shaders with `gw2bgfx_probe --skinned`). The object
    // transform is therefore baked into the bone matrices by the engine, and
    // there is no later stage that could apply it.
    //
    // That is why a model-space palette made the view unrotatable: the trackball
    // lives in `g.world`, the skinned shader never reads it, so skinned geometry
    // ignored the mouse entirely -- animating or not. Note the consequence for
    // the bind pose too: `InverseBind * BindWorld` is identity, so a bind-pose
    // slot must upload `world`, NOT identity.
    // ------------------------------------------------------------------
    const bool posed = (g.clipIndex >= 0 && g.clipIndex < (int)g.clips.size() && !g.poseBones.empty());
    float phase = 0;
    if (posed) {
        const castlemist::granny::Anim& clip = g.clips[g.clipIndex];
        if (g.playing) {
            if (g.lastTickMs != 0 && now > g.lastTickMs)
                g.animTime += float(now - g.lastTickMs) * 0.001f * render::animation_speed();
            g.lastTickMs = now;
        }
        // Wrap rather than clamp, so a clip loops instead of freezing on its
        // last key. granny_anim.hpp's sampler replicates boundary knots and does
        // not loop by itself -- that is a playback decision, not a curve one.
        float t = g.animTime;
        if (clip.duration > 1e-6f) {
            t = std::fmod(t, clip.duration);
            if (t < 0.0f) t += clip.duration;
            phase = t / clip.duration;
        }
        castlemist::granny::composePose(g.poseBones, &clip, t, g.pose, &g.trackByName);
    }

    if (!posed && (!g.parts.empty() || g.hasParticles)) granny::composePose(g.poseBones, nullptr, 0, g.pose);
    for (auto& [slot, p] : g.parts) {
        if (p->socket < 0) continue;
        float socket[16], inverseGrip[16];
        const float* grip = p->grip < 0 ? nullptr : p->bones[p->grip].invWorld;
        if (p->clip.valid) {
            // The held item's visibility keys and skeleton use its own clip duration.
            const float t = p->clip.duration > 0 ? std::fmod(posed ? g.animTime : time, p->clip.duration) : 0;
            p->phase = p->clip.duration > 0 ? t / p->clip.duration : 0;
            granny::composePose(p->bones, &p->clip, t, p->pose, &p->tracks);
            if (p->grip >= 0) {
                float animatedGrip[16];
                detail::socket_matrix(nullptr, p->pose[p->grip], animatedGrip);
                bx::mtxInverse(inverseGrip, animatedGrip);
                grip = inverseGrip;
            }
        } else if (p->pose.empty() && !p->effects.emitters.empty()) {
            granny::composePose(p->bones, nullptr, 0, p->pose);
        }
        detail::socket_matrix(grip, g.pose[p->socket], socket);
        bx::mtxMul(p->world, socket, g.world);
        trace(" slot %d socket %s at (%g,%g,%g)\n", int(slot), g.poseBones[p->socket].name,
              g.pose[p->socket].pos[0], g.pose[p->socket].pos[1], g.pose[p->socket].pos[2]);
    }

    if (g.hasParticles) {
        if (g.body) advanceParticles(*g.body, dt, phase);
        for (auto& [slot, part] : g.parts) advanceParticles(*part, dt, part->phase);
    }
    const bool inspect = g.mode <= CharacterMode::Wireframe;
    const bool captureScene = !inspect && std::any_of(g.ordered.begin(), g.ordered.end(), [](const auto& pair) {
        return pair.second->visible && pair.second->samplesScene;
    }) && prepareOpaqueScene();
    std::vector<float> palette;
    for (const auto& [part, draw] : g.ordered) {
        const Draw& d = *draw;
        if (!d.visible || (d.samplesScene && !captureScene)) continue;
        if (d.particles && (g.mode == CharacterMode::Plain || g.mode == CharacterMode::Wireframe)) continue;
        if (!d.particles && !part->overrides.shown(uint32_t(d.meshIndex), d.visBone, activeVisibility(*part), part == g.body.get() ? phase : part->phase))
            continue;
        const bool attached = part->socket >= 0;
        const float* world = attached ? part->world : g.world;
        const auto& pose = attached ? part->pose : g.pose;
        const auto& bones = attached ? part->bones :
                            part->skinBinds.empty() ? g.poseBones : part->skinBinds;
        const bool animated = attached ? part->clip.valid : posed || !part->skinBinds.empty();
        auto surfaceMatrix = [&](int bone, float out[16]) {
            if (!animated || bone < 0 || bone >= int(pose.size())) {
                std::memcpy(out, world, 16 * sizeof(float));
                return;
            }
            float skin[16];
            granny::skinMatrix(bones[bone], pose[bone], skin);
            bx::mtxMul(out, skin, world);
        };
        float dw[16], dwv[16], drawWorldT[16], drawWorldViewT[16];
        if (d.particles) {
            if (!render::show_effects() || !bindParticles(part->effects, d, world)) continue;
            bx::mtxIdentity(dw);
        } else {
            surfaceMatrix(d.rigidBone, dw);
        }
        bx::mtxMul(dwv, dw, view);
        bx::mtxTranspose(drawWorldT, dw);
        bx::mtxTranspose(drawWorldViewT, dwv);
        const uint64_t state = g.forceTwoSided ? d.stateTwoSided : d.state;
        trace(" submit view %u mesh %zu material %u state 0x%016llX write mask 0x%llX"
              " depth test 0x%llX blend 0x%llX equation 0x%llX\n",
              kPreviewView, d.meshIndex, d.materialIndex, (unsigned long long)state,
              (unsigned long long)(state & BGFX_STATE_WRITE_MASK),
              (unsigned long long)(state & BGFX_STATE_DEPTH_TEST_MASK),
              (unsigned long long)(state & BGFX_STATE_BLEND_MASK),
              (unsigned long long)(state & BGFX_STATE_BLEND_EQUATION_MASK));

        // Both vertex programs take a transposed world-space palette indexed
        // by the mesh binding table. Only upload slots used by this mesh.
        auto uploadPalette = [&](bgfx::UniformHandle handle, size_t limit) {
            const size_t used = std::min(d.boneSlots.size(), limit);
            const size_t count = std::max<size_t>(1, used);
            palette.resize(count * 16);
            for (size_t i = 0; i < count; ++i) {
                float combined[16];
                surfaceMatrix(i < used ? d.boneSlots[i] : d.rigidBone, combined);
                bx::mtxTranspose(palette.data() + i * 16, combined);
            }
            bgfx::setUniform(handle, palette.data(), uint16_t(count));
        };
        if (inspect && !d.particles) {
            auto& preview = g.preview;
            uploadPalette(preview.bones, 255);
            const bool normal = bgfx::isValid(d.normal) && d.normal.idx != g.texWhite.idx;
            const float settings[] = {float(d.skinned), float(d.packedNormal), float(normal), float(g.mode)};
            bgfx::setUniform(preview.settings, settings);
            bgfx::setUniform(preview.transform, viewProjT);
            bgfx::setTexture(0, preview.albedo, bgfx::isValid(d.diffuse) ? d.diffuse : g.texWhite);
            bgfx::setTexture(1, preview.normal, normal ? d.normal : g.texWhite);
            bgfx::setVertexBuffer(0, d.vb);
            bgfx::setIndexBuffer(d.ib, 0, d.indexCount);
            bgfx::setState(g.mode == CharacterMode::Full ? state :
                BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL);
            bgfx::submit(kPreviewView, preview.program);
            continue;
        }

        auto setAll = [&](const char* stage, const std::vector<BgfxBlobUniform>& list) {
            for (const auto& u : list) {
                if (u.isSampler()) continue;
                bgfx::UniformHandle h = uniformFor(u);
                if (u.name == "Projection") { bgfx::setUniform(h, projT); continue; }
                if (u.name == "ViewProjection") { bgfx::setUniform(h, viewProjT); continue; }
                if (u.name == "World")          { bgfx::setUniform(h, drawWorldT); continue; }
                if (u.name == "WorldView")      { bgfx::setUniform(h, drawWorldViewT); continue; }
                if (u.name == "View")           { bgfx::setUniform(h, viewT); continue; }
                // The engine's bone palette: `mat4 grbones[255]`, global param
                // index 115 (GrGetGlobalParamIndex, table at 0x141BF9660). Read
                // straight off the client's own embedded shaders, whose uniform
                // table records grbones as type 4 / num 255 / regCount 1020
                // (= 255 x 4 float4 rows) -- not inferred.
                //
                // Indexed by BONE-BINDING SLOT, not by rig bone; see
                // Draw::boneSlots. Only the slots this geoset uses are written,
                // and only as many entries as the shader declared: uploading the
                // full 255 when the shader asked for fewer would overrun its
                // constant buffer.
                if (u.name == "grbones") {
                    uploadPalette(h, std::max<uint8_t>(1, u.num));
                    continue;
                }
                if (u.name == "CameraPosition") {
                    const float v[4] = {eye[0], eye[1], eye[2], 1.0f};
                    bgfx::setUniform(h, v);
                    continue;
                }
                auto setVec4 = [&](const float* value, const char* source) {
                    bgfx::setUniform(h, value);
                    trace("  %s %s byte %u token 0x%08X %s (%g,%g,%g,%g)\n", stage,
                          u.name.c_str(), u.regIndex, u.constantToken, source,
                          value[0], value[1], value[2], value[3]);
                };
                if (u.name == "Time") {
                    const float v[4] = {time, time, time, time};
                    setVec4(v, "frame time");
                    continue;
                }
                if (u.name == "ScreenDims") {
                    setVec4(screenDims, "viewport");
                    continue;
                }
                if (part->mount) {
                    int row = extract::mount_dye_row(u.name);
                    if (row >= 0) {
                        if (auto value = part->mount->row(row)) {
                            setVec4(value->data(), "mount dye");
                            continue;
                        }
                    }
                }
                const auto mc = d.matConsts.find(u.constantToken);
                if (u.type() == 2 && u.num <= 1 && mc != d.matConsts.end() && mc->second) {
                    // With a solid white mask the offline reflection cube
                    // fills the whole surface. Limit just this gain to unity
                    // so values such as 10 don't clip all the skin detail.
                    if (d.unmaskedBacklight && u.name == "blint" && mc->second->v[0] > 1) {
                        Vec4 value = *mc->second;
                        value.v[0] = 1;
                        setVec4(value.v, "preview backlight");
                        continue;
                    }
                    setVec4(mc->second->v, "material");
                    continue;
                }
                auto eg = kEngineUniforms.find(u.name);
                if (eg != kEngineUniforms.end()) {
                    Vec4 value = eg->second;
                    // Shader uses the material programs with a neutral preview
                    // light. Game 1:1 keeps the measured paper-doll rig.
                    if (g.mode == CharacterMode::Shader) {
                        if (u.name == "shRed" || u.name == "shGreen" || u.name == "shBlue")
                            value = {{0, .13f, 0, .64f}};
                        else if (u.name == "shSun" || u.name == "shSunData")
                            value = {{-.4f, .62f, -.675f, 0}};
                        else if (u.name == "shSunColor") value = {{.78f, .76f, .72f, 1}};
                        else if (u.name == "BacklightColor") value = {{.45f, .45f, .45f, 1}};
                    }
                    if (u.name == "shRed" || u.name == "shGreen" || u.name == "shBlue" ||
                        u.name == "shSunColor" || u.name == "BacklightColor")
                        for (float& v : value.v) v *= render::light_intensity();
                    setVec4(value.v, "engine default");
                    continue;
                }
                // bgfx uniforms persist across submissions. A missing value
                // must never inherit a different skin's constants.
                static constexpr float zero[255 * 16]{};
                bgfx::setUniform(h, zero, std::max<uint8_t>(1, u.num));
                trace("  %s unresolved uniform %s byte %u token 0x%08X\n",
                      stage, u.name.c_str(), u.regIndex, u.constantToken);
            }
        };
        setAll("VS", d.vsU);
        setAll("PS", d.psU);
        for (const auto& binding : d.textures) {
            auto texture = d.samplesScene && binding.slot == 14
                         ? bgfx::getTexture(g.opaqueScene) : binding.texture;
            bgfx::setTexture(binding.slot, binding.sampler, texture, binding.flags);
        }

        if (!d.particles) {
            bgfx::setVertexBuffer(0, d.vb);
            bgfx::setIndexBuffer(d.ib, 0, d.indexCount);
        }
        bgfx::setState(state);
        // Reuse the complete draw, including its bone palette, in both views.
        if (captureScene && !d.samplesScene && !(state & BGFX_STATE_BLEND_MASK))
            bgfx::submit(kOpaqueView, d.program, 0, BGFX_DISCARD_NONE);
        bgfx::submit(kPreviewView, d.program, 0, BGFX_DISCARD_ALL);
    }

    finishFrame();
    g.trace.reset();
}

} // namespace castlemist::gw2bgfxview

#endif // CASTLEMIST_HAVE_BGFX
