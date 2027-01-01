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
#include "castlemist/render/path_trace.h"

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
bool set_model(Gw2Dat&, uint32_t, std::string& error, ModelPreset) { error = kUnavailable; return false; }
bool set_trace_model(Gw2Dat&, uint32_t, pathtrace::Mesh&, std::string& error) { error = kUnavailable; return false; }
void reset_trace_view(const pathtrace::Mesh&) {}
bool capture_trace_frame(pathtrace::Frame&) { return false; }
bool set_map(const Gw2Dat&, const MapScene&, std::string& error) { error=kUnavailable; return false; }
bool has_map() { return false; }
void set_map_layer(int, bool) {}
void frame_map_layer(int) {}
void map_move(float,float,float,float) {}
void clear_model() {}
bool has_model() { return false; }
CharacterMode character_mode() { return CharacterMode::Game; }
bool set_character_mode(CharacterMode) { return false; }
bool equip(Gw2Dat&, Slot, const Equipment&, std::string& error) { error = kUnavailable; return false; }
void unequip(Slot) {}
Equipment equipped(Slot) { return {}; }
COLORREF skin_color() { return CLR_INVALID; }
void set_skin_color(COLORREF) {}
std::vector<FaceControl> face_controls() { return {}; }
void set_face_control(uint64_t, bool, float) {}
void reset_face() {}
void frame_face(bool) {}
uint32_t skin_infusion() { return 0; }
void set_skin_infusion(uint32_t) {}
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
bool begin_movement(Gw2Dat&, std::string& error) { error = kUnavailable; return false; }
void end_movement() {}
bool movement_active() { return false; }
MovementStatus movement_status() { return {}; }
void move_character(MovementInput, float) {}
void reset_movement() {}
bool set_companion(Gw2Dat&, Companion, uint32_t, std::string& error, uint32_t) { error = kUnavailable; return false; }
uint32_t companion_file(Companion) { return 0; }
bool movement_emote(int) { return false; }
SkillKind skill_kind(int) { return SkillKind::None; }
bool movement_skill(int) { return false; }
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
void render_at(float) {}
const std::string& last_status() { return kUnavailable; }
} // namespace castlemist::gw2bgfxview

#else

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <span>
#include <tuple>
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <limits>
#include <vector>

#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <bx/math.h>
#include <glm/gtc/type_ptr.hpp>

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
#include "detail/meadow.h"
#include "detail/face_morph.h"
#include "detail/model_orientation.h"
#include "detail/native_map_plan.h"
#include "detail/math.h"
#include "castlemist/extract/terrain.h"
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
constexpr bgfx::ViewId kDepthView = 1;
constexpr bgfx::ViewId kPreviewView = 2;
constexpr float kVerticalFov = 60.f;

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
    bgfx::DynamicVertexBufferHandle editable = BGFX_INVALID_HANDLE;
    std::unique_ptr<detail::MorphMesh> morph;
    std::unique_ptr<detail::ClothSurface> cloth;
    void bindVertices() const {
        if (bgfx::isValid(editable)) bgfx::setVertexBuffer(0, editable);
        else bgfx::setVertexBuffer(0, vb);
    }
    bgfx::IndexBufferHandle ib = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    std::vector<BgfxBlobUniform> vsU, psU;
    std::vector<TextureBinding> textures;
    bool packedNormal = false;
    bool inspectOverlay = false;
    bool sharedProgram = false;
    std::vector<std::pair<bgfx::IndexBufferHandle,uint32_t>> lods;
    bgfx::TextureHandle diffuse = BGFX_INVALID_HANDLE, normal = BGFX_INVALID_HANDLE;
    bool visible = true;
    uint64_t visBone = 0;
    bool particles = false;
    mdl::MaterialTarget target;
    bool samplesScene = false;
    bool samplesDepth = false;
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
    std::vector<extract::composite::FaceBone> faceBones;
    float faceCentre[3]{}, faceRadius = 0;
    render::ParticleSystem effects;
    mdl::VisibilityBank visibility;
    mdl::MeshOverrides overrides;
    std::vector<Draw> draws;
    std::map<std::pair<uint32_t, bool>, bgfx::TextureHandle> texByFileId;
    bgfx::TextureHandle atlas[3] = {BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE};
    // Rebuild skin tones from original pixels even after repeated changes.
    std::vector<uint8_t> diffuse;
    std::vector<detail::Region> skinRegions;
    bool colorable = false;
    unsigned dyeMask = 0;
    std::optional<extract::MountDyes> mount;
    int socket = -1, grip = -1;
    bool independent = false;
    int ownClip = -1;
    bool ownPose() const { return independent || socket >= 0; }
    bool ownAnimation() const { return independent ? ownClip >= 0 : clip.valid; }
    mdl::Skeleton rig;
    std::vector<granny::PoseBone> bones;
    std::vector<granny::PoseBone> skinBinds;
    std::vector<granny::PoseXform> pose;
    granny::Anim clip;
    float clipTime = 0;
    std::unordered_map<std::string, int> tracks;
    float world[16]{};
    int skipped = 0, missingTextures = 0;
    int skinned = 0, rigid = 0;
    Part() = default;
    Part(const Part&) = delete;
    Part& operator=(const Part&) = delete;
    ~Part();
};

struct SceneActor {
    MountKind kind = MountKind::Generic;
    Part part;
    granny::PoseBlend blend;
    uint32_t file = 0;
    float scale = 1;
    float centre[3]{};
    int seat = -1;
    detail::MotionClips names;
    std::vector<granny::Anim> clips;
};

struct MovementScene {
    detail::MeadowScene meadow;
    std::unique_ptr<Part> terrain;
    CharacterMode previousMode = CharacterMode::Game;
    granny::PoseBlend blend;
    granny::PoseLayer side;
    int sideClip = -1;
    std::unordered_map<std::string,int> sideTracks;
    std::unordered_map<int,float> strideOrigins;
    float phase = 0;
    bool striding = false, stroking = false;
    float clothTime = 0;
    detail::CharacterMotion player;
    detail::MotionClips names;
    std::map<Companion, std::unique_ptr<SceneActor>> actors;
    int previousClip = -1;
    float previousTime = 0;
    bool previousPlaying = false;
};

// The worker owns a separate read-only archive and never touches bgfx or UI state.
// One prepared model at a time bounds the decoded CPU staging memory.
struct PreparedTexture {
    int width=0, height=0;
    bool srgb=false;
    uint8_t skip=0;
    std::vector<uint8_t> dds;
    std::vector<std::vector<uint8_t>> levels;
    size_t bytes=0;
};
struct PreparedMapModel {
    uint32_t fileId=0;
    mdl::Model model;
    std::vector<mdl::GeosetRaw> geosets;
    std::map<uint32_t,std::shared_ptr<const AmatPackage>> amats;
    std::map<uint32_t,PreparedTexture> textures;
    size_t geometryBytes=0;
    std::string error;
};
struct MapWork {
    std::atomic<bool> cancelled{false};
    std::mutex mutex;
    std::unique_ptr<PreparedMapModel> ready;
    Gw2Dat archive;
    std::string path;
    uint64_t fileSize=0;
    uint32_t sequence=0,mftCrc=0,directoryCrc=0;
    std::shared_ptr<const nlohmann::json> tpl;
    // Used only by the worker. Shared ownership also covers eviction while a
    // prepared result still refers to a package.
    std::map<uint32_t,std::shared_ptr<const AmatPackage>> amats;
    size_t amatBytes=0;
};
struct NativeMap {
    detail::NativeMapPlan plan;
    std::shared_ptr<MapWork> work;
    std::map<uint32_t,std::unique_ptr<Part>> models;
    std::map<uint32_t,bgfx::TextureHandle> textures;
    std::map<std::tuple<uint32_t,uint32_t,uint32_t>,bgfx::ProgramHandle> programs;
    struct Bounds { render::Vec3 centre{}; float radius=1; };
    std::map<uint32_t,Bounds> bounds;
    std::vector<render::Mat4> worlds;
    std::shared_ptr<MapTerrainSurface> terrain;
    MapEnvRig env;
    bgfx::VertexBufferHandle groundVB=BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle groundIB=BGFX_INVALID_HANDLE;
    uint32_t groundIndices=0;
    uint32_t loading=0, lastFile=0;
    size_t textureBytes=0, geometryBytes=0, skippedMeshes=0, textureMisses=0, meshBuffers=0;
    size_t visible=0, draws=0, budgetModels=0, failedModels=0;
    bool budgetHit=false;
    float eye[3]{}, yaw=0, pitch=0, speed=3000, farPlane=150000;
    std::string lastError;
};

struct State {
    bool inited = false;
    HWND hwnd = nullptr;
    int width = 16, height = 16;
    bool sizeDirty = false;
    bool paperDollRefresh = false;
    std::unique_ptr<std::FILE, decltype(&std::fclose)> trace{nullptr, &std::fclose};

    std::unique_ptr<NativeMap> map;
    std::unique_ptr<MovementScene> movement;
    std::unique_ptr<Part> body;
    std::map<Slot, std::unique_ptr<Part>> parts;
    std::vector<std::pair<Part*, Draw*>> ordered;
    std::shared_ptr<const detail::Catalog> catalog = std::make_shared<detail::Catalog>();
    int race = -1;
    CharacterMode mode = CharacterMode::Game;
    detail::CharacterPreview preview;
    detail::PaperDollBackground paperDollBackground;
    COLORREF skinColor = CLR_INVALID;
    uint32_t skinInfusion = 0;
    detail::Weights faceWeights, regionWeights;
    std::vector<granny::LocalFactors> faceFactors;
    float originalCentre[3]{}, originalRadius = 0;
    bool timeDependent = false;
    bool hasParticles = false;
    bgfx::TextureHandle texWhite = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle texCube = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle texFarDepth = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle opaqueScene = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle sceneDepth = BGFX_INVALID_HANDLE;
    detail::ScreenQuad depthPass;
    bool usesFarDepth = false;
    float encodedFarDepth = 0;
    /// bgfx dedupes uniforms by name internally, but the host still needs a
    /// handle per name to call setUniform. Kept for the device's lifetime.
    std::map<std::string, bgfx::UniformHandle> uniforms;
    std::map<std::string,uint8_t> uniformCounts;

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
    float fittedRotation[16]{}, fittedDistance = 0;

    // Initially enabled for standalone static, opaque props.
    bool forceTwoSided = false;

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
    std::vector<mdl::FootContacts> clipContacts;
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
    return castlemist::cmp::decode_archive_payload_with_policy(raw, e.extra_bytes(), maxBytes);
}

