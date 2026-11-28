// The welcome tour's pages: an animated stage per scene, the page's title and text, keycaps and page dots.
// Everything is drawn with Direct2D shapes and text (no pictures), so it costs nothing to keep in memory.

#include "ui/Renderer.h"
#include "ui/Tour.h"
#include <algorithm>
#include <cmath>

namespace Wincast::UI {

namespace {

constexpr float kPi = 3.14159265f;

D2D1_COLOR_F A(const D2D1_COLOR_F& c, float a) { return D2D1::ColorF(c.r, c.g, c.b, c.a * std::clamp(a, 0.0f, 1.0f)); }
D2D1_COLOR_F Mix(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float k) {
    k = std::clamp(k, 0.0f, 1.0f);
    return D2D1::ColorF(a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, a.a + (b.a - a.a) * k);
}
float Lerp(float a, float b, float k) { return a + (b - a) * std::clamp(k, 0.0f, 1.0f); }
float Ph(double t, double start, double length) { return Tour::Phase(t, start, length); }
// overshoots a little and settles (for things that pop in)
float Back(double t, double start, double length) {
    const double x = std::clamp((t - start) / length, 0.0, 1.0) - 1.0;
    return static_cast<float>(1.0 + 2.2 * x * x * x + 1.2 * x * x);
}
// 0 -> 1 -> 0 over `length` (a press, a flash)
float Pulse(double t, double start, double length) {
    if (t < start || t > start + length) return 0.0f;
    return static_cast<float>(std::sin((t - start) / length * kPi));
}
D2D1_POINT_2F OnCircle(float cx, float cy, float r, float a) { return D2D1::Point2F(cx + r * std::sin(a), cy - r * std::cos(a)); }

constexpr wchar_t kGSearch = 0xE721, kGApps = 0xECAA, kGDoc = 0xE8A5, kGSettings = 0xE713, kGGlobe = 0xE774, kGCalc = 0xE8EF,
                  kGCheck = 0xE73E, kGBolt = 0xE945, kGFolder = 0xE8B7, kGCut = 0xE8C6, kGDesktop = 0xE7F4, kGPaste = 0xE77F,
                  kGBell = 0xEA8F, kGToggle = 0xE9E9, kGVolume = 0xE767, kGPlay = 0xE768, kGBluetooth = 0xE702, kGLock = 0xE72E;

} // namespace

// ---- Small shapes ------------------------------------------------------------------------------

void Renderer::FillEllipse(float cx, float cy, float rx, float ry, const D2D1_COLOR_F& c) {
    m_pRenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), Brush(c));
}

void Renderer::StrokeEllipse(float cx, float cy, float rx, float ry, const D2D1_COLOR_F& c, float width) {
    m_pRenderTarget->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), Brush(c), width);
}

void Renderer::FillSlice(float cx, float cy, float r0, float r1, float a0, float a1, const D2D1_COLOR_F& c) {
    if (!m_pD2DFactory || a1 <= a0) return;
    ID2D1PathGeometry* path = nullptr;
    if (FAILED(m_pD2DFactory->CreatePathGeometry(&path)) || !path) return;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(path->Open(&sink)) && sink) {
        const D2D1_ARC_SIZE big = (a1 - a0) > kPi ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
        sink->BeginFigure(OnCircle(cx, cy, r1, a0), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment(OnCircle(cx, cy, r1, a1), D2D1::SizeF(r1, r1), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, big));
        sink->AddLine(OnCircle(cx, cy, r0, a1));
        sink->AddArc(D2D1::ArcSegment(OnCircle(cx, cy, r0, a0), D2D1::SizeF(r0, r0), 0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, big));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();
    }
    m_pRenderTarget->FillGeometry(path, Brush(c));
    path->Release();
}

void Renderer::TourCursor(float x, float y, float alpha) {
    if (!m_pD2DFactory || alpha <= 0.0f) return;
    ID2D1PathGeometry* path = nullptr;
    if (FAILED(m_pD2DFactory->CreatePathGeometry(&path)) || !path) return;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(path->Open(&sink)) && sink) {
        const D2D1_POINT_2F pts[] = { { x, y + 17.0f }, { x + 4.5f, y + 13.0f }, { x + 7.5f, y + 19.5f }, { x + 10.0f, y + 18.5f },
                                      { x + 7.0f, y + 12.0f }, { x + 12.5f, y + 12.0f } };
        sink->BeginFigure(D2D1::Point2F(x, y), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLines(pts, ARRAYSIZE(pts));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();
    }
    m_pRenderTarget->FillGeometry(path, Brush(D2D1::ColorF(1, 1, 1, alpha)));
    m_pRenderTarget->DrawGeometry(path, Brush(D2D1::ColorF(0, 0, 0, 0.85f * alpha)), 1.2f);
    path->Release();
}

void Renderer::TourBar(const D2D1_RECT_F& r, const std::wstring& typed, bool caret, float alpha) {
    FillRound(r, 10.0f, A(m_theme.controlBg, alpha));
    StrokeRound(r, 10.0f, A(m_theme.controlBorder, alpha));
    Glyph(kGSearch, m_fmtGlyphSmall, D2D1::RectF(r.left + 8.0f, r.top, r.left + 34.0f, r.bottom), A(m_theme.textDim, alpha));
    const D2D1_RECT_F text = D2D1::RectF(r.left + 40.0f, r.top, r.right - 12.0f, r.bottom);
    if (typed.empty()) Text(L"Type anything…", m_fmtTitle, text, A(m_theme.placeholder, alpha));
    else Text(typed, m_fmtTitle, text, A(m_theme.text, alpha));
    if (caret) {
        const float x = text.left + (typed.empty() ? 0.0f : TextWidth(typed, m_fmtTitle)) + 1.5f;
        const float h = (r.bottom - r.top) * 0.28f;
        m_pRenderTarget->DrawLine(D2D1::Point2F(x, (r.top + r.bottom) / 2 - h), D2D1::Point2F(x, (r.top + r.bottom) / 2 + h),
                                  Brush(A(m_theme.accent, alpha)), 1.4f);
    }
}

