#pragma once
#include "pimg_view.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

namespace castlemist::gfx::detail {

// Draw into the image swap chain after the last tile and before Present.
// Release the target before ResizeBuffers, which requires no back-buffer refs.
class MapOverlay {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID2D1Factory> factory;
    Ptr<IDWriteFactory> fonts;
    Ptr<IDWriteTextFormat> large, small, icon, dot;
    Ptr<ID2D1RenderTarget> target;
    Ptr<ID2D1SolidColorBrush> brush;
    bool initialize(IDXGISwapChain* swapchain);
public:
    unsigned layers = extract::default_layers;
    unsigned units = 0;
    POINT cursor{-1,-1};
    std::wstring hint;
    void release_target() { brush.Reset(); target.Reset(); }
    void draw(IDXGISwapChain* swapchain, const extract::PimgView& view, const PimgTransform& tx);
};
} // namespace castlemist::gfx::detail
