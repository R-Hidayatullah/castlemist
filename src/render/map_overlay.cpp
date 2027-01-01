#include "detail/map_overlay.h"
#include "castlemist/core/text.h"

namespace castlemist::gfx::detail {
using namespace extract;

bool MapOverlay::initialize(IDXGISwapChain* swapchain) {
    if (!factory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()))) return false;
    if (!fonts && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                               reinterpret_cast<IUnknown**>(fonts.GetAddressOf())))) return false;
    auto format = [&](Ptr<IDWriteTextFormat>& out, float size, bool symbol) {
        if (out) return true;
        if (FAILED(fonts->CreateTextFormat(symbol ? L"Segoe UI Symbol" : L"Georgia", nullptr,
                symbol || size < 16 ? DWRITE_FONT_WEIGHT_NORMAL : DWRITE_FONT_WEIGHT_BOLD,
                !symbol && size < 16 ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &out))) return false;
        out->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return true;
    };
    if (!format(large, 17, false) || !format(small, 14, false) ||
        !format(icon, 20, true) || !format(dot, 13, true)) return false;
    if (!target) {
        Ptr<IDXGISurface> surface;
        if (FAILED(swapchain->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_IGNORE), 96, 96);
        if (FAILED(factory->CreateDxgiSurfaceRenderTarget(surface.Get(), props, &target))) return false;
    }
    return brush || SUCCEEDED(target->CreateSolidColorBrush(D2D1::ColorF(0xffffff), &brush));
}

