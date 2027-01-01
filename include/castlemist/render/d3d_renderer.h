#ifndef GW2_D3D_RENDERER_H
#define GW2_D3D_RENDERER_H

#include <cstdint>
#include <span>
#include <windows.h>
#include "castlemist/extract/pimg.h"
#include "castlemist/extract/star_field.h"

namespace castlemist::extract { struct WorldMap; enum class World; }

namespace castlemist::gfx {

/// Creates the D3D11 device/swapchain bound to this child window's client
/// area. Returns false if D3D11 initialization failed.
bool initialize(HWND target_window);

void shutdown();

/// Call from the host window's WM_SIZE (or equivalent) handler.
void on_resize(int width, int height);

/// Uploads a single-mip BCn (BC1-BC7) compressed texture; it will be drawn
/// letterboxed (aspect-ratio preserved) on the next render(). width/height are
/// the texture's true dimensions (need not be a multiple of 4 -- D3D11 pads
/// the block grid internally for the base mip level); sys_mem_pitch is the
/// block-row byte pitch, e.g. from castlemist::dds::DdsInfo::sys_mem_pitch.
void set_texture(uint32_t dxgi_format, uint32_t width, uint32_t height, uint32_t sys_mem_pitch, const uint8_t* data,
                 std::span<const extract::ChartStar> stars = {});
bool star_chart_active();

/// Drops the current texture; render() will just clear to the background color.
void clear_texture();

// Metadata-only tiled preview. Exact page rows are copied from dat on the UI
// thread, then decoded asynchronously. No atlas-sized texture is allocated.
void set_pimg(Gw2Dat& dat,const castlemist::extract::PimgView& view);
void set_world_map(Gw2Dat& dat, extract::WorldMap&& world);
extract::World current_world();
const extract::WorldMap* current_atlas();
bool pimg_active();
std::wstring pimg_status();
unsigned pimg_map_units();
unsigned pimg_layers();
void set_pimg_layers(unsigned mask);
void pimg_hover(int x, int y);
// Called by the preview-window timer to trigger a paint while tiles stream in.
inline constexpr UINT_PTR PIMG_TIMER=0x5049;


/// Video streaming: creates (or reuses, when the size matches) a DYNAMIC BGRA8
/// texture of `width` x `height` and makes it the drawn surface, then uploads one
/// frame per update_video() call. Unlike set_texture -- which builds an IMMUTABLE
/// texture and would mean a fresh allocation 30 times a second -- this maps the
/// same resource every frame. Frames are top-down, `pitch` bytes per row.
bool begin_video(uint32_t width, uint32_t height);
void update_video(const uint8_t* bgra, uint32_t pitch);

/// Scale from aspect-preserving fit. Pan uses fractions of the unzoomed pane
/// along screen axes so a drag follows the pointer even after rotation.
void set_view(float zoom, float pan_x, float pan_y);

/// Back to zoom=1, pan=(0,0) -- i.e. today's default letterboxed fit. Leaves
/// rotation untouched (rotation is an independent, explicit user choice).
void reset_view();

/// Rotates the displayed image by 90 degrees * quarter_turns (mod 4,
/// clockwise). The letterbox aspect ratio is recomputed for 90/270 so a
/// non-square image still fits its pane correctly when rotated on its side.
void set_rotation(int quarter_turns);

/// Still-image display modes. Video always uses opaque RGB.
enum class ImageView { RGB, Composite, Alpha, Red, Green, Blue };
void set_image_view(ImageView view);
ImageView image_view();

/// Background for the still-image pane and transparent pixels in Composite.
/// CLR_INVALID selects the checkerboard.
void set_image_background(COLORREF color);

void render();

} // namespace castlemist::gfx

#endif // GW2_D3D_RENDERER_H
