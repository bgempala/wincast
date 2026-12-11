// Christmas: drawing the snow field (ui/Snow.h) and the fairy lights, and the window copy that lets a snow frame
// redraw only the snow. The physics lives in Snow.cpp; this file only turns its state into pixels.
#include "ui/Renderer.h"
#include <d2d1_1.h>
#include <algorithm>
#include <cmath>

namespace Wincast::UI {

namespace {

template <class T> void Release(T** p) {
    if (*p) { (*p)->Release(); *p = nullptr; }
}

D2D1_COLOR_F Rgba(int r, int g, int b, float a = 1.0f) { return ThemeColors::Rgb(r, g, b, a); }

// The snow of the two Christmas looks, as approved in the designs: white on pine; on winter white, blue-grey flakes and
// white caps with an edge and a soft shadow so they read on a light window
struct Look {
    D2D1_COLOR_F flake, cap, edge, shadow, wire;
    D2D1_COLOR_F bulbs[4];
    int bulbCount;
    bool edged;
};

Look LookFor(const ThemeColors& t) {
    Look l{};
    if (t.dark) {
        l.flake = Rgba(255, 255, 255);
        l.cap = Rgba(255, 255, 255, 0.94f);
        l.wire = Rgba(255, 255, 255, 0.16f);
        l.bulbs[0] = Rgba(255, 90, 95); l.bulbs[1] = Rgba(255, 210, 122); l.bulbs[2] = Rgba(95, 211, 141); l.bulbs[3] = Rgba(127, 178, 255);
        l.bulbCount = 4;
        l.edged = false;
    } else {
        l.flake = Rgba(154, 175, 202);
        l.cap = Rgba(255, 255, 255);
        l.edge = Rgba(110, 135, 170, 0.85f);
        l.shadow = Rgba(60, 90, 130, 1.0f);
        l.wire = Rgba(40, 50, 70, 0.28f);
        l.bulbs[0] = Rgba(216, 50, 60); l.bulbs[1] = Rgba(233, 169, 59); l.bulbs[2] = Rgba(46, 139, 87); l.bulbs[3] = l.bulbs[0];
        l.bulbCount = 3;
        l.edged = true;
    }
    return l;
}

bool SameColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b) {
    return std::fabs(a.r - b.r) < 0.002f && std::fabs(a.g - b.g) < 0.002f && std::fabs(a.b - b.b) < 0.002f;
}

constexpr float kLightsTop = 2.0f;    // the wire hangs from just under the window's top edge
constexpr float kLightsSpan = 112.0f; // between two hooks
constexpr float kLightsSag = 6.0f;    // the bar is only 60 DIPs tall: a shallow swag keeps the bulbs above the text
constexpr float kBulbStep = 28.0f;

} // namespace

void Renderer::SnowSurface(const std::wstring& key, const D2D1_RECT_F& r, const std::wstring& keyName, int state) {
    if (m_snow && m_snow->InLayout()) m_snow->AddSurface(key, r.left, r.right, r.top, keyName, state);
}

void Renderer::DrawFairyLights(float width, float t, bool twinkle) {
    const Look look = LookFor(m_theme);
    const float x0 = 10.0f, x1 = width - 10.0f;
    if (x1 - x0 < 60.0f) return;

    // The wire: one swag per span, built once per window width
    if (!m_wire || std::fabs(m_wireWidth - width) > 0.5f) {
        Release(&m_wire);
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(m_pD2DFactory->CreatePathGeometry(&m_wire)) && SUCCEEDED(m_wire->Open(&sink))) {
            for (float x = x0; x < x1; x += kLightsSpan) {
                const float xe = std::min(x1, x + kLightsSpan);
                sink->BeginFigure(D2D1::Point2F(x, kLightsTop), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F((x + xe) / 2.0f, kLightsTop + kLightsSag * 2.0f), D2D1::Point2F(xe, kLightsTop)));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
            }
            sink->Close();
            sink->Release();
            m_wireWidth = width;
        } else {
            Release(&m_wire);
        }
    }
    if (m_wire) m_pRenderTarget->DrawGeometry(m_wire, Brush(look.wire), 1.0f);

    // One glow brush per bulb colour, moved and dimmed per bulb (no brush is made per frame)
    for (int c = 0; c < look.bulbCount; ++c) {
        if (m_bulbGlow[c] && SameColor(m_bulbColors[c], look.bulbs[c])) continue;
        Release(&m_bulbGlow[c]);
        D2D1_GRADIENT_STOP stops[2] = { { 0.0f, look.bulbs[c] }, { 1.0f, look.bulbs[c] } };
        stops[0].color.a = 0.5f;
        stops[1].color.a = 0.0f;
        ID2D1GradientStopCollection* collection = nullptr;
        if (SUCCEEDED(m_pRenderTarget->CreateGradientStopCollection(stops, 2, &collection))) {
            m_pRenderTarget->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), 10.0f, 10.0f),
                                                       collection, &m_bulbGlow[c]);
            collection->Release();
        }
        m_bulbColors[c] = look.bulbs[c];
    }

    int k = 0;
    for (float x = x0 + 14.0f; x < x1 - 6.0f; x += kBulbStep, ++k) {
        const float u = std::fmod(x - x0, kLightsSpan) / kLightsSpan;
        const float y = kLightsTop + kLightsSag * 4.0f * u * (1.0f - u) + 4.0f;
        const int c = k % look.bulbCount;
        // each bulb breathes at its own pace; with less motion they glow steadily
        const float b = twinkle ? 0.55f + 0.45f * (0.5f + 0.5f * std::sin(t * (1.1f + static_cast<float>(k % 5) * 0.27f) + static_cast<float>(k) * 1.9f)) : 0.8f;
        if (ID2D1RadialGradientBrush* glow = m_bulbGlow[c]) {
            glow->SetCenter(D2D1::Point2F(x, y + 3.0f));
            glow->SetOpacity(b);
            m_pRenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y + 3.0f), 10.0f, 10.0f), glow);
        }
        D2D1_COLOR_F bulb = look.bulbs[c];
        bulb.a = 0.55f + 0.45f * b;
        m_pRenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y + 3.0f), 2.2f, 3.2f), Brush(bulb));
        m_pRenderTarget->FillRectangle(D2D1::RectF(x - 1.2f, y - 1.0f, x + 1.2f, y + 1.0f), Brush(look.wire));
    }
}