ID2D1Bitmap* MapOverlay::bitmap(unsigned file, const WorldMap& atlas) {
    auto src = atlas.icons.find(file);
    if (src == atlas.icons.end() || src->second.rgba.empty()) return nullptr;
    auto [it, inserted] = bitmaps.try_emplace(file);
    if (inserted) {
        const auto& tile = src->second;
        auto pixels = tile.rgba;
        for (size_t i=0; i<pixels.size(); i+=4) {
            std::swap(pixels[i], pixels[i+2]);
            for (int c=0; c<3; ++c) pixels[i+c] = (pixels[i+c]*pixels[i+3]+127)/255;
        }
        auto props = D2D1::BitmapProperties(D2D1::PixelFormat(
            DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        target->CreateBitmap(D2D1::SizeU(tile.width,tile.height), pixels.data(), tile.width*4,
                             props, it->second.GetAddressOf());
    }
    return it->second.Get();
}

void MapOverlay::draw(IDXGISwapChain* swapchain, const PimgView& view, const PimgTransform& tx,
                      const WorldMap& atlas) {
    hint.clear();
    if (!units || !layers) return;
    const auto& marks = map_overlay(atlas.world);
    if (marks.empty()) {
        hint = L"Run tools/gw2_api.py --map-overlays and restart to load map data.";
        return;
    }
    if (!initialize(swapchain)) { hint = L"Direct2D map overlay unavailable"; return; }
    auto screen = [&](MapPoint coord) {
        auto p = tx.continent(view, units, coord);
        return D2D1::Point2F(float(p.x0), float(p.y0));
    };
    const double scale = tx.scale / units;
    struct Item { const MapMark* mark; D2D1_POINT_2F p; };
    std::vector<Item> labels, icons;
    std::vector<D2D1_RECT_F> occupied;
    const MapMark* hit = nullptr;
    const MapMark* coverage = nullptr;
    double closest = 15;
    target->BeginDraw();
    for (const auto& m : marks) {
        const auto& style = m.style();
        if (scale < style.minimum || scale >= style.maximum) continue;
        const bool heart = m.kind == MapKind::Heart;
        const auto anchor = screen(m.coord);
        const bool hover = heart && cursor.x >= 0 && (layers & layer_bit(MapLayer::Hearts)) &&
                           std::hypot(anchor.x-cursor.x, anchor.y-cursor.y) < 15;
        if ((heart || m.kind == MapKind::Sector) && m.bounds.size() >= 3 &&
            (hover || (layers & layer_bit(heart ? MapLayer::Coverage : MapLayer::Borders)))) {
            // Clip by the entire polygon, including when its marker is off screen.
            auto first = screen(m.bounds.front());
            PimgRect box{first.x, first.y, first.x, first.y};
            for (auto coord : m.bounds) {
                auto p = screen(coord);
                box.x0 = std::min<double>(box.x0, p.x);
                box.x1 = std::max<double>(box.x1, p.x);
                box.y0 = std::min<double>(box.y0, p.y);
                box.y1 = std::max<double>(box.y1, p.y);
            }
            if (tx.visible(box)) {
                Ptr<ID2D1PathGeometry> path;
                Ptr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(factory->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
                    sink->BeginFigure(first, D2D1_FIGURE_BEGIN_FILLED);
                    for (size_t i=1; i<m.bounds.size(); ++i) sink->AddLine(screen(m.bounds[i]));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    if (SUCCEEDED(sink->Close())) {
                        if (heart) {
                            BOOL inside = FALSE;
                            if (cursor.x >= 0)
                                path->FillContainsPoint(D2D1::Point2F(float(cursor.x), float(cursor.y)), nullptr, &inside);
                            if (inside || hover) coverage = &m;
                            brush->SetColor(D2D1::ColorF(0xffe827, hover || inside ? .32f : .14f));
                            target->FillGeometry(path.Get(), brush.Get());
                        }
                        brush->SetColor(D2D1::ColorF(hover ? 0xffec31 : heart ? 0xffcf65 : 0xf8f5e9, heart ? .86f : .63f));
                        target->DrawGeometry(path.Get(), brush.Get(), coverage == &m ? 2.5f : 1.5f);
                    }
                }
            }
        }
        if (!(layers & layer_bit(style.layer))) continue;
        auto p = anchor;
        if (p.x < -120 || p.x > tx.clientW+120 || p.y < -18 || p.y > tx.clientH+18) continue;
        if (style.symbol) {
            icons.push_back({&m, p});
            occupied.push_back(D2D1::RectF(p.x-9, p.y-9, p.x+9, p.y+9));
            const auto distance = std::hypot(p.x-cursor.x, p.y-cursor.y);
            if (cursor.x >= 0 && distance < closest) { closest = distance; hit = &m; }
        } else if (!m.name.empty()) labels.push_back({&m, p});
    }
    auto text = [&](const Item& item, const std::wstring& value, IDWriteTextFormat* font, bool label) {
        Ptr<IDWriteTextLayout> layout;
        if (FAILED(fonts->CreateTextLayout(value.data(), UINT32(value.size()), font, 512, 32, &layout))) return;
        auto p = item.p;
        if (label) {
            DWRITE_TEXT_METRICS metrics{};
            layout->GetMetrics(&metrics);
            float half = metrics.width * .5f + 3;
            auto r = D2D1::RectF(p.x-half, p.y-10, p.x+half, p.y+(item.mark->kind == MapKind::Map && item.mark->level ? 26 : 10));
            for (const auto& other : occupied)
                if (r.left < other.right && r.right > other.left && r.top < other.bottom && r.bottom > other.top)
                    return;
            occupied.push_back(r);
            if (item.mark->kind == MapKind::Map && item.mark->level) {
                auto level = std::to_wstring(item.mark->level);
                if (item.mark->max_level > item.mark->level) level += L"-" + std::to_wstring(item.mark->max_level);
                auto rect = D2D1::RectF(p.x-50,p.y+6,p.x+50,p.y+26);
                brush->SetColor(D2D1::ColorF(0x10161e));
                target->DrawText(level.data(), UINT32(level.size()), small.Get(), rect, brush.Get());
                rect.top-=1; rect.bottom-=1;
                brush->SetColor(D2D1::ColorF(0xfff8e9));
                target->DrawText(level.data(), UINT32(level.size()), small.Get(), rect, brush.Get());
            }
        }
        auto draw = [&](float x, float y) {
            target->DrawTextLayout(D2D1::Point2F(p.x-256+x, p.y-16+y), layout.Get(), brush.Get());
        };
        brush->SetColor(D2D1::ColorF(0x10161e));
        draw(-1,-1); draw(1,-1); draw(-1,1); draw(1,1);
        brush->SetColor(D2D1::ColorF(item.mark->style().color));
        draw(0,0);
    };
    for (const auto& item : labels) {
        const auto& name = item.mark->name;
        text(item, core::bytes_to_wide({name.begin(), name.end()}),
             item.mark->kind == MapKind::Sector ? small.Get() : large.Get(), true);
    }
    for (const auto& item : icons) {
        if (auto image = bitmap(item.mark->icon_file(), atlas)) {
            float half = item.mark->style().pixels * (item.mark == hit ? .625f : .5f);
            auto p = item.p;
            target->DrawBitmap(image, D2D1::RectF(p.x-half,p.y-half,p.x+half,p.y+half));
            continue;
        }
        if (item.mark == hit) {
            brush->SetColor(D2D1::ColorF(0xffffff));
            target->DrawEllipse(D2D1::Ellipse(item.p, 13, 13), brush.Get(), 1.5f);
        }
        text(item, std::wstring(1, wchar_t(item.mark->style().symbol)),
             item.mark->kind == MapKind::Landmark ? dot.Get() : icon.Get(), false);
    }
    if (!hit) hit = coverage;
    if (hit) {
        hint = hit->name.empty() ? core::from_ascii(hit->style().label) :
            core::bytes_to_wide({hit->name.begin(), hit->name.end()});
        if (hit->level) hint += L" (level " + std::to_wstring(hit->level) + L")";
        Ptr<IDWriteTextLayout> tooltip;
        float width = std::max(1.f, std::min(320.f, float(tx.clientW)-30));
        if (SUCCEEDED(fonts->CreateTextLayout(hint.data(), UINT32(hint.size()), small.Get(),
                                              width, 120, &tooltip))) {
            tooltip->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            tooltip->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            tooltip->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            DWRITE_TEXT_METRICS metrics{};
            tooltip->GetMetrics(&metrics);
            float x = std::max(4.f, std::min(cursor.x+22.f, float(tx.clientW)-metrics.width-22));
            float y = std::max(4.f, std::min(cursor.y+16.f, float(tx.clientH)-metrics.height-16));
            brush->SetColor(D2D1::ColorF(0x101820,.94f));
            target->FillRectangle(D2D1::RectF(x,y,x+metrics.width+16,y+metrics.height+10),brush.Get());
            brush->SetColor(D2D1::ColorF(0xffde94));
            target->DrawTextLayout(D2D1::Point2F(x+8,y+5),tooltip.Get(),brush.Get());
        }
    }
    if (FAILED(target->EndDraw())) release_target();
}
} // namespace castlemist::gfx::detail