// ---- The page ----------------------------------------------------------------------------------

void Renderer::DrawTour(const SettingsViewModel::TourModel& tour, float width, float height) {
    const float top = SettingsLayout::kHeaderH;
    const float bottom = height - Layout::kFooterHeight;
    const double t = tour.still ? 10.0 : tour.t;
    const auto scene = static_cast<Tour::Scene>(tour.scene);
    const float pad = 22.0f;

    // the stage rises in as the page appears
    const float in = Ph(t, 0.0, 0.45);
    const float lift = (1.0f - in) * 14.0f;
    const float stageH = std::clamp((bottom - top) * 0.55f, 200.0f, 330.0f);
    const D2D1_RECT_F stage = D2D1::RectF(pad, top + 18.0f + lift, width - pad, top + 18.0f + stageH + lift);
    FillRound(stage, 14.0f, A(m_theme.cardBg, in));
    StrokeRound(stage, 14.0f, A(m_theme.cardBorder, in));
    m_pRenderTarget->PushAxisAlignedClip(D2D1::RectF(stage.left + 1, stage.top + 1, stage.right - 1, stage.bottom - 1), D2D1_ANTIALIAS_MODE_ALIASED);
    if (in > 0.01f) {
        const double st = tour.still ? Tour::RestSeconds(scene) : std::max(0.0, t - 0.25);
        // scenes fade in with the stage
        ID2D1Layer* layer = nullptr;
        const bool fade = in < 0.999f && SUCCEEDED(m_pRenderTarget->CreateLayer(&layer)) && layer;
        if (fade) m_pRenderTarget->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                                   D2D1::IdentityMatrix(), in), layer);
        switch (scene) {
            case Tour::Scene::Hello: TourHello(stage, st); break;
            case Tour::Scene::Search: TourSearch(stage, st); break;
            case Tour::Scene::Ai: TourAi(stage, st); break;
            case Tour::Scene::Writing: TourWriting(stage, st); break;
            case Tour::Scene::Clipboard: TourClipboard(stage, st); break;
            case Tour::Scene::Wheel: TourWheel(stage, st); break;
            case Tour::Scene::Controller: TourController(stage, st); break;
            default: TourReady(stage, st); break;
        }
        if (fade) { m_pRenderTarget->PopLayer(); layer->Release(); }
    }
    m_pRenderTarget->PopAxisAlignedClip();

    // title, keys and the few lines under it
    const float ty = stage.bottom - lift + 18.0f;
    const float tIn = Ph(t, 0.12, 0.45);
    float keysLeft = width - pad;
    if (!tour.keys.empty() && tIn > 0.6f) keysLeft = DrawKeycaps(tour.keys, width - pad - 2.0f, ty + 17.0f) - 10.0f;
    Text(tour.title, m_fmtPage, D2D1::RectF(pad + 2.0f, ty + (1.0f - tIn) * 10.0f, keysLeft, ty + 34.0f + (1.0f - tIn) * 10.0f), A(m_theme.text, tIn));
    const float bIn = Ph(t, 0.22, 0.5);
    Text(tour.body, m_fmtAiText, D2D1::RectF(pad + 2.0f, ty + 44.0f + (1.0f - bIn) * 8.0f, width - pad - 2.0f, bottom - 30.0f), A(m_theme.textDim, bIn));

    // page dots: the current one is a pill
    const float dotsY = bottom - 16.0f;
    float total = 0.0f;
    for (int i = 0; i < tour.count; ++i) total += (i == tour.page ? 20.0f : 7.0f) + (i + 1 < tour.count ? 7.0f : 0.0f);
    float x = (width - total) / 2.0f;
    for (int i = 0; i < tour.count; ++i) {
        const bool on = i == tour.page;
        const float w = on ? 20.0f : 7.0f;
        FillRound(D2D1::RectF(x, dotsY - 3.5f, x + w, dotsY + 3.5f), 3.5f, on ? m_theme.accent : A(m_theme.textFaint, i < tour.page ? 0.9f : 0.5f));
        x += w + 7.0f;
    }
}

// ---- Scenes (t: seconds since the scene started) -------------------------------------------------