bgfx::UniformHandle uniformFor(const BgfxBlobUniform& u) {
    auto it = g.uniforms.find(u.name);
    if (it != g.uniforms.end() && g.uniformCounts[u.name]>=std::max<uint8_t>(1,u.num)) return it->second;

    bgfx::UniformType::Enum type = bgfx::UniformType::Vec4;
    if (u.isSampler())      type = bgfx::UniformType::Sampler;
    else if (u.type() == 3) type = bgfx::UniformType::Mat3;
    else if (u.type() == 4) type = bgfx::UniformType::Mat4;

    bgfx::UniformHandle h = bgfx::createUniform(u.name.c_str(), type, std::max<uint8_t>(1, u.num));
    if (bgfx::isValid(h)) {
        if (it!=g.uniforms.end() && bgfx::isValid(it->second)) bgfx::destroy(it->second);
        g.uniforms[u.name] = h;
        g.uniformCounts[u.name]=std::max<uint8_t>(1,u.num);
    }
    return h;
}

Part::~Part() {
    for (auto handle : atlas)
        if (bgfx::isValid(handle)) bgfx::destroy(handle);
    for (Draw& d : draws) {
        if (bgfx::isValid(d.vb)) bgfx::destroy(d.vb);
        if (bgfx::isValid(d.editable)) bgfx::destroy(d.editable);
        if (bgfx::isValid(d.ib)) bgfx::destroy(d.ib);
        if (!d.sharedProgram && bgfx::isValid(d.program)) bgfx::destroy(d.program);
        for (auto [h,count] : d.lods) if (bgfx::isValid(h)) bgfx::destroy(h);
    }
    // Textures are shared between draws via the fileId cache, so they are freed
    // here rather than per draw. The 1x1 stand-ins are not in this map.
    for (auto& kv : texByFileId)
        if (bgfx::isValid(kv.second) && kv.second.idx != g.texWhite.idx) bgfx::destroy(kv.second);
}

void clearMap() {
    if (!g.map) return;
    auto& m=*g.map;
    if(m.work) m.work->cancelled=true;
    m.models.clear(); // draws borrow map programs and textures
    for (auto [key,h] : m.programs) if (bgfx::isValid(h)) bgfx::destroy(h);
    for (auto [key,h] : m.textures) if (bgfx::isValid(h) && h.idx!=g.texWhite.idx) bgfx::destroy(h);
    if (bgfx::isValid(m.groundVB)) bgfx::destroy(m.groundVB);
    if (bgfx::isValid(m.groundIB)) bgfx::destroy(m.groundIB);
    g.map.reset();
    for(auto& [name,h]:g.uniforms) if(bgfx::isValid(h)) bgfx::destroy(h);
    g.uniforms.clear(); g.uniformCounts.clear();
    bgfx::setDebug(BGFX_DEBUG_NONE);
}

