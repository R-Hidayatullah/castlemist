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
                symbol ? DWRITE_FONT_WEIGHT_NORMAL : DWRITE_FONT_WEIGHT_BOLD,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &out))) return false;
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

void MapOverlay::draw(IDXGISwapChain* swapchain, const PimgView& view, const PimgTransform& tx) {
    hint.clear();
    if (!units || !layers) return;
    if (map_overlay().empty()) {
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
    for (const auto& m : map_overlay()) {
        const auto& style = m.style();
        if (scale < style.minimum || scale >= style.maximum) continue;
        const bool heart = m.kind == MapKind::Heart;
        if ((heart || m.kind == MapKind::Sector) && m.bounds.size() >= 3 &&
            (layers & layer_bit(heart ? MapLayer::Coverage : MapLayer::Borders))) {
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
                            if (inside) coverage = &m;
                            brush->SetColor(D2D1::ColorF(0xffbf33, inside ? .38f : .18f));
                            target->FillGeometry(path.Get(), brush.Get());
                        }
                        brush->SetColor(D2D1::ColorF(heart ? 0xffcf65 : 0xf8f5e9, heart ? .86f : .63f));
                        target->DrawGeometry(path.Get(), brush.Get(), 1.5f);
                    }
                }
            }
        }
        if (!(layers & layer_bit(style.layer))) continue;
        auto p = screen(m.coord);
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
            auto r = D2D1::RectF(p.x-half, p.y-10, p.x+half, p.y+10);
            for (const auto& other : occupied)
                if (r.left < other.right && r.right > other.left && r.top < other.bottom && r.bottom > other.top)
                    return;
            occupied.push_back(r);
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
    }
    if (FAILED(target->EndDraw())) release_target();
}
} // namespace castlemist::gfx::detail