void Renderer::TourHello(const D2D1_RECT_F& s, double t) {
    const float cx = (s.left + s.right) / 2;
    // the logo pops in, with a soft ring that keeps breathing
    const float k = Back(t, 0.0, 0.7);
    const float size = 64.0f * std::max(0.0f, k);
    const float ly = s.top + 30.0f + 32.0f;
    if (t > 0.5) {
        const float ring = static_cast<float>(std::fmod(t - 0.5, 2.4) / 2.4);
        StrokeEllipse(cx, ly, 36.0f + ring * 34.0f, 36.0f + ring * 34.0f, A(m_theme.accent, 0.35f * (1.0f - ring)), 2.0f);
    }
    if (size > 1.0f) DrawLogo(D2D1::RectF(cx - size / 2, ly - size / 2, cx + size / 2, ly + size / 2));

    // a search bar opens under it and words are typed into it, each with its answer
    struct Word { const wchar_t* typed; wchar_t glyph; const wchar_t* title; const wchar_t* kind; };
    static const Word words[] = { { L"spotify", kGApps, L"Spotify", L"App" },
                                  { L"12% of 2400", kGCalc, L"= 288", L"Calculator" },
                                  { L"bluetooth", kGBluetooth, L"Bluetooth settings", L"Setting" },
                                  { L"report", kGDoc, L"Quarterly report.pdf", L"Documents" } };
    const float open = Ph(t, 0.45, 0.6);
    const float barW = Lerp(140.0f, std::min(440.0f, s.right - s.left - 80.0f), open);
    const float by = ly + 52.0f;
    const D2D1_RECT_F bar = D2D1::RectF(cx - barW / 2, by, cx + barW / 2, by + 42.0f);
    const double u0 = t - 1.0;
    std::wstring typed;
    float resultA = 0.0f;
    const Word* w = &words[0];
    if (u0 >= 0) {
        const double u = std::fmod(u0, 2.4);
        w = &words[static_cast<int>(u0 / 2.4) % 4];
        const std::wstring full = w->typed;
        const int n = std::clamp(static_cast<int>((u - 0.1) / 0.07), 0, static_cast<int>(full.size()));
        typed = full.substr(0, static_cast<size_t>(n));
        const double done = 0.1 + full.size() * 0.07;
        resultA = Ph(u, done + 0.08, 0.3) * (1.0f - Ph(u, 2.1, 0.25));
        if (u > 2.15) typed.clear();
    }
    const bool caret = std::fmod(t, 1.0) < 0.6 || !typed.empty();
    TourBar(bar, typed, caret, open);
    if (resultA > 0.0f) {
        const D2D1_RECT_F row = D2D1::RectF(bar.left, bar.bottom + 8.0f + (1.0f - resultA) * 6.0f, bar.right, bar.bottom + 48.0f + (1.0f - resultA) * 6.0f);
        FillRound(row, 9.0f, A(m_theme.rowSelected, resultA));
        Glyph(w->glyph, m_fmtGlyph, D2D1::RectF(row.left + 8.0f, row.top, row.left + 36.0f, row.bottom), A(m_theme.icon, resultA));
        Text(w->title, m_fmtTitle, D2D1::RectF(row.left + 44.0f, row.top, row.right - 90.0f, row.bottom), A(m_theme.text, resultA));
        const float kw = TextWidth(w->kind, m_fmtSub);
        Text(w->kind, m_fmtSub, D2D1::RectF(row.right - 12.0f - kw, row.top, row.right - 10.0f, row.bottom), A(m_theme.textFaint, resultA));
    }
}

void Renderer::TourSearch(const D2D1_RECT_F& s, double t) {
    const double u = Tour::LoopTime(t, Tour::Scene::Search);
    const float out = 1.0f - Ph(u, 4.55, 0.4);
    const float l = s.left + 40.0f, r = s.right - 40.0f;
    const std::wstring query = L"note";
    const int n = std::clamp(static_cast<int>((u - 0.25) / 0.12) + 1, 0, 4);
    TourBar(D2D1::RectF(l, s.top + 22.0f, r, s.top + 66.0f), u < 0.25 ? std::wstring() : query.substr(0, static_cast<size_t>(n)), true, out);

    struct Row { wchar_t glyph; const wchar_t* title; const wchar_t* sub; const wchar_t* kind; };
    static const Row rows[] = { { kGApps, L"Notepad", L"", L"App" },
                                { kGDoc, L"meeting-notes.md", L"Documents › Work", L"File" },
                                { kGSettings, L"Notification settings", L"System › Notifications", L"Setting" },
                                { kGGlobe, L"Search the web for “note”", L"", L"Web" } };
    const float rowH = 38.0f, y0 = s.top + 78.0f;
    // the selection moves down one row, then Enter
    const float move = Ph(u, 2.3, 0.3);
    const float selY = y0 + move * rowH;
    const float firstIn = Ph(u, 0.8, 0.3);
    if (firstIn > 0.0f) {
        const float flash = Pulse(u, 3.4, 0.4);
        FillRound(D2D1::RectF(l, selY + 2.0f, r, selY + rowH - 2.0f), 8.0f, A(Mix(m_theme.rowSelected, m_theme.accent, flash * 0.35f), out * firstIn));
    }
    for (int i = 0; i < 4; ++i) {
        const float a = Ph(u, 0.8 + i * 0.1, 0.3) * out;
        if (a <= 0.0f) continue;
        const float y = y0 + i * rowH + (1.0f - a) * 8.0f;
        Glyph(rows[i].glyph, m_fmtGlyph, D2D1::RectF(l + 6.0f, y, l + 36.0f, y + rowH), A(m_theme.icon, a));
        const float tw = TextWidth(rows[i].title, m_fmtTitle);
        Text(rows[i].title, m_fmtTitle, D2D1::RectF(l + 44.0f, y, r - 90.0f, y + rowH), A(m_theme.text, a));
        if (*rows[i].sub) Text(rows[i].sub, m_fmtSub, D2D1::RectF(l + 52.0f + tw, y, r - 90.0f, y + rowH), A(m_theme.textDim, a));
        const float kw = TextWidth(rows[i].kind, m_fmtSub);
        Text(rows[i].kind, m_fmtSub, D2D1::RectF(r - 12.0f - kw, y, r - 10.0f, y + rowH), A(m_theme.textFaint, a));
    }
    if (u > 3.3 && out > 0.5f) DrawKeycaps(L"↵", r - 70.0f, selY + rowH / 2);
}