void destroyDraws() {
    clearMap();
    g.race = -1;
    if (g.mode == CharacterMode::Wireframe) bgfx::setDebug(BGFX_DEBUG_NONE);
    g.mode = CharacterMode::Game;
    g.skinColor = CLR_INVALID;
    g.skinInfusion = 0;
    g.faceWeights.clear();
    g.regionWeights.clear();
    g.faceFactors.clear();
    g.originalRadius = 0;
    g.fittedDistance = 0;
    g.timeDependent = false;
    g.hasParticles = false;
    g.trace.reset();
    g.usesFarDepth = false;
    g.ordered.clear();
    g.movement.reset();
    g.parts.clear();
    g.body.reset();

    // The rig belongs to the model, not the device: drop it with the draws so a
    // model swap cannot leave the next one posed by the previous one's clips, or
    // leave `poseBones` pointing into a freed bone array.
    g.poseBones.clear();
    g.skel = mdl::Skeleton{};
    g.clips.clear();
    g.clipBank.clear();
    g.clipContacts.clear();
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

        // No map probe in an isolated model. Bind a neutral cube without
        // painting highlights onto the material or clamping its gain.
        constexpr uint32_t neutral[6] = {0xff404040,0xff404040,0xff404040,0xff404040,0xff404040,0xff404040};
        g.texCube = bgfx::createTextureCube(1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                            bgfx::copy(neutral, sizeof(neutral)));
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
    g.depthPass.release();
    for (auto& kv : g.uniforms)
        if (bgfx::isValid(kv.second)) bgfx::destroy(kv.second);
    g.uniforms.clear(); g.uniformCounts.clear();
    if (bgfx::isValid(g.texWhite)) bgfx::destroy(g.texWhite);
    if (bgfx::isValid(g.texCube)) bgfx::destroy(g.texCube);
    if (bgfx::isValid(g.texFarDepth)) bgfx::destroy(g.texFarDepth);
    if (bgfx::isValid(g.opaqueScene)) bgfx::destroy(g.opaqueScene);
    if (bgfx::isValid(g.sceneDepth)) bgfx::destroy(g.sceneDepth);
    g.opaqueScene = BGFX_INVALID_HANDLE;
    g.sceneDepth = BGFX_INVALID_HANDLE;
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
bool uses_shader_time() { return g.map || g.movement || g.timeDependent || (g.hasParticles && render::show_effects()); }

void request_frame() {
    // The pinned build runs the renderer on the API thread.
    g_callback.pixels.clear();
    if (g.inited) bgfx::requestScreenShot(BGFX_INVALID_HANDLE, "castlemist");
}
const std::vector<uint32_t>& captured_frame() { return g_callback.pixels; }

void orbit(float d_yaw, float d_pitch) {
    if (g.movement) {
        auto& p = g.movement->player;
        p.yaw -= d_yaw;
        p.pitch = std::clamp(p.pitch - d_pitch, -.12f, 1.32f);
        return;
    }
    if (g.map) {
        g.map->yaw += d_yaw;
        g.map->pitch = std::clamp(g.map->pitch - d_pitch, -1.5f,1.5f);
        return;
    }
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

void zoom(float factor) {
    if (g.movement) {
        auto& p = g.movement->player;
        p.zoom = std::clamp(p.zoom * factor, .45f, 3.f);
        return;
    }
    if (g.map) { g.map->speed=std::clamp(g.map->speed/factor, 100.f, 40000.f); return; }
    g.distMul = std::clamp(g.distMul * factor, 0.2f, 20.0f);
}

void reset_view() {
    if (g.movement) { reset_movement(); return; }
    if (g.map) { frame_map_layer(-1); return; }
    if (g.fittedDistance > 0) {
        std::copy_n(g.fittedRotation, 16, g.rot);
        g.distMul = g.fittedDistance;
    } else {
        bx::mtxIdentity(g.rot);
        g.distMul = 3.0f;
    }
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
    if (g.body) g.body->effects.restart();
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
    return g.playing && g.clipIndex >= 0 && g.clipIndex < (int)g.clips.size();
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
                Part& part, std::string& error, const PreparedMapModel* prepared = nullptr,
                const std::vector<uint8_t>* morphSource = nullptr,
                std::span<const bgfx::TextureHandle> controls = {},
                std::span<const size_t> clothPieces = {}) {
    // boneBindings token64 -> skeleton index, via the engine's own bone-name
    // tokenizer. Built once for the model and shared by every geoset.
    std::unordered_map<uint64_t, int> tokMap;
    tokMap.reserve(rig.bones.size() * 2);
    for (size_t i = 0; i < rig.bones.size(); ++i)
        tokMap[mdl::tokenizeBoneName(rig.bones[i].name)] = (int)i;

    auto loadTexture = [&](uint32_t fileId, bool diffuse) -> bgfx::TextureHandle {
        if (prepared) {
            auto& m=*g.map;
            if (auto it=m.textures.find(fileId);it!=m.textures.end()) {
                if (it->second.idx==g.texWhite.idx) ++part.missingTextures;
                return it->second;
            }
            auto it=prepared->textures.find(fileId);
            if (it==prepared->textures.end() || !it->second.bytes) {
                ++part.missingTextures;
                return g.texWhite;
            }
            const auto& t=it->second;
            if (m.textures.size()>=detail::mapTextureLimit || t.bytes>detail::mapTextureBudget-m.textureBytes) {
                ++part.missingTextures; m.budgetHit=true; return g.texWhite;
            }
            bgfx::TextureHandle h=BGFX_INVALID_HANDLE;
            const uint64_t flags=kAssetSamplerFlags | (t.srgb ? BGFX_TEXTURE_SRGB : 0);
            if (!t.dds.empty()) {
                h=bgfx::createTexture(bgfx::copy(t.dds.data(),uint32_t(t.dds.size())),flags,t.skip);
            } else if (!t.levels.empty()) {
                h=uploadRgba(t.width,t.height,true,flags,[&](size_t level,int,int) {
                    return level<t.levels.size()?t.levels[level]:std::vector<uint8_t>{};
                });
            }
            if (!bgfx::isValid(h)) { h=g.texWhite; ++part.missingTextures; }
            else m.textureBytes+=t.bytes;
            m.textures.emplace(fileId,h);
            return h;
        }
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
    const uint64_t effectToken = mdl::kAmatOpaqueEffectToken;
    const int maxQuality = 4;

    std::map<uint32_t, AmatPackage> amatByMaterial;
    int& skipped = part.skipped;

    // Cloud materials have no static geoset. Reuse the original AMAT
    // selection and sampler bindings, then supply transient billboard vertices.
    std::vector<mdl::GeosetRaw> clouds;
    if (!prepared && !model.effects.clouds.empty() && part.effects.clouds.empty()) {
        ModelPreview fx;
        fx.joints.resize(rig.bones.size());
        for (size_t i = 0; i < rig.bones.size(); ++i)
            std::copy_n(rig.bones[i].worldPos, 3, fx.joints[i].pos);
        extract::copy_effects(model.effects, rig, fx);
        part.effects.init(fx);
        part.effects.gameShaders = true;
        part.effects.addSurface(model.meshes);
        for (const auto& c : fx.clouds) {
            if (std::any_of(clouds.begin(), clouds.end(),
                            [&](const auto& g) { return g.materialIndex == c.materialIndex; })) continue;
            if (std::none_of(c.emitterIndices.begin(), c.emitterIndices.end(), [&](uint32_t i) {
                return i < fx.emitters.size() && fx.emitters[i].hasPlane;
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
        if (prepared && g.map->meshBuffers+2>detail::mapBufferLimit) { ++skipped;g.map->budgetHit=true;continue; }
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

        const AmatPackage* package=nullptr;
        if (prepared) {
            auto ai=prepared->amats.find(mat->materialFile);
            if (ai!=prepared->amats.end()) package=ai->second.get();
        } else {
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
        package=&ai->second;
        }
        if (!package) { skip("material package unavailable"); continue; }
        const AmatPackage& pkg = *package;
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
        Draw d;
        d.visBone = gs.visBone;
        d.packedNormal = (gs.fvf & (GR_FVF_TANGENT_FRAME | GR_FVF_NORMAL_COMPRESSED)) != 0;
        d.meshIndex = particle ? mesh : gs.sourceIndex;
        d.sortLayer = mat->sortLayer;
        d.sortOrder = mat->sortOrder;
        d.materialIndex = gs.materialIndex;
        d.target = mat->animationTarget();
        const auto key=std::tuple{mat->materialFile,uint32_t(sel.vertexShaderIndex),uint32_t(sel.pixelShaderIndex)};
        d.sharedProgram=prepared!=nullptr;
        if (prepared) {
            if (auto it=g.map->programs.find(key);it!=g.map->programs.end()) d.program=it->second;
            else if (g.map->programs.size()>=detail::mapProgramLimit) {
                g.map->budgetHit=true; skip("map program budget"); continue;
            }
        }
        if (!bgfx::isValid(d.program)) {
            bgfx::ShaderHandle vsh = bgfx::createShader(bgfx::copy(vsBin.data.data(), (uint32_t)vsBin.data.size()));
            bgfx::ShaderHandle fsh = bgfx::createShader(bgfx::copy(psBin.data.data(), (uint32_t)psBin.data.size()));
            if (!bgfx::isValid(vsh) || !bgfx::isValid(fsh)) {
                if (bgfx::isValid(vsh)) bgfx::destroy(vsh);
                if (bgfx::isValid(fsh)) bgfx::destroy(fsh);
                skip("shader creation failed"); continue;
            }
            d.program=bgfx::createProgram(vsh,fsh,true);
            if (!bgfx::isValid(d.program)) { skip("program creation failed"); continue; }
            if (prepared) g.map->programs.emplace(key,d.program);
        }

        d.vsU = parseBgfxBlobUniforms(vsBin.data);
        d.psU = parseBgfxBlobUniforms(psBin.data);
        pairConstantTokens(d.vsU, vsBin.constants);
        pairConstantTokens(d.psU, psBin.constants);
        bool uniformsOk=true;
        for (const auto& u : d.vsU) uniformsOk &= bgfx::isValid(uniformFor(u));
        for (const auto& u : d.psU) uniformsOk &= bgfx::isValid(uniformFor(u));
        if (!uniformsOk) { if(!d.sharedProgram) bgfx::destroy(d.program); skip("uniform creation failed");continue; }

        const auto hasUniform = [&](const char* name) {
            return std::any_of(d.psU.begin(), d.psU.end(),
                               [name](const auto& u) { return !u.isSampler() && u.name == name; });
        };
        const bool screenSpace = hasUniform("ScreenDims") && hasUniform("TexelOffset");
        // Bind the reflected register, including addressing/filter flags per
        // use. One cached texture can be clamped in one draw and tiled in another.
        bool missingInput = false;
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
                    missingInput = true;
                    trace("  %s unresolved sampler %s slot %u (white)\n", stage, u.name.c_str(), slot);
                } else {
                    const auto& s = *it;
                    if (s.stateIndex < pkg.samplerStates.size()) flags = pkg.samplerStates[s.stateIndex];
                    if (s.textureIndex < mat->textures.size()) {
                        // setTexture replaces the texture's sampling flags. Keep
                        // anisotropy on linear material maps at grazing angles.
                        if (!(flags & (BGFX_SAMPLER_MIN_MASK | BGFX_SAMPLER_MAG_MASK | BGFX_SAMPLER_MIP_MASK |
                                       BGFX_SAMPLER_COMPARE_MASK)))
                            flags |= kAssetSamplerFlags;
                        const auto& tex = mat->textures[s.textureIndex];
                        uint32_t fileId = tex.fileId;
                        // ModelTextureData with a null filename can request a
                        // character composite via the Token64 blitId instead.
                        const int channel = extract::composite::channel(tex.blitId);
                        if (!fileId && channel == 0) fileId = part.item.baseAtlas;
                        if (!fileId && channel == 1) fileId = part.item.normalAtlas;
                        if (s.textureIndex < controls.size() && bgfx::isValid(controls[s.textureIndex])) {
                            h = controls[s.textureIndex];
                        } else if (fileId) {
                            h = loadTexture(fileId, channel == 0 ||
                                (channel < 0 && stage[0] == 'P' && slot == 0 && s.textureIndex == 0));
                        } else if (channel >= 0 && bgfx::isValid(part.atlas[channel])) {
                            h = part.atlas[channel];
                            trace("  %s slot %u composite channel %d\n", stage, slot, channel);
                        } else {
                            ++part.missingTextures;
                            trace("  missing atlas token 0x%llX\n", (unsigned long long)tex.blitId);
                        }
                        missingInput |= h.idx == g.texWhite.idx;
                        trace("  %s slot %u material index %u file %u%s sampler 0x%X\n", stage, slot,
                              s.textureIndex, fileId, h.idx == g.texWhite.idx ? " (white stand-in)" : "", flags);
                        if (stage[0] == 'P') {
                            if (channel == 0 || (channel < 0 && s.textureIndex == 0)) d.diffuse = h;
                            if (channel == 1) d.normal = h;
                        }
                    } else {
                        if (screenSpace && s.textureIndex == 35 && slot == 12) {
                            if (!bgfx::isValid(g.texFarDepth))
                                g.texFarDepth = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::R32F,
                                                                     BGFX_SAMPLER_POINT);
                            if (bgfx::isValid(g.texFarDepth)) {
                                h = g.texFarDepth;
                                d.samplesDepth = true;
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
                              h.idx == g.texCube.idx ? "neutral cube" :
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
                if (!d.sharedProgram) bgfx::destroy(d.program);
                skip("skin requires grbones");
                continue;
            }
        }
        d.rigidBone = rigidBone;
        if (skinned) d.boneSlots = std::move(boneSlots);

        if (particle) {
            // Refraction and masked planes need not blend or use slot 0.
            // Suppress only draws with missing material inputs.
            if (missingInput) {
                if (!d.sharedProgram) bgfx::destroy(d.program);
                skip("unresolved cloud texture");
                continue;
            }
            d.particles = true;
            part.draws.push_back(std::move(d));
            continue;
        }

        if (morphSource && (gs.fvf & GR_FVF_POSITION) && gs.vertexCount &&
            size_t(gs.vertexCount)*layout.getStride() == gs.vertexBytes.size()) {
            auto targets = detail::readTargets(*morphSource, gs.sourceIndex, gs.vertexCount);
            if (!targets.empty()) {
                d.morph = std::make_unique<detail::MorphMesh>();
                d.morph->targets = std::move(targets);
                d.morph->source = gs.vertexBytes;
                d.morph->stride = layout.getStride();
                d.morph->normalOffset = layout.getOffset(bgfx::Attrib::Normal);
                d.morph->floatNormal = gs.fvf & GR_FVF_NORMAL;
                d.morph->packedNormal = gs.fvf & (GR_FVF_NORMAL_COMPRESSED | GR_FVF_TANGENT_FRAME);
                const float radius = .5f * std::max({gs.maxB[0]-gs.minB[0], gs.maxB[1]-gs.minB[1],
                                                     gs.maxB[2]-gs.minB[2]});
                if (radius > part.faceRadius) {
                    part.faceRadius = radius;
                    for (int axis = 0; axis < 3; ++axis)
                        part.faceCentre[axis] = (gs.minB[axis]+gs.maxB[axis]) * .5f;
                }
            }
        }
        const size_t clothStart = geosets.size()-clothPieces.size();
        if (!particle && mesh >= clothStart && !d.morph) {
            const auto& piece = model.clothPieces[clothPieces[mesh-clothStart]];
            if (piece.lockCount && piece.lockCount < piece.verts.size() && !piece.edges.empty() &&
                gs.vertexBytes.size() == piece.verts.size()*sizeof(detail::ClothVertex))
                d.cloth = std::make_unique<detail::ClothSurface>(piece,gs);
        }
        const bgfx::Memory* vmem = bgfx::copy(gs.vertexBytes.data(), (uint32_t)gs.vertexBytes.size());
        if (d.morph || d.cloth) d.editable = bgfx::createDynamicVertexBuffer(vmem, layout);
        else d.vb = bgfx::createVertexBuffer(vmem, layout);
        const bgfx::Memory* imem = bgfx::copy(gs.indices.data(), (uint32_t)(gs.indices.size() * 2));
        d.ib = bgfx::createIndexBuffer(imem);
        if ((!bgfx::isValid(d.vb) && !bgfx::isValid(d.editable)) || !bgfx::isValid(d.ib)) {
            if (bgfx::isValid(d.vb)) bgfx::destroy(d.vb);
            if (bgfx::isValid(d.editable)) bgfx::destroy(d.editable);
            if (bgfx::isValid(d.ib)) bgfx::destroy(d.ib);
            if (!d.sharedProgram) bgfx::destroy(d.program);
            skip("geometry buffer creation failed");
            continue;
        }
        if (d.skinned) ++part.skinned;
        else if (rigidBone >= 0) ++part.rigid;
        d.indexCount = (uint32_t)gs.indices.size();
        if (prepared) {
            g.map->meshBuffers+=2;
            for (const auto& indices : gs.lodIndices) {
                if (indices.empty() || indices.size()>=gs.indices.size()) continue;
                if (g.map->meshBuffers>=detail::mapBufferLimit) break;
                auto h=bgfx::createIndexBuffer(bgfx::copy(indices.data(),uint32_t(indices.size()*2)));
                if (bgfx::isValid(h)) { d.lods.emplace_back(h,uint32_t(indices.size())); ++g.map->meshBuffers; }
            }
            std::sort(d.lods.begin(),d.lods.end(),[](const auto& a,const auto& b){return a.second>b.second;});
        }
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
            g.timeDependent |= !d.target.scrolls.empty() ||
                               std::any_of(d.vsU.begin(), d.vsU.end(), time) ||
                               std::any_of(d.psU.begin(), d.psU.end(), time);
        }
        g.skinnedDraws += part.skinned;
        g.rigidDraws += part.rigid;
    };
    if (g.movement && g.movement->terrain) append(*g.movement->terrain);
    if (g.body) append(*g.body);
    if (g.movement)
        for (auto& [type, actor] : g.movement->actors) append(actor->part);
    for (auto& [slot, part] : g.parts) {
        // Retain the underlying armor and its dyes while previewing a full outfit.
        if (g.parts.contains(Slot::Outfit) && slot >= Slot::Shoulders && slot <= Slot::Boots) continue;
        append(*part);
    }
    auto key = [](const Draw& d) {
        const int pass = (d.state & BGFX_STATE_BLEND_MASK) ? 2 : (d.samplesScene || d.samplesDepth) ? 1 : 0;
        return std::tuple{pass, d.sortLayer, d.sortOrder};
    };
    std::stable_sort(g.ordered.begin(), g.ordered.end(), [&](auto a, auto b) {
        return key(*a.second) < key(*b.second);
    });
}
} // namespace

// Native map streaming: worker extracts/decompresses the next unique model,
// AMAT packages and texture data; the UI thread owns all bgfx handles.
namespace {
PreparedTexture prepareMapTexture(Gw2Dat& dat,uint32_t id) {
    PreparedTexture out;
    auto source=extract::load_texture_source(dat,id,false);
    size_t level=0;
    const auto choose=[&](const auto& mips) {
        while (level+1<mips.size() && std::max<int>(mips[level].width,mips[level].height)>detail::mapTextureEdge) ++level;
    };
    auto append=[&](std::vector<uint8_t> pixels,int w,int h) {
        if (w<=0 || h<=0 || pixels.size()!=size_t(w)*h*4) throw std::runtime_error("invalid mip");
        out.bytes+=pixels.size(); out.levels.push_back(std::move(pixels));
    };
    if (!source.dds.empty()) {
        auto t=dds::parse_texture_2d(source.dds);
        if (!t || t->mips.empty()) return {};
        choose(t->mips); out.srgb=t->srgb;
        if (t->block_compressed) {
            // Preserve native DDS channel format and the authored mip tail.
            // bgfx's skip parameter drops the larger levels on creation.
            const auto& top=t->mips[level];
            out.width=int(top.width); out.height=int(top.height);
            if (out.width>4096 || out.height>4096 || source.dds.size()>32ull*1024*1024) return {};
            out.skip=uint8_t(level);
            out.bytes=source.dds.size()-top.offset; // conservative payload estimate
            out.dds=std::move(source.dds); return out;
        }
        int w=int(t->mips[level].width),h=int(t->mips[level].height);
        auto rgba=dds::rgba8_mip(source.dds,*t,level);
        if (rgba.size()!=size_t(w)*h*4 || rgba.empty()) return {};
        while (std::max(w,h)>detail::mapTextureEdge) { rgba=boxHalve(rgba,w,h); w=std::max(1,w/2); h=std::max(1,h/2); }
        out.width=w; out.height=h; append(std::move(rgba),w,h);
        for (size_t i=level+1;i<t->mips.size() && (w>1||h>1);++i) {
            const auto& m=t->mips[i];
            if (int(m.width)!=std::max(1,w/2) || int(m.height)!=std::max(1,h/2)) continue;
            w=int(m.width); h=int(m.height); append(dds::rgba8_mip(source.dds,*t,i),w,h);
        }
    } else {
        const auto& t=source.texture;
        if (t.mips.empty()) return {};
        choose(t.mips);
        auto im=atex::decode(t,level);
        int w=im.width,h=im.height;
        if (w<=0 || h<=0 || im.rgba.size()!=size_t(w)*h*4) return {};
        while (std::max(w,h)>detail::mapTextureEdge) { im.rgba=boxHalve(im.rgba,w,h); w=std::max(1,w/2); h=std::max(1,h/2); }
        out.width=w; out.height=h; append(std::move(im.rgba),w,h);
        for (size_t i=level+1;i<t.mips.size() && (w>1||h>1);++i) {
            if (t.mips[i].width!=std::max(1,w/2) || t.mips[i].height!=std::max(1,h/2)) continue;
            auto mip=atex::decode(t,i); w=mip.width; h=mip.height; append(std::move(mip.rgba),w,h);
        }
    }
    int w=out.width,h=out.height;
    for(size_t i=1;i<out.levels.size();++i) { w=std::max(1,w/2); h=std::max(1,h/2); }
    while (w>1 || h>1) {
        auto pixels=boxHalve(out.levels.back(),w,h); w=std::max(1,w/2); h=std::max(1,h/2); append(std::move(pixels),w,h);
    }
    return out;
}

void startMapJob(NativeMap& m,uint32_t id) {
    auto work=m.work;
    std::unordered_set<uint32_t> known;
    for (const auto& [file,h]:m.textures) known.insert(file);
    m.loading=id;
    m.plan.jobs.at(id).status=detail::NativeMapJob::Status::Loading;
    try {
        std::thread([work,id,known=std::move(known)] {
            auto p=std::make_unique<PreparedMapModel>(); p->fileId=id;
            try {
                if (work->archive.mft_data_list.empty()) {
                    load_dat_file(work->archive,work->path);
                    const auto& d=work->archive;
                    if(d.file_info.file_size!=work->fileSize || d.mft_header.sequence!=work->sequence ||
                       d.metadata_checks.mft_crc_computed!=work->mftCrc ||
                       d.metadata_checks.directory_crc32c_computed!=work->directoryCrc) {
                        work->archive=Gw2Dat{};
                        throw std::runtime_error("archive changed; reopen DAT");
                    }
                }
                auto& dat=work->archive; const auto& tpl=*work->tpl;
                if (work->cancelled) return;
                uint32_t base=get_by_base_id(dat,id);
                if (!base || base>dat.mft_data_list.size()) throw std::runtime_error("model File ID unavailable");
                auto bytes=decomp(dat,base-1,64ull*1024*1024);
                mdl::Extractor ex(bytes,tpl);
                p->model=ex.extract(); p->geosets=ex.extractGeosetsRaw();
                if (p->geosets.empty()) throw std::runtime_error("no model geometry");
                for (const auto& gs:p->geosets) {
                    p->geometryBytes+=gs.vertexBytes.size()+gs.indices.size()*2;
                    for (const auto& indices:gs.lodIndices) p->geometryBytes+=indices.size()*2;
                }
                if (p->geometryBytes>64ull*1024*1024) throw std::runtime_error("model staging geometry limit");
                size_t staging=0,amatStaging=0;
                for (const auto& mat:p->model.materials) {
                    if (work->cancelled) return;
                    if (mat.materialFile && !p->amats.contains(mat.materialFile)) {
                        auto found=work->amats.find(mat.materialFile);
                        if(found!=work->amats.end()) p->amats.emplace(mat.materialFile,found->second);
                        else {
                            auto pkg=std::make_shared<AmatPackage>();
                            try {
                                uint32_t b=get_by_base_id(dat,mat.materialFile);
                                if (b && b<=dat.mft_data_list.size()) {
                                    auto amat=decomp(dat,b-1,32ull*1024*1024);
                                    if(amat.size()>64ull*1024*1024-amatStaging) throw std::runtime_error("AMAT staging budget");
                                    amatStaging+=amat.size();
                                    *pkg=convertAmat(mdl::Extractor(amat,tpl).extractAmatTree());
                                    if(work->amats.size()>=64 || amat.size()>64ull*1024*1024-work->amatBytes) {
                                        work->amats.clear();work->amatBytes=0;
                                    }
                                    work->amats.emplace(mat.materialFile,pkg);work->amatBytes+=amat.size();
                                }
                            } catch (const std::exception& e) { pkg->error=e.what(); }
                            p->amats.emplace(mat.materialFile,std::move(pkg));
                        }
                    }
                    for (const auto& tex:mat.textures) {
                        if (work->cancelled) return;
                        if (!tex.fileId || known.contains(tex.fileId) || p->textures.contains(tex.fileId)) continue;
                        PreparedTexture t;
                        try { t=prepareMapTexture(dat,tex.fileId); } catch (const std::exception&) {}
                        size_t memory=t.dds.empty()?t.bytes:t.dds.size();
                        if (memory>64ull*1024*1024-staging) t={}; else staging+=memory;
                        p->textures.emplace(tex.fileId,std::move(t));
                    }
                }
            } catch (const std::exception& e) { p->error=e.what(); }
            if (!work->cancelled) { std::lock_guard lock(work->mutex); work->ready=std::move(p); }
        }).detach();
    } catch (const std::exception& e) {
        m.plan.jobs.at(id).status=detail::NativeMapJob::Status::Failed;
        m.loading=0; ++m.failedModels; m.lastError=e.what();
    }
}

void pumpMap(NativeMap& m) {
    // Consume at most one model per rendered frame. Texture decode, DAT reads
    // and AMAT parse ran off-thread. A single huge GPU upload can still exceed
    // a frame; the staging cap and small texture mips bound the worst case.
    std::unique_ptr<PreparedMapModel> p;
    { std::lock_guard lock(m.work->mutex); p=std::move(m.work->ready); }
    if (p) {
        using Status=detail::NativeMapJob::Status;
        auto& j=m.plan.jobs.at(p->fileId); m.loading=0; m.lastFile=p->fileId;
        if (!p->error.empty()) { j.status=Status::Failed; ++m.failedModels; m.lastError=p->error;
            if(p->error=="archive changed; reopen DAT") m.work->cancelled=true;
        }
        else if (p->geometryBytes>detail::mapGeometryBudget-m.geometryBytes) {
            j.status=Status::Budget; ++m.budgetModels; m.budgetHit=true;
        } else {
            auto part=std::make_unique<Part>();
            part->visibility.rest=p->model.restVisibility();
            std::string error;
            bool ok=false;
            try { ok=buildDraws(m.work->archive,*m.work->tpl,p->model,p->geosets,p->model.skeleton,*part,error,p.get()); }
            catch (const std::exception& e) { error=e.what(); }
            m.skippedMeshes+=part->skipped; m.textureMisses+=part->missingTextures;
            if (ok) {
                render::Vec3 lo{1e30f,1e30f,1e30f},hi{-1e30f,-1e30f,-1e30f};
                for (const auto& gs:p->geosets) {
                    lo.x=std::min(lo.x,gs.minB[0]); lo.y=std::min(lo.y,gs.minB[1]); lo.z=std::min(lo.z,gs.minB[2]);
                    hi.x=std::max(hi.x,gs.maxB[0]); hi.y=std::max(hi.y,gs.maxB[1]); hi.z=std::max(hi.z,gs.maxB[2]);
                }
                auto d=render::sub(hi,lo);
                NativeMap::Bounds b{{(lo.x+hi.x)*.5f,(lo.y+hi.y)*.5f,(lo.z+hi.z)*.5f},std::sqrt(render::dot(d,d))*.5f};
                if (!std::isfinite(b.radius) || b.radius<1) b={{0,0,0},1};
                m.bounds.emplace(p->fileId,b);
                m.geometryBytes+=p->geometryBytes; m.models.emplace(p->fileId,std::move(part)); j.status=Status::Ready;
            } else {
                for(const auto& d:part->draws) m.meshBuffers-=2+d.lods.size();
                ++m.failedModels; j.status=Status::Failed; m.lastError=error;
            }
        }
    }
    if (!m.loading && !m.work->cancelled) if (auto id=m.plan.next(m.eye)) startMapJob(m,id);
}

// Coarse untextured terrain uses the existing inspection shader. This is a
// deliberately reconstructed ground pass, not a claim of native terrain AMAT.
bool buildMapGround(NativeMap& m,std::string& error) {
    if (!m.terrain) return false;
    const auto& t=*m.terrain;
    if (t.width<2 || t.height<2 || t.heights.size()!=size_t(t.width)*t.height) return false;
    if (!g.preview.prepare(error)) return false;
    const uint32_t step=std::max(1u,(std::max(t.width,t.height)+255u)/256u);
    const uint32_t w=(t.width-1+step-1)/step+1,h=(t.height-1+step-1)/step+1;
    struct Vertex { float pos[3],normal[3],uv[2]; uint8_t indices[4]; float weights[4]; };
    std::vector<Vertex> vertices; vertices.reserve(size_t(w)*h);
    // Build in increasing world Y while reading TRN from its last row.
    auto height=[&](uint32_t x,uint32_t y){return t.heights[size_t(t.height-1-y)*t.width+x];};
    for(uint32_t y=0;y<h;++y) for(uint32_t x=0;x<w;++x) {
        uint32_t sx=std::min(x*step,t.width-1),sy=std::min(y*step,t.height-1);
        uint32_t x0=sx?sx-1:sx,x1=std::min(sx+1,t.width-1),y0=sy?sy-1:sy,y1=std::min(sy+1,t.height-1);
        auto n=render::norm({(height(x1,sy)-height(x0,sy))/(float(x1-x0)*t.dx),
            (height(sx,y1)-height(sx,y0))/(float(y1-y0)*t.dy),-1});
        vertices.push_back({{t.x0+sx*t.dx,t.y0+sy*t.dy,height(sx,sy)},{n.x,n.y,n.z},{0,0},{0,0,0,0},{1,0,0,0}});
    }
    std::vector<uint32_t> indices; indices.reserve(size_t(w-1)*(h-1)*6);
    for(uint32_t y=0;y+1<h;++y) for(uint32_t x=0;x+1<w;++x) {
        uint32_t a=y*w+x,b=a+1,c=a+w,d=c+1;
        indices.insert(indices.end(),{a,c,b,b,c,d});
    }
    bgfx::VertexLayout layout;
    layout.begin().add(bgfx::Attrib::Position,3,bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal,3,bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0,2,bgfx::AttribType::Float)
        .add(bgfx::Attrib::Indices,4,bgfx::AttribType::Uint8,false,true)
        .add(bgfx::Attrib::Weight,4,bgfx::AttribType::Float).end();
    if (layout.getStride()!=sizeof(Vertex)) return false;
    m.groundVB=bgfx::createVertexBuffer(bgfx::copy(vertices.data(),uint32_t(vertices.size()*sizeof(Vertex))),layout);
    m.groundIB=bgfx::createIndexBuffer(bgfx::copy(indices.data(),uint32_t(indices.size()*4)),BGFX_BUFFER_INDEX32);
    m.groundIndices=uint32_t(indices.size());
    return bgfx::isValid(m.groundVB)&&bgfx::isValid(m.groundIB);
}
} // namespace

bool has_map() { return bool(g.map); }
void set_map_layer(int layer,bool visible) {
    if (g.map && layer>=0 && layer<int(g.map->plan.layers.size())) g.map->plan.layers[layer]=visible;
}
void frame_map_layer(int layer) {
    if (!g.map) return;
    auto& m=*g.map;
    float lo[3]={1e30f,1e30f,1e30f},hi[3]={-1e30f,-1e30f,-1e30f};
    auto add=[&](const float p[3]) { for(int k=0;k<3;++k) {lo[k]=std::min(lo[k],p[k]);hi[k]=std::max(hi[k],p[k]);} };
    if (layer<0 && m.terrain) {
        const auto& t=*m.terrain;
        float a[]={t.x0,t.y0,t.minZ},b[]={t.x0+(t.width-1)*t.dx,t.y0+(t.height-1)*t.dy,t.maxZ}; add(a);add(b);
    } else for (const auto& p:m.plan.placements) if(layer<0||p.instance.layer==layer) add(p.instance.pos);
    if (lo[0]>hi[0]) return;
    float c[3];for(int k=0;k<3;++k)c[k]=(lo[k]+hi[k])*.5f;
    float span=std::max({hi[0]-lo[0],hi[1]-lo[1],hi[2]-lo[2],1000.f});
    m.eye[0]=c[0]; m.eye[1]=c[1]-span*.75f; m.eye[2]=c[2]-span*.65f;
    m.yaw=0; m.pitch=std::atan2(span*.65f,span*.75f); m.speed=std::clamp(span*.10f,500.f,10000.f);
    m.farPlane=std::clamp(span*5.f,20000.f,500000.f);
}
void map_move(float forward,float right,float up,float seconds) {
    if (!g.map) return;
    auto& m=*g.map; float d=m.speed*std::clamp(seconds,0.f,.1f);
    float sy=std::sin(m.yaw),cy=std::cos(m.yaw),cp=std::cos(m.pitch),sp=std::sin(m.pitch);
    m.eye[0]+=d*(forward*sy*cp+right*cy);
    m.eye[1]+=d*(forward*cy*cp-right*sy);
    m.eye[2]+=d*(forward*sp-up);
}

bool set_map(const Gw2Dat& dat,const MapScene& scene,std::string& error) {
    if(!g.inited) {error="bgfx is not initialised";return false;}
    auto tpl=castlemist::tpl::get_or_auto_load();
    if(!tpl) {error="Load the packfile template first";return false;}
    if(scene.nativePlacements.empty()&&!scene.terrain) {error="No map placements or terrain";return false;}
    destroyDraws(); clear_paper_doll_background();
    g.forceTwoSided=false;
    g.map=std::make_unique<NativeMap>(); auto& m=*g.map;
    m.work=std::make_shared<MapWork>(); m.work->path=dat.file_info.file_path; m.work->tpl=std::move(tpl);
    m.work->fileSize=dat.file_info.file_size; m.work->sequence=dat.mft_header.sequence;
    m.work->mftCrc=dat.metadata_checks.mft_crc_computed; m.work->directoryCrc=dat.metadata_checks.directory_crc32c_computed;
    m.terrain=scene.terrain; m.env=scene.env;
    for(const auto& p:scene.nativePlacements) m.plan.add(p);
    m.worlds.reserve(m.plan.placements.size());
    for(const auto& p:m.plan.placements) m.worlds.push_back(render::sceneWorld(p.instance.pos,p.instance.rot,p.instance.scale));
    frame_map_layer(-1);
    if (!buildMapGround(m,error) && !error.empty()) m.lastError=error;
    bgfx::setDebug(BGFX_DEBUG_TEXT);
    g.status="Native map: reconstructed terrain, streaming original model shaders";
    return true;
}

std::vector<std::wstring> character_races(Gw2Dat& dat) {
    g.catalog = extract::composite::catalog(dat);
    std::vector<std::wstring> names;
    for (auto& race : g.catalog->races) names.push_back(race.name);
    return names;
}

int character_race() { return g.race; }

CharacterMode character_mode() { return g.mode; }

bool set_character_mode(CharacterMode mode) {
    if (g.movement && mode != CharacterMode::Game) return false;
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
    detail::applySkin(atlas, part.skinRegions, g.skinColor, find_skin_infusion(g.skinInfusion));
    part.atlas[0] = uploadRgba(1024, 1024, true, kAssetSamplerFlags,
        [&](size_t level, int, int) { return level ? std::vector<uint8_t>{} : std::move(atlas); },
        part.atlas[0]);
}

// Component textures are padded sheets. Mesh UVs address a 1024-square
// composite. Copy the occupied rectangles without stretching the padding.
void buildAtlas(Gw2Dat& dat, Part& part, const detail::Component& piece, int race, bool glow) {
    if (piece.type == 5 && race >= 0 && race < int(g.catalog->races.size())) {
        const auto& scales = g.catalog->races[race].faceBones;
        if (auto it = scales.find(piece.token & 0x0fffffffffffffffULL); it != scales.end())
            part.faceBones = it->second;
    }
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

uint32_t skin_infusion() { return g.skinInfusion; }

void set_skin_infusion(uint32_t itemId) {
    if (g.skinInfusion == itemId || (itemId && !find_skin_infusion(itemId))) return;
    g.skinInfusion = itemId;
    for (auto& [slot, part] : g.parts) uploadSkin(*part);
}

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

// Use the successful draws for camera fitting and the separate CPU tracer to
// exclude missing shaders, distance proxies, invisible parts and effect cards.
static void collectTraceMesh(const Part& body, const std::vector<mdl::GeosetRaw>& sets,
                             pathtrace::Mesh& mesh) {
    std::unordered_set<size_t> visible;
    for (const auto& d : body.draws) {
        if (d.visible && !d.particles && !d.samplesScene && !d.samplesDepth &&
            (d.state & BGFX_STATE_WRITE_Z) && !(d.state & BGFX_STATE_BLEND_MASK) &&
            body.visibility.rest.shown(d.visBone))
            visible.insert(d.meshIndex);
    }
    for (const auto& gs : sets) {
        if (!visible.contains(gs.sourceIndex) || !(gs.fvf & GR_FVF_POSITION) ||
            gs.stride() < 12) continue;
        const auto position = [&](uint16_t index) {
            glm::vec3 p;
            std::memcpy(&p.x, gs.vertexBytes.data() + size_t(index) * gs.stride(), 12);
            return p;
        };
        const auto& indices = gs.indices;
        for (size_t i = 2; i < indices.size(); i += 3) {
            const auto a = indices[i-2], b = indices[i-1], c = indices[i];
            if (std::max({a, b, c}) < gs.vertexCount)
                mesh.push_back({position(a), position(b), position(c)});
        }
    }
}

static bool loadBase(Gw2Dat& dat, uint32_t mft_index, int race, std::string& error,
                     pathtrace::Mesh* traceMesh = nullptr, bool previewOverlays = true) {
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
    std::vector<uint8_t> modlBytes;
    try {
        modlBytes = decomp(dat, mft_index);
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
    g.rotTrim[1] = g.rotTrim[2] = 0;

    // Decode the embedded clips. `ptrSize` is per clip and must be passed
    // through: a 64-bit packfile's blob reads Duration out of the Name
    // pointer's high dword otherwise (see granny_anim.hpp). Keeping only the
    // valid ones matches ModelPreview's filter, which is what keeps clip
    // indices identical between this view and castlemist::render.
    //
    // Material, visibility and cloud animations also run on models with
    // no skeleton. Keep the same bank ordering as build_model_preview.
    auto body = std::make_unique<Part>();
    body->visibility.rest = model.restVisibility();
    mdl::resolveAnimImports(model, tpl, [&](uint32_t fileId) {
        const auto base = get_by_base_id(dat, fileId);
        return base && base <= dat.mft_data_list.size() ? decomp(dat, base - 1) : std::vector<uint8_t>{};
    });
    for (const auto& c : model.anim.clips) {
        auto clip = c.decode();
        if (!clip.valid) continue;
        g.clips.push_back(std::move(clip));
        body->visibility.clips.push_back(c.visibility);
        g.clipBank.push_back(c.bankFileId);
        g.clipContacts.push_back(c.contacts);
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
    const float headZ = head >= 0 && root >= 0 ? g.pose[head].pos[2] - g.pose[root].pos[2] : 0;
    g.rotTrim[0] = render::negative_z_up(lo[2], hi[2], headZ) ? 180.0f : 0.0f;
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
    } else if (race < 0 && head < 0 && hi[1]-lo[1] > 3 * std::max(hi[0]-lo[0], hi[2]-lo[2])) {
        // Long, narrow meshes along the viewing direction open end-on.
        g.rotTrim[2] = 90;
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
    if (race < 0 && !buildDraws(dat, tpl, model, geosets, g.skel, *body, error, nullptr, &modlBytes)) {
        g.status = error;
        return false;
    }
    if (traceMesh) collectTraceMesh(*body, geosets, *traceMesh);
    // Small UI overlays depend on a host surface and animated opacity.
    // Show the textured geometry when it is the entire standalone asset.
    if (previewOverlays && race < 0 && body->draws.size() == 1 && g.radius < 5 && g.clips.empty()) {
        auto& d = body->draws.front();
        const auto blend = BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
        if (!d.particles && !(d.state & BGFX_STATE_DEPTH_TEST_MASK) &&
            (d.state & BGFX_STATE_BLEND_MASK) == blend && bgfx::isValid(d.diffuse)) {
            std::string reason;
            d.inspectOverlay = g.preview.prepare(reason);
        }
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
    // Isolated props often have open bottoms, paper or leaf cards. Allow
    // inspection from underneath without double-blending shells and glass.
    g.forceTwoSided = race < 0 && root < 0 && g.clips.empty() && !g.body->skinned &&
        std::all_of(g.body->draws.begin(), g.body->draws.end(), [](const Draw& d) {
            return !d.particles && !d.samplesScene && !(d.state & BGFX_STATE_BLEND_MASK) &&
                   (d.state & BGFX_STATE_WRITE_Z);
        });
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
    if (!g.body->draws.empty() && g.body->draws.front().inspectOverlay)
        g.status += " (standalone overlay, opaque texture preview)";
    return true;
}

bool set_model(Gw2Dat& dat, uint32_t mft_index, std::string& error, ModelPreset preset) {
    if (preset == ModelPreset::Desktop) return loadBase(dat, mft_index, -1, error);
    pathtrace::Mesh mesh;
    if (!loadBase(dat, mft_index, -1, error, &mesh, false)) return false;
    reset_trace_view(mesh);
    // The web viewport keeps the same aspect ratio at every resolution.
    // Remember the fitted camera without retaining any CPU triangles.
    std::copy_n(g.rot, 16, g.fittedRotation);
    g.fittedDistance = g.distMul;
    return true;
}

bool set_trace_model(Gw2Dat& dat, uint32_t mft_index, pathtrace::Mesh& mesh, std::string& error) {
    mesh.clear();
    if (!loadBase(dat, mft_index, -1, error, &mesh)) return false;
    reset_trace_view(mesh);
    return true;
}

void reset_trace_view(const pathtrace::Mesh& mesh) {
    reset_view();
    RECT rect{};
    if (mesh.empty() || !GetClientRect(g.hwnd, &rect) || !rect.right || !rect.bottom) return;
    float proj[16];
    bx::mtxProj(proj, kVerticalFov, float(rect.right) / rect.bottom, .02f, 9.f, false);
    // The standard trackball pivots about g.centre. Solve the perspective
    // divide for the smallest distance that keeps all vertices inside 84%
    // of each screen dimension. Leave room for effects beyond the solid mesh.
    auto fit = [&] {
        float distance = 0, depth = 0, span = 0;
        auto point = [&](const glm::vec3& vertex) {
            const auto p = bx::mul(bx::Vec3(vertex.x, vertex.y, vertex.z), g.world);
            const float x = std::abs(p.x - g.centre[0]), y = std::abs(p.y - g.centre[1]);
            const float z = p.z - g.centre[2];
            depth = std::max(depth, std::abs(z));
            span = std::max({span, x, y});
            distance = std::max(distance, std::max(x * proj[0], y * proj[5]) / .84f - z);
        };
        for (const auto& t : mesh) { point(t.a); point(t.b); point(t.c); }
        if (std::isfinite(distance)) g.distMul = std::clamp(distance / g.radius, 1.6f, 20.f);
        return depth > 1.5f * span;
    };
    if (fit()) {
        orbit(1.15f, .12f);
        fit();
    }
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

namespace {
template<class Visit> void visitFace(Visit visit) {
    if (g.body) visit(*g.body);
    for (auto& [slot, part] : g.parts)
        if (slot == Slot::Face || slot == Slot::Ears) visit(*part);
}

void applyFace() {
    g.faceFactors.clear();
    visitFace([](Part& part) {
        for (auto& d : part.draws) {
            if (!d.morph) continue;
            auto vertices = d.morph->evaluate(g.faceWeights);
            bgfx::update(d.editable, 0, bgfx::copy(vertices.data(), uint32_t(vertices.size())));
        }
        for (const auto& param : part.faceBones) {
            auto it = g.regionWeights.find(param.region);
            if (it == g.regionWeights.end()) continue;
            for (size_t i = 0; i < g.skel.bones.size(); ++i) {
                if (mdl::tokenizeBoneName(g.skel.bones[i].name) != param.bone) continue;
                g.faceFactors.resize(g.skel.bones.size());
                detail::adjustBone(g.faceFactors[i], param, it->second);
            }
        }
    });
}
} // namespace

std::vector<FaceControl> face_controls() {
    std::map<std::pair<bool,uint64_t>,float> available;
    auto add = [&](uint64_t token, bool bone) {
        const auto& weights = bone ? g.regionWeights : g.faceWeights;
        auto it = weights.find(token);
        available[{bone,token}] = it == weights.end() ? 0.f : it->second;
    };
    visitFace([&](const Part& part) {
        for (const auto& d : part.draws)
            if (d.morph) for (const auto& t : d.morph->targets) add(t.token, false);
        for (const auto& p : part.faceBones)
            if (std::any_of(g.skel.bones.begin(), g.skel.bones.end(), [&](const auto& b) {
                    return mdl::tokenizeBoneName(b.name) == p.bone;
                })) add(p.region, true);
    });
    std::vector<FaceControl> result;
    for (auto [key,value] : available) result.push_back({key.second, key.first, value});
    return result;
}

void set_face_control(uint64_t token, bool bone, float value) {
    if (!std::isfinite(value)) return;
    auto& weights = bone ? g.regionWeights : g.faceWeights;
    if (std::abs(value) < 1e-6f) weights.erase(token);
    else weights[token] = std::clamp(value, -1.f, bone ? 1.f : 1.25f);
    applyFace();
}

void reset_face() {
    g.faceWeights.clear();
    g.regionWeights.clear();
    applyFace();
}

void frame_face(bool closeUp) {
    if (!g.inited || !g.body || g.map) return;
    if (closeUp && !g.originalRadius) {
        auto it = g.parts.find(Slot::Face);
        const auto& part = it == g.parts.end() ? *g.body : *it->second;
        if (part.faceRadius <= 0) return;
        std::copy_n(g.centreModel, 3, g.originalCentre);
        g.originalRadius = g.radius;
        std::copy_n(part.faceCentre, 3, g.centreModel);
        g.radius = part.faceRadius * 1.35f;
    } else if (!closeUp && g.originalRadius) {
        std::copy_n(g.originalCentre, 3, g.centreModel);
        g.radius = g.originalRadius;
        g.originalRadius = 0;
    } else return;
    buildBase();
    reset_view();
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
        const bool hair = slot == Slot::Hair;
        const bool cape = slot == Slot::Back && detail::find_bone(part->bones, "bone:COGCape") >= 0;
        auto clothPieces = detail::appendCloth(model,geosets,hair ? "Head" : cape ? "COGCape" : "COG",
                                               !hair && !cape);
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
                auto clip = c.decode();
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
        const bool facial = slot == Slot::Face || slot == Slot::Ears;
        if (!buildDraws(dat, *tpl, model, geosets, rig, *part, error, nullptr, facial ? &bytes : nullptr,
                        {},clothPieces))
            return false;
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
    if (slot == Slot::Face || slot == Slot::Ears) {
        if (newFace) reset_face();
        else applyFace();
    }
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
        if (slot == Slot::Face) reset_face();
        if (slot == Slot::Ears) applyFace();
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

#include "detail/movement_scene.inl"

namespace {
const mdl::Visibility& activeVisibility(const Part& part) {
    return part.visibility.select(&part == g.body.get() ? g.clipIndex : part.ownClip);
}

void advanceParticles(Part& part, float dt, float clipTime) {
    if (part.effects.clouds.empty()) return;
    if (!render::show_effects()) {
        part.effects.particles.clear();
        return;
    }
    part.effects.setPose(part.ownPose() ? part.pose : g.pose);
    const bool idle = &part == g.body.get() ? g.clipIndex < 0 : !part.ownAnimation();
    part.effects.advance(dt, g.radius, activeVisibility(part), clipTime, idle);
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
        auto center = bx::mul(bx::Vec3(q.center.x, q.center.y, q.center.z), world);
        float c = std::cos(q.rotation), s = std::sin(q.rotation);
        auto corner = [&](float x, float y, float u, float v) {
            Vertex vertex{center.x + c*x - s*y, center.y + s*x + c*y, center.z, 0, 0, -1,
                          q.rgba[0], q.rgba[1], q.rgba[2], q.rgba[3], u, v,
                          u + (q.nextU - q.u0), v + (q.nextV - q.v0), q.blend, 0, 0, 0};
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
// Refraction and soft particles read opaque colour and depth before any
// translucent surfaces are drawn. Both attachments follow backbuffer resizes.
bool prepareOpaqueScene() {
    if (!bgfx::isValid(g.opaqueScene)) {
        const bgfx::TextureHandle targets[] = {
            bgfx::createTexture2D(bgfx::BackbufferRatio::Equal, false, 1,
                                  bgfx::TextureFormat::BGRA8, BGFX_TEXTURE_RT),
            bgfx::createTexture2D(bgfx::BackbufferRatio::Equal, false, 1,
                                  bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT | BGFX_SAMPLER_POINT)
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
    if (!g.movement) g.paperDollBackground.draw(kOpaqueView);
    return true;
}

// Slot 12 uses (clipZ + viewport width) / viewport height, which can exceed
// one. Keep the one-pixel far plane as a fallback if the pass is unavailable.
bool encodeSceneDepth(float nearZ, float farZ) {
    if (!g.depthPass.prepare(true)) return false;
    if (!bgfx::isValid(g.sceneDepth)) {
        g.sceneDepth = bgfx::createFrameBuffer(bgfx::BackbufferRatio::Equal, bgfx::TextureFormat::R32F,
                                               BGFX_TEXTURE_RT | BGFX_SAMPLER_POINT);
        if (!bgfx::isValid(g.sceneDepth)) return false;
    }
    bgfx::setViewFrameBuffer(kDepthView, g.sceneDepth);
    bgfx::setViewRect(kDepthView, 0, 0, uint16_t(g.width), uint16_t(g.height));
    const float params[4] = {nearZ, farZ, float(g.width), float(g.height)};
    bgfx::setUniform(g.depthPass.projection, params);
    g.depthPass.submit(kDepthView, bgfx::getTexture(g.opaqueScene, 1));
    return true;
}
} // namespace

static void renderFrame(pathtrace::Frame* capture, float seconds = -1) {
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
    if (!g.map && !g.movement) g.paperDollBackground.draw(kPreviewView);
    if (g.map) pumpMap(*g.map);

    if (!g.map && g.ordered.empty()) { g.trace.reset(); finishFrame(); return; }

    const float width = float(g.width), height = float(g.height);
    // The screen-space UVs refer to this render viewport.
    const float screenDims[4] = {1.0f / width, 1.0f / height, width, height};
    const auto now = GetTickCount64();
    float dt = g.lastEffectTick ? std::min(0.1f, float(now - g.lastEffectTick) * 0.001f)
                                 * render::animation_speed() : 0;
    g.lastEffectTick = now;
    if (seconds >= 0) {
        // Requests can be delayed or repeated. A paused orbit must not advance
        // shader time, and a seek must not simulate minutes of particle steps.
        if (seconds < g.effectTime && g.body) g.body->effects.restart();
        dt = std::clamp(seconds - float(g.effectTime), 0.f, .1f);
        g.effectTime = g.animTime = seconds;
    } else {
        g.effectTime += dt;
    }
    const float time = static_cast<float>(g.effectTime);
    trace(" frame viewport %dx%d time %.3f\n", g.width, g.height, time);

    // The camera does not move: it sits back along -Z with a plain +Y up, and
    // the trackball turns the model instead (see State::rot). That is what
    // castlemist::render does, and it is why the up vector can be a constant --
    // there is no pole for it to flip across.
    const float camDist = g.radius * g.distMul;
    float eye[3] = {g.centre[0], g.centre[1], g.centre[2] - camDist};
    float at[3]={g.centre[0],g.centre[1],g.centre[2]},up[3]={0,1,0};
    if (g.movement) movementCamera(eye,at);
    if (g.map) {
        const auto& m=*g.map; std::copy_n(m.eye,3,eye);
        const float cp=std::cos(m.pitch);
        at[0]=eye[0]+std::sin(m.yaw)*cp*100.f;
        at[1]=eye[1]+std::cos(m.yaw)*cp*100.f;
        at[2]=eye[2]+std::sin(m.pitch)*100.f;
        up[1]=0;up[2]=-1;
    }
    float view[16], proj[16], viewProj[16];
    bx::mtxLookAt(view, bx::Vec3(eye[0], eye[1], eye[2]),
                  bx::Vec3(at[0],at[1],at[2]), bx::Vec3(up[0], up[1], up[2]));
    // Near/far bracketed to the model so the depth buffer keeps its precision.
    // Generous on the far side: the trackball can swing a long model's far end
    // well past the centre, and clipping it looks like geometry going missing.
    const float zn = g.movement ? 1.f : g.map ? 10.f : std::max(camDist - g.radius * 2.0f, g.radius * 0.02f);
    const float zf = g.movement ? 7000.f : g.map ? g.map->farPlane : camDist + g.radius * 6.0f;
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
    bx::mtxProj(proj, kVerticalFov, aspect, zn, zf, bgfx::getCaps()->homogeneousDepth);
    bx::mtxMul(viewProj, view, proj);
    if (capture) {
        float modelView[16];
        bx::mtxMul(modelView, g.world, view);
        capture->modelToView = glm::make_mat4(modelView) / g.radius;
        capture->modelToView[3][3] = 1;
        capture->scaleX = proj[0];
        capture->scaleY = proj[5];
        capture->nearZ = zn / g.radius;
        capture->farZ = zf / g.radius;
        capture->width = g.width;
        capture->height = g.height;
    }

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
    const bool active = g.clipIndex >= 0 && g.clipIndex < int(g.clips.size());
    const bool posed = active && !g.poseBones.empty();
    float clipTime = 0;
    if (active) {
        const castlemist::granny::Anim& clip = g.clips[g.clipIndex];
        if (g.playing && seconds < 0) {
            if (g.lastTickMs != 0 && now > g.lastTickMs)
                g.animTime += float(now - g.lastTickMs) * 0.001f * render::animation_speed();
            g.lastTickMs = now;
        }
        // Wrap rather than clamp, so a clip loops instead of freezing on its
        // last key. granny_anim.hpp's sampler replicates boundary knots and does
        // not loop by itself -- that is a playback decision, not a curve one.
        clipTime = mdl::clip_time(g.animTime, clip.duration);
        if (posed) granny::composePose(g.poseBones, &clip, clipTime, g.pose, &g.trackByName, &g.faceFactors,
                                       g.movement ? &g.movement->blend : nullptr,
                                       g.movement ? &g.movement->side : nullptr);
        if (g.body) g.body->effects.frame.update(&clip, clipTime);
    } else if (g.body) {
        g.body->effects.frame.update(nullptr, 0);
    }

    if (!posed && (!g.parts.empty() || g.hasParticles || !g.faceFactors.empty()))
        granny::composePose(g.poseBones, nullptr, 0, g.pose, nullptr, &g.faceFactors);
    for (auto& [slot, p] : g.parts) {
        if (p->socket < 0) continue;
        float socket[16], inverseGrip[16];
        const float* grip = p->grip < 0 ? nullptr : p->bones[p->grip].invWorld;
        if (p->clip.valid) {
            // The held item's visibility keys and skeleton use its own clip duration.
            const float t = mdl::clip_time(posed ? g.animTime : time, p->clip.duration);
            p->effects.frame.update(&p->clip, t);
            p->clipTime = t;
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

    // Advance once per scene frame, before any depth/color pass can reuse
    // the same buffer. A paused portrait must see its original vertices.
    for (auto [part,draw] : g.ordered) {
        auto* cloth = draw->cloth.get();
        if (!cloth) continue;
        if (!g.movement) {
            if (cloth->active) {
                bgfx::update(draw->editable,0,bgfx::copy(cloth->rest.data(),uint32_t(cloth->rest.size())));
                cloth->active = false;
            }
            continue;
        }
        if (g.movement->clothTime <= 0 && cloth->active && !cloth->reset) continue;
        const bool own = part->ownPose();
        const auto& pose = own ? part->pose : g.pose;
        const auto& bones = own ? part->bones : part->skinBinds.empty() ? g.poseBones : part->skinBinds;
        for (size_t i=0; i<draw->boneSlots.size(); ++i) {
            int b = draw->boneSlots[i];
            if (b >= 0 && b < int(pose.size()) && b < int(bones.size()))
                granny::skinMatrix(bones[b],pose[b],glm::value_ptr(cloth->palette[i]));
        }
        cloth->update(g.movement->clothTime,glm::make_mat4(own ? part->world : g.world),
                      g.movement->player.submerged());
        bgfx::update(draw->editable,0,bgfx::copy(cloth->vertices.data(),uint32_t(cloth->rest.size())));
    }
    if (g.movement) g.movement->clothTime = 0;
    if (g.hasParticles) {
        if (g.body) advanceParticles(*g.body, dt, clipTime);
        for (auto& [slot, part] : g.parts) advanceParticles(*part, dt, part->clipTime);
        if (g.movement) for (auto& [type, actor] : g.movement->actors)
            advanceParticles(actor->part, dt, actor->part.clipTime);
    }
    const bool inspect = !g.map && g.mode <= CharacterMode::Wireframe;
    const auto visible = [&](Part* part, const Draw& d) {
        if (!d.visible) return false;
        if (d.particles) return render::show_effects() && !part->effects.particles.empty();
        return part->overrides.shown(uint32_t(d.meshIndex), d.visBone, activeVisibility(*part),
                                     part == g.body.get() ? clipTime : part->clipTime);
    };
    bool needsColor = false, needsDepth = false;
    if (!g.map && !inspect) for (const auto& [part, draw] : g.ordered) {
        if (!(draw->samplesScene || draw->samplesDepth) || !visible(part, *draw)) continue;
        needsColor |= draw->samplesScene;
        needsDepth |= draw->samplesDepth;
    }
    const bool captureScene = (needsColor || needsDepth) && prepareOpaqueScene();
    const bool captureDepth = captureScene && needsDepth && encodeSceneDepth(zn, zf);
    auto drawMeadow = [&](bgfx::ViewId target, bool water) {
        auto& scene = *g.movement;
        scene.meadow.draw(target,g.preview,viewProjT,scene.player,time,eye[1],
                          scene.actors.contains(Companion::Mini),water);
    };
    if (g.movement) {
        auto& scene = *g.movement;
        if (scene.terrain)
            scene.meadow.shadows(scene.terrain->atlas[1],scene.player,scene.actors.contains(Companion::Mini));
        drawMeadow(kPreviewView,false);
        if (captureScene) drawMeadow(kOpaqueView,false);
    }
    if (needsDepth) trace(" slot 12 %s\n", captureDepth ? "opaque scene depth" : "far plane fallback");
    // Keep the existing Game 1:1 draw path for both renderers. For a scene,
    // each submission carries its own transform and a distance-selected LOD.
    struct Submission { Part* part; Draw* draw; const float* world; float distance; float radius; };
    std::vector<Submission> submissions;
    if (g.map) {
        auto& m=*g.map;
        m.visible=m.draws=0;
        if (m.plan.layers[1] && bgfx::isValid(m.groundVB) && bgfx::isValid(m.groundIB)) {
            auto& preview=g.preview;
            float identity[16]; bx::mtxIdentity(identity);
            const float settings[4]={0,0,0,1};
            bgfx::setUniform(preview.bones,identity,1);
            bgfx::setUniform(preview.transform,viewProjT);
            bgfx::setUniform(preview.settings,settings);
            bgfx::setTexture(0,preview.albedo,g.texWhite);
            bgfx::setTexture(1,preview.normal,g.texWhite);
            bgfx::setVertexBuffer(0,m.groundVB);
            bgfx::setIndexBuffer(m.groundIB,0,m.groundIndices);
            bgfx::setState(BGFX_STATE_WRITE_RGB|BGFX_STATE_WRITE_A|BGFX_STATE_WRITE_Z|BGFX_STATE_DEPTH_TEST_LEQUAL);
            bgfx::submit(kPreviewView,preview.program);
        }
        render::Mat4 vp; std::copy_n(viewProj,16,vp.m);
        float planes[6][4]; render::frustum_planes(vp,planes);
        for (size_t n=0;n<m.plan.placements.size();++n) {
            const auto& p=m.plan.placements[n];
            if (!m.plan.layers[p.instance.layer]) continue;
            const auto it=m.models.find(p.fileId);
            if (it==m.models.end()) continue;
            const auto& bounds=m.bounds.at(p.fileId);
            const auto centre=render::transformPoint(bounds.centre,m.worlds[n]);
            const float radius=bounds.radius*std::abs(p.instance.scale);
            const auto delta=render::sub(centre,{eye[0],eye[1],eye[2]});
            const float distance=std::sqrt(render::dot(delta,delta));
            if (!std::isfinite(radius) || !std::isfinite(distance) || distance-radius>zf) continue;
            bool outside=false;
            for(const auto& pl:planes) if(pl[0]*centre.x+pl[1]*centre.y+pl[2]*centre.z+pl[3]<-radius) {outside=true;break;}
            if (outside || (distance>radius && radius/distance*height<.7f)) continue;
            ++m.visible;
            for (auto& d:it->second->draws)
                if (!d.particles && !d.samplesScene)
                    submissions.push_back({it->second.get(),&d,m.worlds[n].m,distance,radius});
        }
        const size_t limit=std::min<size_t>(detail::mapDrawLimit,bgfx::getCaps()->limits.maxDrawCalls>32?bgfx::getCaps()->limits.maxDrawCalls-32:0);
        if (submissions.size()>limit) {
            std::partial_sort(submissions.begin(),submissions.begin()+limit,submissions.end(),[](auto& a,auto& b){return a.distance<b.distance;});
            submissions.resize(limit);
        }
        std::stable_sort(submissions.begin(),submissions.end(),[](const auto& a,const auto& b) {
            const bool blendA=(a.draw->state&BGFX_STATE_BLEND_MASK)!=0,blendB=(b.draw->state&BGFX_STATE_BLEND_MASK)!=0;
            if(blendA!=blendB) return !blendA;
            if(blendA && a.distance!=b.distance) return a.distance>b.distance;
            if(a.draw->sortLayer!=b.draw->sortLayer) return a.draw->sortLayer<b.draw->sortLayer;
            return a.draw->sortOrder<b.draw->sortOrder;
        });
    } else {
        submissions.reserve(g.ordered.size());
        const auto helmet = g.parts.find(Slot::Head);
        for (const auto& [part,draw]:g.ordered) {
            // Close-up temporarily hides headgear without changing equipment or dyes.
            if (g.originalRadius && helmet != g.parts.end() && part == helmet->second.get()) continue;
            submissions.push_back({part,draw,nullptr,0,1});
        }
    }
    std::vector<float> palette;
    for (const auto& submission : submissions) {
        auto* part=submission.part; auto* draw=submission.draw;
        const Draw& d = *draw;
        if (!visible(part, d) || (d.samplesScene && !captureScene)) continue;
        if (d.particles && (g.mode == CharacterMode::Plain || g.mode == CharacterMode::Wireframe)) continue;
        const bool attached = part->ownPose();
        const float* world = submission.world ? submission.world : attached ? part->world : g.world;
        const auto& pose = attached ? part->pose : g.pose;
        const auto& bones = attached ? part->bones :
                            part->skinBinds.empty() ? g.poseBones : part->skinBinds;
        const bool animated = !g.map && (attached ? part->ownAnimation() :
            posed || !part->skinBinds.empty() || !g.faceFactors.empty());
        auto surfaceMatrix = [&](int bone, float out[16]) {
            if ((d.cloth && d.cloth->active) || !animated || bone < 0 || bone >= int(pose.size())) {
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
        if ((inspect || d.inspectOverlay) && !d.particles) {
            auto& preview = g.preview;
            uploadPalette(preview.bones, 255);
            const bool normal = bgfx::isValid(d.normal) && d.normal.idx != g.texWhite.idx;
            const float settings[] = {float(d.skinned), float(d.packedNormal), float(normal),
                                      d.inspectOverlay ? 0.f : float(g.mode)};
            bgfx::setUniform(preview.settings, settings);
            bgfx::setUniform(preview.transform, viewProjT);
            bgfx::setTexture(0, preview.albedo, bgfx::isValid(d.diffuse) ? d.diffuse : g.texWhite);
            bgfx::setTexture(1, preview.normal, normal ? d.normal : g.texWhite);
            d.bindVertices();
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
                if (!bgfx::isValid(h)) continue;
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
                if (u.type() == 2 && u.num <= 1) {
                    auto value = part->effects.frame.uniform(d.target, u.constantToken, u.name, time);
                    if (value) {
                        setVec4(value->data(), "animated");
                        continue;
                    }
                }
                const auto mc = d.matConsts.find(u.constantToken);
                if (u.type() == 2 && u.num <= 1 && mc != d.matConsts.end() && mc->second) {
                    setVec4(mc->second->v, "material");
                    continue;
                }
                auto eg = kEngineUniforms.find(u.name);
                if (eg != kEngineUniforms.end()) {
                    Vec4 value = eg->second;
                    if (g.movement && part==g.movement->terrain.get()) {
                        // The archive VS applies exponential fog in view
                        // distance. Match the sky on both sides of the lake.
                        const float depth = detail::Meadow::smooth(-eye[1]/24.f);
                        if (u.name=="FogColorFar")
                            value = {{.80f-.74f*depth,.86f-.50f*depth,.82f-.38f*depth,1}};
                        else if (u.name=="FogParam0") {
                            // Leave enough visibility to judge descent against
                            // the lake bed from the mounted chase camera.
                            const float k = .00155f+.0016f*depth;
                            value = {{k,-k*(410.f-365.f*depth),0,0}};
                        }
                    }
                    // Shader uses the material programs with a neutral preview
                    // light. Game 1:1 keeps the measured paper-doll rig.
                    // A standalone prop has no character backlight or its
                    // shadow buffer. Keep the authored blint gain intact.
                    if (g.race < 0 && u.name == "BacklightColor") value = {};
                    if (g.map && g.map->env.present) {
                        const auto& env=g.map->env;
                        if(u.name=="shSun" || u.name=="shSunData") {
                            for(int k=0;k<3;++k)value.v[k]=env.sunDir[k];
                        } else if(u.name=="shSunColor") {
                            for(int k=0;k<3;++k)value.v[k]=env.sunColor[k]*env.sunIntensity;
                        }
                    }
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
            if (captureDepth && d.samplesDepth && binding.slot == 12)
                texture = bgfx::getTexture(g.sceneDepth);
            bgfx::setTexture(binding.slot, binding.sampler, texture, binding.flags);
        }

        if (!d.particles) {
            d.bindVertices();
            auto ib=d.ib; uint32_t count=d.indexCount;
            if(g.map && !d.lods.empty()) {
                const float pixels=submission.radius/std::max(1.f,submission.distance)*height;
                size_t lod=pixels<12.f?d.lods.size():pixels<48.f?std::min<size_t>(2,d.lods.size()):pixels<120.f?1:0;
                if(lod) {ib=d.lods[lod-1].first;count=d.lods[lod-1].second;}
            }
            bgfx::setIndexBuffer(ib,0,count);
        }
        bgfx::setState(state);
        // Reuse the complete draw, including its bone palette, in both views.
        if (captureScene && !d.samplesScene && !d.samplesDepth && !d.particles &&
            !(state & BGFX_STATE_BLEND_MASK))
            bgfx::submit(kOpaqueView, d.program, 0, BGFX_DISCARD_NONE);
        bgfx::submit(kPreviewView, d.program, 0, BGFX_DISCARD_ALL);
        if(g.map) ++g.map->draws;
    }
    if (g.movement) {
        const auto& p = g.movement->player;
        if (p.gliding || p.skill) {
            bx::Vec3 anchor(p.x,p.y+p.height*.7f,p.z);
            const int back = detail::find_bone(g.poseBones,"actionpoint:CHolsterBack");
            if (back >= 0 && back < int(g.pose.size())) {
                const auto& a = g.pose[back].pos;
                anchor = bx::mul(bx::Vec3(a[0],a[1],a[2]),g.world);
            }
            g.movement->meadow.drawAction(kPreviewView,g.preview,viewProjT,p,anchor,time);
        }
        drawMeadow(kPreviewView,true);
    }
    if(g.map) {
        auto& m=*g.map;
        const size_t ready=m.models.size();
        size_t placed=0,pending=0;
        for(const auto& [id,j]:m.plan.jobs) {
            if(j.status==detail::NativeMapJob::Status::Ready) placed+=j.placements.size();
            if(j.status==detail::NativeMapJob::Status::Pending) ++pending;
        }
        char message[384];
        std::snprintf(message,sizeof(message),"Native map | models %zu/%zu | placements %zu/%zu | loading %u | last %u | failed %zu | budget skips %zu | missing texture bindings %zu",
            ready,m.plan.jobs.size(),placed,m.plan.placements.size(),m.loading,m.lastFile,m.failedModels,m.budgetModels,m.textureMisses);
        g.status=message;
        bgfx::dbgTextClear();
        bgfx::dbgTextPrintf(1,1,0x0f,"Native map: game prop shaders / reconstructed ground");
        bgfx::dbgTextPrintf(1,2,0x0f,"Models %zu/%zu | placements %zu/%zu | pending %zu",ready,m.plan.jobs.size(),placed,m.plan.placements.size(),pending);
        bgfx::dbgTextPrintf(1,3,0x0f,"Loading File ID %u | last %u | failed %zu | budget skips %zu",m.loading,m.lastFile,m.failedModels,m.budgetModels);
        bgfx::dbgTextPrintf(1,4,0x0f,"GPU cache: %zu textures (~%zu MiB), %zu programs, ~%zu MiB geometry",m.textures.size(),m.textureBytes/(1024*1024),m.programs.size(),m.geometryBytes/(1024*1024));
        bgfx::dbgTextPrintf(1,5,0x0f,"Visible %zu | submitted %zu draws | skipped meshes %zu | missing texture bindings %zu",m.visible,m.draws,m.skippedMeshes,m.textureMisses);
        bgfx::dbgTextPrintf(1,6,0x0f,"%.0f %.0f %.0f | WASD Q/E fly, drag look, wheel speed %.0f",eye[0],eye[1],eye[2],m.speed);
        if(m.budgetHit) bgfx::dbgTextPrintf(1,7,0x0e,"Resource budget reached: some assets reduced or omitted");
        if(!m.lastError.empty()) bgfx::dbgTextPrintf(1,8,0x0c,"Last error: %.90s",m.lastError.c_str());
    }
    finishFrame();
    g.trace.reset();
}

void render() { renderFrame(nullptr); }
void render_at(float seconds) { renderFrame(nullptr, seconds); }

bool capture_trace_frame(pathtrace::Frame& frame) {
    if (!has_model() || g.map || g.movement || g.race >= 0 || g.clipIndex >= 0) return false;
    render(); // Flush any pending swapchain resize before requesting readback.
    request_frame();
    renderFrame(&frame);
    if (g_callback.pixels.empty() ||
        g_callback.pixels.size() != size_t(frame.width) * frame.height) return false;
    frame.bgra = std::move(g_callback.pixels);
    return true;
}

} // namespace castlemist::gw2bgfxview

#endif // CASTLEMIST_HAVE_BGFX
