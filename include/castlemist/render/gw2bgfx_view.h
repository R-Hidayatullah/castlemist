#ifndef CASTLEMIST_GW2BGFX_VIEW_H
#define CASTLEMIST_GW2BGFX_VIEW_H

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

#include "castlemist/native/gw2dat.h"
#include "castlemist/native/model_visibility.h"
#include "castlemist/extract/dye.h"

/// @file
/// @brief The "Game 1:1" surface -- a second, independent 3D view that draws a
///        model with Guild Wars 2's own shaders through the bgfx the client
///        itself vendors.
///
/// This does not replace castlemist::render. That renderer stays exactly as it
/// was: its own Direct3D 11 device, the map scene, instancing, picking, the
/// gizmo, particles, cloth, the skeleton, LOD selection and its GameShader mode.
/// This surface is a reference view to hold beside it -- same model, drawn the
/// way the client would draw it, so the two can be compared directly.
///
/// It owns a separate bgfx device on its own child window. bgfx is a process
/// singleton, so it is initialised once, lazily, the first time the view is
/// opened, and torn down at shutdown.
///
/// The model is loaded straight out of the archive by MFT index rather than
/// from an already-built ModelPreview, deliberately: the whole point of the view
/// is that nothing between the .dat and the draw call has been reinterpreted.
struct MapScene;