void Renderer::TourAi(const D2D1_RECT_F& s, double t) {
    const double u = Tour::LoopTime(t, Tour::Scene::Ai);
    const float out = 1.0f - Ph(u, 6.0, 0.4);
    const float l = s.left + 34.0f, r = s.right - 34.0f;

    // your message
    const std::wstring ask = L"Make it quieter and open Spotify";
    const float askA = Ph(u, 0.2, 0.35) * out;
    if (askA > 0.0f) {
        const float w = TextWidth(ask, m_fmtTitle) + 28.0f;
        const D2D1_RECT_F b = D2D1::RectF(r - w, s.top + 22.0f + (1.0f - askA) * 8.0f, r, s.top + 58.0f + (1.0f - askA) * 8.0f);
        FillRound(b, 14.0f, A(m_theme.bubbleBg, askA));
        Text(ask, m_fmtTitle, D2D1::RectF(b.left + 14.0f, b.top, b.right - 8.0f, b.bottom), A(m_theme.text, askA));
    }
    // the steps it takes: a spinner, then a tick
    struct Step { double at; const wchar_t* text; };
    static const Step steps[] = { { 1.0, L"Set the volume to 30%" }, { 1.9, L"Opened Spotify" } };
    for (int i = 0; i < 2; ++i) {
        const float a = Ph(u, steps[i].at, 0.3) * out;
        if (a <= 0.0f) continue;
        const float y = s.top + 74.0f + i * 40.0f + (1.0f - a) * 6.0f;
        const float w = TextWidth(steps[i].text, m_fmtSub) + 54.0f;
        const D2D1_RECT_F chip = D2D1::RectF(l, y, l + w, y + 30.0f);
        FillRound(chip, 15.0f, A(m_theme.controlBg, a));
        StrokeRound(chip, 15.0f, A(m_theme.controlBorder, a));
        const float icx = chip.left + 17.0f, icy = (chip.top + chip.bottom) / 2;
        const bool done = u > steps[i].at + 0.6;
        if (done) {
            const float pop = Back(u, steps[i].at + 0.6, 0.3);
            FillEllipse(icx, icy, 8.0f * pop, 8.0f * pop, A(m_theme.success, a));
            Glyph(kGCheck, m_fmtGlyphTiny, D2D1::RectF(icx - 8.0f, icy - 8.0f, icx + 8.0f, icy + 8.0f), A(D2D1::ColorF(1, 1, 1, 1), a * pop));
        } else {
            const float a0 = static_cast<float>(std::fmod(u * 7.0, 2.0 * kPi));
            FillSlice(icx, icy, 5.5f, 8.0f, a0, a0 + 4.2f, A(m_theme.accent, a));
        }
        Text(steps[i].text, m_fmtSub, D2D1::RectF(chip.left + 32.0f, chip.top, chip.right - 8.0f, chip.bottom), A(m_theme.text, a));
    }
    // the answer, written out
    const std::wstring answer = L"Done. The volume is at 30% and Spotify is open.";
    if (u > 2.8) {
        const int n = std::clamp(static_cast<int>((u - 2.8) / 0.028), 0, static_cast<int>(answer.size()));
        const float y = s.top + 168.0f;
        Glyph(m_hasFluent ? static_cast<wchar_t>(0xF4A5) : kGBolt, m_fmtGlyphSmall, D2D1::RectF(l, y, l + 22.0f, y + 26.0f), A(m_theme.accent, out));
        Text(answer.substr(0, static_cast<size_t>(n)), m_fmtTitle, D2D1::RectF(l + 30.0f, y, r, y + 26.0f), A(m_theme.text, out));
    }
}

void Renderer::TourWriting(const D2D1_RECT_F& s, double t) {
    const double u = Tour::LoopTime(t, Tour::Scene::Writing);
    const float out = 1.0f - Ph(u, 5.5, 0.4);
    const float l = s.left + 46.0f, r = s.right - 46.0f;
    // a message box in some other app
    const D2D1_RECT_F card = D2D1::RectF(l, s.top + 44.0f, r, s.top + 140.0f);
    FillRound(card, 10.0f, A(m_theme.controlBg, out));
    StrokeRound(card, 10.0f, A(m_theme.controlBorder, out));
    for (int i = 0; i < 3; ++i) FillEllipse(card.left + 16.0f + i * 12.0f, card.top + 14.0f, 3.5f, 3.5f, A(m_theme.textFaint, 0.6f * out));
    const std::wstring before = L"hey can u send me the report by tmrw thx";
    const std::wstring after = L"Hi! Could you send me the report by tomorrow? Thanks.";
    const float tx = card.left + 18.0f, ty = card.top + 38.0f, th = 30.0f;
    const float swap = Ph(u, 2.25, 0.5);
    // the selection sweeps over the text
    const float sel = Ph(u, 0.3, 0.8) * (1.0f - swap);
    if (sel > 0.0f) {
        const float w = TextWidth(before, m_fmtTitle) + 4.0f;
        FillRound(D2D1::RectF(tx - 2.0f, ty + 3.0f, tx - 2.0f + w * sel, ty + th - 3.0f), 3.0f, A(m_theme.selectionBg, out));
    }
    Text(before, m_fmtTitle, D2D1::RectF(tx, ty - swap * 8.0f, card.right - 12.0f, ty + th - swap * 8.0f), A(m_theme.text, (1.0f - swap) * out));
    Text(after, m_fmtTitle, D2D1::RectF(tx, ty + (1.0f - swap) * 8.0f, card.right - 12.0f, ty + th + (1.0f - swap) * 8.0f), A(m_theme.text, swap * out));
    if (swap > 0.0f) {
        const float spark = Pulse(u, 2.4, 0.9);
        const float sx = tx + TextWidth(after, m_fmtTitle) + 10.0f;
        Glyph(m_hasFluent ? static_cast<wchar_t>(0xF4A5) : kGBolt, m_fmtGlyphSmall, D2D1::RectF(sx, ty, sx + 22.0f, ty + th), A(m_theme.accent, spark * out));
    }
    // the Writing tools menu: Rewrite is picked
    const float menuA = Ph(u, 1.25, 0.3) * (1.0f - Ph(u, 2.1, 0.25)) * out;
    if (menuA > 0.0f) {
        static const wchar_t* const items[] = { L"Rewrite", L"Shorter", L"Translate", L"Explain" };
        const float my = card.bottom + 12.0f + (1.0f - menuA) * 6.0f;
        float x = tx;
        const float pick = Ph(u, 1.65, 0.15);
        FillRound(D2D1::RectF(tx - 6.0f, my - 4.0f, tx + 340.0f, my + 34.0f), 10.0f, A(m_theme.panelBg, menuA));
        StrokeRound(D2D1::RectF(tx - 6.0f, my - 4.0f, tx + 340.0f, my + 34.0f), 10.0f, A(m_theme.panelBorder, menuA));
        for (int i = 0; i < 4; ++i) {
            const float w = TextWidth(items[i], m_fmtSub) + 22.0f;
            const D2D1_RECT_F it = D2D1::RectF(x, my, x + w, my + 30.0f);
            if (i == 0) FillRound(it, 8.0f, A(m_theme.accent, menuA * pick * 0.9f));
            Text(items[i], m_fmtSub, D2D1::RectF(it.left + 11.0f, it.top, it.right, it.bottom),
                 A(i == 0 ? Mix(m_theme.text, m_theme.onAccent, pick) : m_theme.textDim, menuA));
            x += w + 4.0f;
        }
    }
}