void Renderer::DrawSnow(const Snow::Field& field, bool flakes, bool lights, bool twinkle) {
    if (!m_pRenderTarget || !m_theme.festive) return;
    const Look look = LookFor(m_theme);
    D2D1_MATRIX_3X2_F saved;
    m_pRenderTarget->GetTransform(&saved);
    m_pRenderTarget->SetTransform(D2D1::Matrix3x2F::Identity());

    if (lights) DrawFairyLights(field.Width() > 0 ? field.Width() : GetSize().width, field.Time(), twinkle);

    // Falling flakes, far layer faintest
    if (flakes) {
        static constexpr float kLayerAlpha[3] = { 0.4f, 0.7f, 0.95f };
        for (int layer = 0; layer < 3; ++layer) {
            D2D1_COLOR_F c = look.flake;
            c.a = kLayerAlpha[layer];
            ID2D1SolidColorBrush* brush = Brush(c);
            for (const auto& f : field.Flakes()) {
                if (f.layer == layer) m_pRenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(f.x, f.y), f.r, f.r), brush);
            }
        }
    }

    // What settled: one geometry for every cap (and one for their top edges on the light look)
    // On the light look a white cap can't stand out from a near-white window, so it is drawn as illustrated snow:
    // a cool blue-grey body, its upper part lit white, and a fine edge along the top.
    ID2D1PathGeometry* caps = nullptr;
    ID2D1PathGeometry* edges = nullptr;
    ID2D1PathGeometry* lit = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    ID2D1GeometrySink* edgeSink = nullptr;
    ID2D1GeometrySink* litSink = nullptr;
    bool any = false;
    if (SUCCEEDED(m_pD2DFactory->CreatePathGeometry(&caps)) && SUCCEEDED(caps->Open(&sink))) {
        if (look.edged && SUCCEEDED(m_pD2DFactory->CreatePathGeometry(&edges))) edges->Open(&edgeSink);
        if (look.edged && SUCCEEDED(m_pD2DFactory->CreatePathGeometry(&lit))) lit->Open(&litSink);
        for (const auto& s : field.Surfaces()) {
            if (s.cols.empty() || s.MaxHeight() < 0.15f) continue;
            any = true;
            const float base = s.drawTop + 0.5f;
            sink->BeginFigure(D2D1::Point2F(s.x0, base), D2D1_FIGURE_BEGIN_FILLED);
            if (edgeSink) edgeSink->BeginFigure(D2D1::Point2F(s.x0, base), D2D1_FIGURE_BEGIN_HOLLOW);
            for (size_t i = 0; i < s.cols.size(); ++i) {
                const D2D1_POINT_2F p = D2D1::Point2F(s.x0 + (static_cast<float>(i) + 0.5f) * s.colW, s.drawTop - s.cols[i]);
                sink->AddLine(p);
                if (edgeSink) edgeSink->AddLine(p);
            }
            sink->AddLine(D2D1::Point2F(s.x1, base));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (edgeSink) {
                edgeSink->AddLine(D2D1::Point2F(s.x1, base));
                edgeSink->EndFigure(D2D1_FIGURE_END_OPEN);
            }
            if (litSink) {
                // the top 55% of each column: along the top, then back along a line just over halfway down
                litSink->BeginFigure(D2D1::Point2F(s.x0, base), D2D1_FIGURE_BEGIN_FILLED);
                for (size_t i = 0; i < s.cols.size(); ++i)
                    litSink->AddLine(D2D1::Point2F(s.x0 + (static_cast<float>(i) + 0.5f) * s.colW, s.drawTop - s.cols[i]));
                litSink->AddLine(D2D1::Point2F(s.x1, base));
                for (size_t i = s.cols.size(); i-- > 0;)
                    litSink->AddLine(D2D1::Point2F(s.x0 + (static_cast<float>(i) + 0.5f) * s.colW, s.drawTop - s.cols[i] * 0.45f));
                litSink->EndFigure(D2D1_FIGURE_END_CLOSED);
            }
        }
        sink->Close();
        if (edgeSink) edgeSink->Close();
        if (litSink) litSink->Close();
    }
    if (any && caps) {
        if (look.edged) {
            // a soft shadow under the snow (two offset passes stand in for a blur)
            D2D1_COLOR_F sh = look.shadow;
            sh.a = 0.16f;
            m_pRenderTarget->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, 2.5f));
            m_pRenderTarget->FillGeometry(caps, Brush(sh));
            sh.a = 0.3f;
            m_pRenderTarget->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, 1.2f));
            m_pRenderTarget->FillGeometry(caps, Brush(sh));
            m_pRenderTarget->SetTransform(D2D1::Matrix3x2F::Identity());
            m_pRenderTarget->FillGeometry(caps, Brush(Rgba(208, 221, 238)));
            if (lit) m_pRenderTarget->FillGeometry(lit, Brush(look.cap));
        } else {
            m_pRenderTarget->FillGeometry(caps, Brush(look.cap));
        }
        if (edges) m_pRenderTarget->DrawGeometry(edges, Brush(look.edge), 0.8f);
    }
    Release(&litSink);
    Release(&lit);
    Release(&edgeSink);
    Release(&sink);
    Release(&edges);
    Release(&caps);

    // Snow knocked loose
    for (const auto& q : field.Puffs()) {
        D2D1_COLOR_F c = look.flake;
        c.a = std::min(1.0f, q.life * 1.4f) * 0.9f;
        m_pRenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(q.x, q.y), q.r, q.r), Brush(c));
    }
    m_pRenderTarget->SetTransform(saved);
}