namespace castlemist::gw2bgfxview {

/// @brief Whether this build has the bgfx surface compiled in.
///
/// False when the tree was configured without external/bgfx. Callers should
/// hide the mode rather than fail: every other entry point below is safe to
/// call regardless and does nothing when this is false.
bool available();

/// @brief Creates the bgfx device against @p target_window. Idempotent.
/// @return false if bgfx could not initialise; last_error() says why.
bool initialize(HWND target_window);

void shutdown();

/// @brief Call from the surface window's WM_SIZE handler.
void on_resize(int width, int height);

/// Optional opaque, top-down RGBA8 background shared with the Hero UI.
bool set_paper_doll_background(unsigned width, unsigned height, const std::vector<uint8_t>& rgba);
void clear_paper_doll_background();

/// Reframe the portrait without changing the archive viewer's reset preset.
void reset_paper_doll_view();
/// Queue a new swapchain frame after a host/window transition.
void refresh_paper_doll_surface();

/// FittedArchive frames the opaque geometry and keeps the original shader
/// even for standalone UI overlays that the desktop previews as textures.
enum class ModelPreset { Desktop, FittedArchive };

/// @brief Loads and frames one model.
/// @param mft_index Index into @p dat 's MFT list -- i.e. `baseId - 1`.
/// @return false and fills @p error if the entry is not a usable model.
bool set_model(Gw2Dat& dat, uint32_t mft_index, std::string& error,
               ModelPreset preset = ModelPreset::Desktop);

/// Experimental progressive map view. Native prop shaders, reconstructed ground.
bool set_map(const Gw2Dat& dat, const MapScene& scene, std::string& error);
bool has_map();
void set_map_layer(int layer, bool visible);
void frame_map_layer(int layer);
void map_move(float forward, float right, float up, float seconds);

void clear_model();
bool has_model();

// Keep one camera, rig and set of equipment across all character previews.
enum class CharacterMode { Full, Plain, Wireframe, Shader, Game };
CharacterMode character_mode();
bool set_character_mode(CharacterMode mode);

/// Equipment is scoped to the current base model. Archive IDs are file IDs,
/// not one-based base IDs or public skin IDs.
enum class Slot {
    MainHand, OffHand, Shield, Back, Head, Hair, Face, Shoulders, Chest,
    Gloves, Legs, Boots, Outfit, Ears, Count
};

inline Slot componentSlot(unsigned type) {
    switch (type) {
    case 5: return Slot::Face;
    case 6: return Slot::Hair;
    case 7: return Slot::Ears;
    case 8: return Slot::Boots;
    case 9: return Slot::Chest;
    case 10: return Slot::Gloves;
    case 11: case 13: return Slot::Head;
    case 12: return Slot::Legs;
    case 14: return Slot::Shoulders;
    default: return Slot::Count;
    }
}

struct Equipment {
    uint32_t fileId = 0;
    // Empty uses the slot convention. A bone name explicitly selects a
    // rigid attachment, even for a normally skinned slot.
    std::string socket;
    std::string grip;
    uint32_t baseAtlas = 0, normalAtlas = 0;
    COLORREF color = CLR_INVALID; // original RGB when unset
    uint32_t skinId = 0;
    db::DyeIds apiDyes{};
    extract::DyeColors dyes = extract::original_colors;
};

struct WardrobeEntry {
    uint32_t fileId;
    std::string name;
};
std::vector<std::wstring> character_races(Gw2Dat& dat);
std::vector<WardrobeEntry> wardrobe(int race, Slot slot);
uint32_t wardrobe_variant(uint32_t fileId);
int character_race();
bool create_character(Gw2Dat& dat, int race, std::string& error);

/// Offline preview. Axes are relative to the character's heading. Steer
/// aligns it to the camera, while freeLook keeps an independent orbit.
struct MovementInput {
    float forward = 0, right = 0;
    bool walk = false, jump = false, dive = false, sprint = false;
    float turn = 0;
    bool steer = false, freeLook = false, dodge = false, combat = false;
    bool glide = false;
    int skill = 0; // One-shot request, 1..3.
};
enum class MountKind { Generic, Raptor, Springer, Skimmer, Jackal, Griffon, Beetle, Warclaw, Skyscale, Turtle };
enum class MovementCue { Quiet, Step, Paw, Jump, Land, Splash, Stroke, Flap, Glide, Dash, Strike, Slide };
enum class Companion { Mount, Mini, Chair, Prop };
bool begin_movement(Gw2Dat& dat, std::string& error);
void end_movement();
bool movement_active();
struct MovementStatus {
    int sideClip = -1;
    int endurance = 100;
    bool gameTerrain = false;
    MountKind mount = MountKind::Generic;
    MovementCue cue = MovementCue::Quiet;
    std::string mountClip;
    int charge = 0, lift = 100, depth = 0;
    bool gliding = false, airborne = false;
};
MovementStatus movement_status();
void move_character(MovementInput input, float seconds);
void reset_movement();
/// Zero removes the model. A failed replacement leaves the current one intact.
bool set_companion(Gw2Dat& dat, Companion type, uint32_t fileId, std::string& error,
                   uint32_t defaultSkin = 0);
uint32_t companion_file(Companion type);
/// Accepts a decoded clip index, or -1 to return to idle.
bool movement_emote(int clip);
enum class SkillKind { None, Attack, Cast, Water };
SkillKind skill_kind(int clip);
/// Play an attack or cast once at its authored duration on foot.
bool movement_skill(int clip);
bool uses_shader_time();

/// Replaces one slot only after its model, rig and draws are usable.
bool equip(Gw2Dat& dat, Slot slot, const Equipment& item, std::string& error);
void unequip(Slot slot);
Equipment equipped(Slot slot);
struct FaceControl {
    uint64_t token;
    bool bone;
    float value;
};
std::vector<FaceControl> face_controls();
void set_face_control(uint64_t token, bool bone, float value);
void reset_face();
void frame_face(bool closeUp);
/// Recolor exposed skin across the generated face and equipment atlases.
COLORREF skin_color();
void set_skin_color(COLORREF color);
uint32_t skin_infusion();
void set_skin_infusion(uint32_t itemId);
bool can_color(Slot slot);
unsigned dye_mask(Slot slot);
bool has_mount_dyes();
extract::DyeColors mount_colors();
void set_mount_colors(const extract::DyeColors& colors);
std::vector<std::string> bone_names();
std::vector<std::string> equipment_bone_names(Slot slot);
int base_draw_count();
bool base_draw_visible(int draw);
void set_base_draw_visible(int draw, bool visible);
void set_mesh_overrides(const model::MeshOverrides& overrides);
/// Request a BGRA backbuffer readback on the next render (diagnostics).
void request_frame();
const std::vector<uint32_t>& captured_frame();

/// @brief Orbit deltas in radians. Pitch is unclamped: the camera basis is
///        derived from the angles, so it rolls through the poles.
void orbit(float d_yaw, float d_pitch);
/// @brief Multiplies the orbit radius (>1 pulls back).
void zoom(float factor);
void reset_view();

/// @brief Model-space orientation trim in degrees, applied before the
///        Z-up -> Y-up conversion.
///
/// The archive does not agree with itself about which way up a geoset sits:
/// props arrive upright, while a character's armour pieces are stored in a
/// bind-pose space whose root rotation lives in a skeleton this view does not
/// read, and arrive inverted. This is the manual correction -- (180,0,0) stands
/// such a model back up.
void set_rotation_trim(float x_deg, float y_deg, float z_deg);
void rotation_trim(float out_deg[3]);

/// @brief Override AMAT culling. Initially on for opaque, static standalone props.
void set_force_two_sided(bool on);
bool force_two_sided();

/// @name Animation
///
/// The surface poses the model's rig with its own embedded Granny clips and
/// hands the result to the game's vertex shaders as `grbones` -- the engine's
/// own bone-palette uniform, `mat4[255]`, global param index 115 in
/// `GrGetGlobalParamIndex`'s table. Nothing here reimplements the skinning: the
/// game's skinned vertex shader does it, exactly as the client would.
///
/// The clip list mirrors castlemist::render's for the same model, index for
/// index, so ONE clip selection in the UI can drive both views and the two stay
/// comparable frame by frame. A model whose MODL carries no rig (armour pieces
/// bind to a skeleton the character assembly supplies at runtime, and it is not
/// referenced from the piece) reports zero clips and draws unskinned.
/// @{

/// @brief Whether the loaded model resolved a rig -- inline or via the SKEL
///        chunk's external `fileReference`. False means the animation calls
///        below are all no-ops.
bool has_skeleton();

/// @brief Bones in the resolved rig, or 0. Only meaningful for diagnostics: the
///        palette is indexed per geoset, not by this.
int skeleton_bone_count();

int animation_count();
const char* animation_name(int clip_index);
float animation_duration(int clip_index);

/// @brief Which file a clip came from: 0 for the model's own ANIM chunk, else
///        the fileId of an imported animation bank
///        (`ModelFileAnimationBank.imports`). Most rigged models keep only a
///        zeropose locally and import the rest, so this is usually non-zero.
uint32_t animation_bank_file(int clip_index);

/// @brief Selects a clip. -1 = bind pose, which uploads an identity palette and
///        so leaves every vertex where the archive put it.
void set_animation(int clip_index);
int current_animation();

/// @brief Scrub to an absolute time in seconds. Wrapped into the clip's
///        duration at sample time, so a value past the end is not an error.
void set_anim_time(float seconds);
float anim_time();

/// @brief Advance `anim_time` from the frame clock inside render().
void set_playing(bool playing);
bool is_playing();

/// @brief Whether playback would actually change the picture.
///
/// True only when playing AND a clip is selected AND a rig resolved. Callers
/// driving a repaint timer should gate on this rather than ::is_playing: this
/// surface paints on the UI thread, so a repaint that cannot change anything
/// still costs a frame and makes the whole window feel unresponsive.
bool is_animating();

/// @brief How many of this model's draws the game would skin, i.e. carry both
///        blend weights and blend indices and resolved against the rig.
///        Zero on an unrigged model even when clips exist.
int skinned_draw_count();
/// @}

/// @brief Draws and presents one frame. Cheap no-op when no model is loaded.
void render();

/// Render a paused model with the clip and shader clocks set by the caller.
void render_at(float seconds);

/// @brief Human-readable summary of the last load ("9 draws from 9 geosets"),
///        or the reason it failed. Shown in the UI's status text.
const std::string& last_status();

} // namespace castlemist::gw2bgfxview

#endif // CASTLEMIST_GW2BGFX_VIEW_H