void Renderer::TourClipboard(const D2D1_RECT_F& s, double t) {
    const double u = Tour::LoopTime(t, Tour::Scene::Clipboard);
    const float out = 1.0f - Ph(u, 4.6, 0.4);
    const float midX = (s.left + s.right) / 2;

    // left: what you copied drops into a pile, newest in front
    Text(L"Copied", m_fmtSection, D2D1::RectF(s.left + 36.0f, s.top + 16.0f, midX, s.top + 36.0f), A(m_theme.textFaint, out));
    static const wchar_t* const clips[] = { L"Invoice #2041", L"https://example.com/plan", L"Meeting moved to 4 pm" };
    for (int i = 0; i < 3; ++i) {
        const float a = Ph(u, 0.2 + i * 0.35, 0.35) * out;
        if (a <= 0.0f) continue;
        const float y = s.top + 44.0f + (2 - i) * 46.0f - (1.0f - a) * 18.0f;
        const D2D1_RECT_F c = D2D1::RectF(s.left + 36.0f, y, midX - 24.0f, y + 38.0f);
        FillRound(c, 9.0f, A(i == 2 ? m_theme.rowSelected : m_theme.controlBg, a));
        StrokeRound(c, 9.0f, A(m_theme.controlBorder, a));
        Glyph(kGPaste, m_fmtGlyphSmall, D2D1::RectF(c.left + 6.0f, c.top, c.left + 30.0f, c.bottom), A(m_theme.icon, a));
        Text(clips[i], m_fmtSub, D2D1::RectF(c.left + 34.0f, c.top, c.right - 8.0f, c.bottom), A(m_theme.text, a));
    }
    // a snippet expands as it's typed
    {
        const float a = Ph(u, 1.4, 0.3) * out;
        const float y = s.bottom - 52.0f;
        const float grow = Ph(u, 2.4, 0.35);
        const std::wstring typed = u < 1.5 ? L"" : u < 1.65 ? L":" : u < 1.8 ? L":s" : u < 1.95 ? L":si" : L":sig";
        Text(typed, m_fmtTitle, D2D1::RectF(s.left + 40.0f, y, midX, y + 28.0f), A(m_theme.accent, a * (1.0f - grow)));
        Text(L"Best wishes, Alex", m_fmtTitle, D2D1::RectF(s.left + 40.0f, y + (1.0f - grow) * 6.0f, midX, y + 28.0f + (1.0f - grow) * 6.0f),
             A(m_theme.text, a * grow));
    }

    // right: a screen where windows snap to the sides
    const D2D1_RECT_F scr = D2D1::RectF(midX + 10.0f, s.top + 24.0f, s.right - 36.0f, s.bottom - 24.0f);
    FillRound(scr, 10.0f, A(Mix(m_theme.sidebarBg, m_theme.accent, 0.08f), out));
    StrokeRound(scr, 10.0f, A(m_theme.controlBorder, out));
    const float sw = scr.right - scr.left, sh = scr.bottom - scr.top, g = 6.0f;
    auto window = [&](float l, float tp, float r, float b, float a, bool front) {
        if (a <= 0.0f) return;
        const D2D1_RECT_F w = D2D1::RectF(l, tp, r, b);
        FillRound(w, 6.0f, A(front ? m_theme.panelBg : m_theme.controlBg, a));
        StrokeRound(w, 6.0f, A(m_theme.panelBorder, a));
        m_pRenderTarget->FillRectangle(D2D1::RectF(l + 1.0f, tp + 1.0f, r - 1.0f, tp + 14.0f), Brush(A(m_theme.hairline, a)));
        for (int i = 0; i < 3; ++i) FillEllipse(l + 9.0f + i * 8.0f, tp + 7.5f, 2.2f, 2.2f, A(m_theme.textFaint, a));
    };
    // first window: from the middle to the left half
    const float k1 = Ph(u, 1.3, 0.45);
    const float w1l = Lerp(scr.left + sw * 0.22f, scr.left + g, k1), w1r = Lerp(scr.left + sw * 0.72f, scr.left + sw / 2 - g / 2, k1);
    const float w1t = Lerp(scr.top + sh * 0.2f, scr.top + g, k1), w1b = Lerp(scr.top + sh * 0.75f, scr.bottom - g, k1);
    window(w1l, w1t, w1r, w1b, out, k1 < 0.5f);
    // second: appears, then snaps to the right half
    const float a2 = Ph(u, 1.9, 0.25) * out;
    const float k2 = Ph(u, 2.3, 0.45);
    window(Lerp(scr.left + sw * 0.3f, scr.left + sw / 2 + g / 2, k2), Lerp(scr.top + sh * 0.25f, scr.top + g, k2),
           Lerp(scr.left + sw * 0.82f, scr.right - g, k2), Lerp(scr.top + sh * 0.8f, scr.bottom - g, k2), a2, true);
    // the snap guide flashes where the window lands
    const float guide = Pulse(u, 1.25, 0.45) + Pulse(u, 2.25, 0.45);
    if (guide > 0.0f) {
        const bool right = u > 2.0;
        const D2D1_RECT_F gr = right ? D2D1::RectF(scr.left + sw / 2 + g / 2, scr.top + g, scr.right - g, scr.bottom - g)
                                     : D2D1::RectF(scr.left + g, scr.top + g, scr.left + sw / 2 - g / 2, scr.bottom - g);
        FillRound(gr, 6.0f, A(m_theme.accent, 0.18f * guide * out));
    }
}