// ---- The window copy ------------------------------------------------------------------------

bool Renderer::BeginCachedFrame() {
    CreateDeviceResources(m_hwnd);
    if (!m_pHwndTarget || m_externalTarget) return false;
    const D2D1_SIZE_U px = m_pHwndTarget->GetPixelSize();
    if (m_cacheTarget) {
        const D2D1_SIZE_U cur = m_cacheTarget->GetPixelSize();
        if (cur.width != px.width || cur.height != px.height) DropCache();
    }
    if (!m_cacheTarget) {
        // Same pixel format and DPI as the window: ClearType where the window has it, premultiplied alpha over glass
        if (FAILED(m_pHwndTarget->CreateCompatibleRenderTarget(m_pHwndTarget->GetSize(), px, &m_cacheTarget)) || !m_cacheTarget) {
            m_cacheTarget = nullptr;
            return false;
        }
        if (m_glass) m_cacheTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    m_pRenderTarget = m_cacheTarget;
    m_cacheTarget->BeginDraw();
    return true;
}

void Renderer::EndCachedFrame() {
    if (!m_cacheTarget || m_pRenderTarget != m_cacheTarget) return;
    const HRESULT hr = m_cacheTarget->EndDraw();
    m_pRenderTarget = m_pHwndTarget;
    if (hr == D2DERR_RECREATE_TARGET) DiscardDeviceResources();
}

HRESULT Renderer::PresentCached(const Snow::Field* field, bool flakes, bool lights, bool twinkle) {
    if (!m_pHwndTarget || !m_cacheTarget || m_pRenderTarget != m_pHwndTarget) return E_FAIL;
    // Resized since the copy was made (the list grew): the caller repaints in full instead of stretching an old copy
    const D2D1_SIZE_U px = m_pHwndTarget->GetPixelSize(), cached = m_cacheTarget->GetPixelSize();
    if (px.width != cached.width || px.height != cached.height) return E_FAIL;
    ID2D1Bitmap* bitmap = nullptr;
    if (FAILED(m_cacheTarget->GetBitmap(&bitmap)) || !bitmap) return E_FAIL;
    m_pHwndTarget->BeginDraw();
    const D2D1_SIZE_F size = m_pHwndTarget->GetSize();
    // The copy replaces every pixel (copy blend, alpha included), so there is no full-surface clear first: one pass
    // over the window per frame instead of two. Without a device context (very old D2D), clear and blend as before.
    ID2D1DeviceContext* dc = nullptr;
    if (SUCCEEDED(m_pHwndTarget->QueryInterface(__uuidof(ID2D1DeviceContext), reinterpret_cast<void**>(&dc))) && dc) {
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        dc->DrawBitmap(bitmap, D2D1::RectF(0, 0, size.width, size.height), 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        dc->Release();
    } else {
        m_pHwndTarget->Clear(D2D1::ColorF(0, 0, 0, 0));
        m_pHwndTarget->DrawBitmap(bitmap, D2D1::RectF(0, 0, size.width, size.height), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    }
    bitmap->Release();
    if (field) DrawSnow(*field, flakes, lights, twinkle);
    return EndDraw();
}

void Renderer::DropCache() {
    if (m_cacheTarget && m_pRenderTarget == m_cacheTarget) m_pRenderTarget = m_pHwndTarget;
    Release(&m_cacheTarget);
}

} // namespace Wincast::UI