void Renderer::TourWheel(const D2D1_RECT_F& s, double t) {
    const double u = Tour::LoopTime(t, Tour::Scene::Wheel);
    const float cx = (s.left + s.right) / 2, cy = (s.top + s.bottom) / 2;
    const float show = Back(u, 0.0, 0.4) * (1.0f - Ph(u, 3.3, 0.35));
    const float r1 = 112.0f * std::max(0.0f, show), r0 = 44.0f * std::max(0.0f, show);
    constexpr int kSlices = 8;
    const float step = 2.0f * kPi / kSlices, gap = 0.035f;
    struct Slice { wchar_t glyph; const wchar_t* name; };
    const Slice slices[kSlices] = { { m_hasFluent ? static_cast<wchar_t>(0xF4A5) : kGBolt, L"Ask AI" }, { kGCut, L"Snip" },
                                    { kGFolder, L"Files" }, { kGToggle, L"Toggles" }, { kGDesktop, L"Desktop" },
                                    { kGPaste, L"Clips" }, { kGBell, L"Alerts" }, { kGSettings, L"Settings" } };
    // the pointer goes to Snip, then on to Toggles, and lets go there
    const float m1 = Ph(u, 0.5, 0.5), m2 = Ph(u, 1.6, 0.5);
    const float a1 = 1 * step, a2 = 3 * step;
    const float ang = Lerp(a1, a2, m2);
    const float dist = Lerp(0.0f, 40.0f, m1);
    const D2D1_POINT_2F p = OnCircle(cx, cy, dist * std::max(0.0f, show), ang);
    int hot = -1;
    if (dist > 30.0f) hot = static_cast<int>(std::lround(ang / step)) % kSlices;
    const float chosen = Pulse(u, 2.9, 0.4);
    if (show > 0.02f) {
        const float fade = std::clamp(show, 0.0f, 1.0f);
        for (int i = 0; i < kSlices; ++i) {
            const float c = i * step;
            const bool on = i == hot;
            const float grow = on ? 6.0f + chosen * 6.0f : 0.0f;
            FillSlice(cx, cy, r0, r1 + grow, c - step / 2 + gap, c + step / 2 - gap,
                      on ? A(m_theme.accent, fade * (0.85f + chosen * 0.15f)) : A(Mix(m_theme.controlBg, m_theme.text, 0.07f), fade));
            const D2D1_POINT_2F lp = OnCircle(cx, cy, (r0 + r1) / 2, c);
            const D2D1_COLOR_F ink = on ? m_theme.onAccent : m_theme.text;
            Glyph(slices[i].glyph, m_fmtGlyphSmall, D2D1::RectF(lp.x - 14.0f, lp.y - 18.0f, lp.x + 14.0f, lp.y + 2.0f), A(ink, fade));
            m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            Text(slices[i].name, m_fmtFooter, D2D1::RectF(lp.x - 34.0f, lp.y + 1.0f, lp.x + 34.0f, lp.y + 17.0f), A(on ? ink : m_theme.textDim, fade));
            m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        StrokeEllipse(cx, cy, r0 - 6.0f, r0 - 6.0f, A(m_theme.hairline, fade), 1.0f);
        TourCursor(p.x, p.y, fade);
    }
    // what happened, after letting go
    const float toast = Ph(u, 3.45, 0.3) * (1.0f - Ph(u, 5.6, 0.4));
    if (toast > 0.0f) {
        const std::wstring msg = L"Opened Quick settings";
        const float w = TextWidth(msg, m_fmtTitle) + 54.0f;
        const D2D1_RECT_F b = D2D1::RectF(cx - w / 2, cy - 20.0f + (1.0f - toast) * 8.0f, cx + w / 2, cy + 20.0f + (1.0f - toast) * 8.0f);
        FillRound(b, 20.0f, A(m_theme.panelBg, toast));
        StrokeRound(b, 20.0f, A(m_theme.panelBorder, toast));
        Glyph(kGToggle, m_fmtGlyphSmall, D2D1::RectF(b.left + 10.0f, b.top, b.left + 36.0f, b.bottom), A(m_theme.accent, toast));
        Text(msg, m_fmtTitle, D2D1::RectF(b.left + 40.0f, b.top, b.right - 8.0f, b.bottom), A(m_theme.text, toast));
    }
}

void Renderer::TourController(const D2D1_RECT_F& s, double t) {
    const double u = Tour::LoopTime(t, Tour::Scene::Controller);
    const float W = s.right - s.left;
    const float cx = s.left + W * 0.28f, cy = (s.top + s.bottom) / 2 + 6.0f;

    // the pointer's path on the screen, and the stick that drives it
    auto path = [](double v) { return D2D1::Point2F(0.5f + 0.33f * static_cast<float>(std::sin(v * 1.3)), 0.5f + 0.28f * static_cast<float>(std::sin(v * 2.1))); };
    const bool steering = u < 3.0;
    const double pv = std::min(u, 3.0);
    const D2D1_POINT_2F pp = path(pv);
    D2D1_POINT_2F stick = { 0, 0 };
    if (steering) {
        const D2D1_POINT_2F nx = path(pv + 0.05);
        float dx = nx.x - pp.x, dy = nx.y - pp.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len > 1e-4f) { dx /= len; dy /= len; }
        stick = { dx, dy };
    }
    const float pressA = Pulse(u, 1.35, 0.3) + Pulse(u, 2.35, 0.3);
    const bool lb = u > 3.2 && u < 4.9;
    const float dRight = Pulse(u, 3.6, 0.3) + Pulse(u, 4.2, 0.3);

    // the controller
    const D2D1_COLOR_F body = Mix(m_theme.controlBg, m_theme.text, 0.05f), edge = m_theme.controlBorder;
    {
        // one outline: the shell and both grips joined (see-through fills would show where they overlap)
        ID2D1EllipseGeometry* gl = nullptr;
        ID2D1EllipseGeometry* gr = nullptr;
        ID2D1RoundedRectangleGeometry* sh = nullptr;
        ID2D1PathGeometry* grips = nullptr;
        ID2D1PathGeometry* all = nullptr;
        m_pD2DFactory->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx - 62.0f, cy + 26.0f), 42.0f, 50.0f), &gl);
        m_pD2DFactory->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx + 62.0f, cy + 26.0f), 42.0f, 50.0f), &gr);
        m_pD2DFactory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(D2D1::RectF(cx - 104.0f, cy - 50.0f, cx + 104.0f, cy + 34.0f), 38.0f, 38.0f), &sh);
        auto unite = [&](ID2D1Geometry* a, ID2D1Geometry* b, ID2D1PathGeometry** out) {
            if (!a || !b || FAILED(m_pD2DFactory->CreatePathGeometry(out)) || !*out) return;
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED((*out)->Open(&sink)) && sink) {
                a->CombineWithGeometry(b, D2D1_COMBINE_MODE_UNION, nullptr, sink);
                sink->Close();
                sink->Release();
            }
        };
        unite(gl, gr, &grips);
        unite(grips, sh, &all);
        if (all) {
            m_pRenderTarget->FillGeometry(all, Brush(body));
            m_pRenderTarget->DrawGeometry(all, Brush(edge), 1.0f);
        }
        for (IUnknown* g : { static_cast<IUnknown*>(gl), static_cast<IUnknown*>(gr), static_cast<IUnknown*>(sh), static_cast<IUnknown*>(grips),
                             static_cast<IUnknown*>(all) })
            if (g) g->Release();
    }
    // bumpers
    const D2D1_RECT_F lbR = D2D1::RectF(cx - 92.0f, cy - 62.0f, cx - 40.0f, cy - 52.0f);
    const D2D1_RECT_F rbR = D2D1::RectF(cx + 40.0f, cy - 62.0f, cx + 92.0f, cy - 52.0f);
    FillRound(lbR, 5.0f, lb ? m_theme.accent : body);
    StrokeRound(lbR, 5.0f, edge);
    FillRound(rbR, 5.0f, body);
    StrokeRound(rbR, 5.0f, edge);
    m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(L"LB", m_fmtFooter, D2D1::RectF(lbR.left, lbR.top - 16.0f, lbR.right, lbR.top - 2.0f), lb ? m_theme.accent : m_theme.textFaint);
    m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    // left stick (moves) and right stick
    const float lsx = cx - 58.0f, lsy = cy - 14.0f;
    StrokeEllipse(lsx, lsy, 17.0f, 17.0f, edge, 1.5f);
    FillEllipse(lsx + stick.x * 7.0f, lsy + stick.y * 7.0f, 11.0f, 11.0f, steering ? Mix(m_theme.textFaint, m_theme.accent, 0.7f) : m_theme.textFaint);
    StrokeEllipse(cx + 28.0f, cy + 14.0f, 15.0f, 15.0f, edge, 1.5f);
    FillEllipse(cx + 28.0f, cy + 14.0f, 9.5f, 9.5f, m_theme.textFaint);
    // D-pad
    const float dx0 = cx - 28.0f, dy0 = cy + 14.0f;
    FillRound(D2D1::RectF(dx0 - 13.0f, dy0 - 4.5f, dx0 + 13.0f, dy0 + 4.5f), 2.0f, m_theme.textFaint);
    FillRound(D2D1::RectF(dx0 - 4.5f, dy0 - 13.0f, dx0 + 4.5f, dy0 + 13.0f), 2.0f, m_theme.textFaint);
    if (dRight > 0.0f) FillRound(D2D1::RectF(dx0 + 4.0f, dy0 - 4.5f, dx0 + 13.0f, dy0 + 4.5f), 2.0f, A(m_theme.accent, dRight));
    // face buttons: A lights when pressed
    const float fx = cx + 58.0f, fy = cy - 14.0f;
    struct Btn { float dx, dy; D2D1_COLOR_F c; const wchar_t* l; };
    const Btn btns[] = { { 0, 14, D2D1::ColorF(0x22A35A), L"A" }, { 14, 0, D2D1::ColorF(0xD9473F), L"B" },
                         { -14, 0, D2D1::ColorF(0x3B7BDB), L"X" }, { 0, -14, D2D1::ColorF(0xD9A520), L"Y" } };
    for (const auto& b : btns) {
        const bool isA = b.l[0] == L'A';
        const float glow = isA ? pressA : 0.0f;
        FillEllipse(fx + b.dx, fy + b.dy, 7.5f + glow * 1.5f, 7.5f + glow * 1.5f, A(b.c, 0.72f + 0.28f * glow));
        m_fmtBadge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(b.l, m_fmtBadge, D2D1::RectF(fx + b.dx - 8.0f, fy + b.dy - 8.0f, fx + b.dx + 8.0f, fy + b.dy + 8.0f), D2D1::ColorF(1, 1, 1, 0.95f));
    }

    // the screen it drives
    const D2D1_RECT_F scr = D2D1::RectF(s.left + W * 0.55f, s.top + 28.0f, s.right - 32.0f, s.bottom - 28.0f);
    FillRound(scr, 10.0f, Mix(m_theme.sidebarBg, m_theme.accent, 0.08f));
    StrokeRound(scr, 10.0f, m_theme.controlBorder);
    const float sw = scr.right - scr.left, sh = scr.bottom - scr.top;
    // two windows: holding LB with D-pad right switches between them
    const int switches = (u > 3.6 ? 1 : 0) + (u > 4.2 ? 1 : 0);
    const bool secondFront = switches % 2 == 1;
    auto win = [&](float l, float tp, float r, float b, bool front, const wchar_t* name) {
        const D2D1_RECT_F w = D2D1::RectF(l, tp, r, b);
        FillRound(w, 6.0f, front ? m_theme.panelBg : m_theme.controlBg);
        StrokeRound(w, 6.0f, front ? A(m_theme.accent, 0.8f) : m_theme.panelBorder);
        m_pRenderTarget->FillRectangle(D2D1::RectF(l + 1.0f, tp + 1.0f, r - 1.0f, tp + 16.0f), Brush(m_theme.hairline));
        Text(name, m_fmtFooter, D2D1::RectF(l + 8.0f, tp, r - 4.0f, tp + 16.0f), front ? m_theme.text : m_theme.textFaint);
    };
    const D2D1_RECT_F wa = D2D1::RectF(scr.left + sw * 0.08f, scr.top + sh * 0.12f, scr.left + sw * 0.66f, scr.top + sh * 0.7f);
    const D2D1_RECT_F wb = D2D1::RectF(scr.left + sw * 0.34f, scr.top + sh * 0.3f, scr.left + sw * 0.92f, scr.top + sh * 0.88f);
    if (secondFront) { win(wa.left, wa.top, wa.right, wa.bottom, false, L"Music"); win(wb.left, wb.top, wb.right, wb.bottom, true, L"Browser"); }
    else { win(wb.left, wb.top, wb.right, wb.bottom, false, L"Browser"); win(wa.left, wa.top, wa.right, wa.bottom, true, L"Music"); }
    if (lb) {
        m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(L"Switching apps", m_fmtFooter, D2D1::RectF(scr.left, scr.bottom - 22.0f, scr.right, scr.bottom - 4.0f), m_theme.accent);
        m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    // the pointer, with a ripple where A clicks
    const float px = scr.left + pp.x * sw, py = scr.top + pp.y * sh;
    for (double at : { 1.35, 2.35 }) {
        const float k = Ph(u, at, 0.5);
        if (u >= at && u < at + 0.5) StrokeEllipse(px, py, 4.0f + k * 18.0f, 4.0f + k * 18.0f, A(m_theme.accent, 1.0f - k), 2.0f);
    }
    TourCursor(px, py, 1.0f);
}

void Renderer::TourReady(const D2D1_RECT_F& s, double t) {
    const float cx = (s.left + s.right) / 2;
    static const wchar_t* const steps[] = { L"How to open Wincast", L"AI, if you want it", L"What stays on this PC", L"Start with Windows" };
    const float rowH = 40.0f;
    const float top = (s.top + s.bottom) / 2 - rowH * 2.0f;
    const float l = cx - 150.0f;
    for (int i = 0; i < 4; ++i) {
        const float a = Ph(t, 0.2 + i * 0.3, 0.35);
        if (a <= 0.0f) continue;
        const float y = top + i * rowH + (1.0f - a) * 6.0f;
        const float tick = Back(t, 0.5 + i * 0.3, 0.3);
        StrokeEllipse(l + 12.0f, y + rowH / 2, 11.0f, 11.0f, A(m_theme.controlBorder, a), 1.5f);
        if (tick > 0.0f) {
            FillEllipse(l + 12.0f, y + rowH / 2, 11.0f * tick, 11.0f * tick, A(m_theme.accent, a));
            Glyph(kGCheck, m_fmtGlyphTiny, D2D1::RectF(l + 2.0f, y + rowH / 2 - 10.0f, l + 22.0f, y + rowH / 2 + 10.0f), A(m_theme.onAccent, a * std::min(1.0f, tick)));
        }
        Text(steps[i], m_fmtTitle, D2D1::RectF(l + 34.0f, y, l + 320.0f, y + rowH), A(m_theme.text, a));
    }
}

} // namespace Wincast::UI
