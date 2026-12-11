#include "ui/PadVisuals.h"
#include "Config.h"
#include "engine/PadInput.h"
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace Wincast::UI::PadVisuals {

namespace {

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

float Clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float Phase(float t, float start, float length) { return Clamp01((t - start) / length); }
float EaseOut(float p) { return 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p); }

D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) { c.a *= a; return c; }

// Face-button colours: the usual green / red / blue / yellow convention
D2D1_COLOR_F FaceColor(unsigned button) {
    switch (button) {
        case Wincast::Engine::Pad::A: return D2D1::ColorF(0.36f, 0.78f, 0.42f);
        case Wincast::Engine::Pad::B: return D2D1::ColorF(0.93f, 0.36f, 0.33f);
        case Wincast::Engine::Pad::X: return D2D1::ColorF(0.30f, 0.56f, 0.95f);
        case Wincast::Engine::Pad::Y: return D2D1::ColorF(0.96f, 0.78f, 0.25f);
        default: return D2D1::ColorF(0.6f, 0.6f, 0.6f);
    }
}

IDWriteTextFormat* MakeFormat(IDWriteFactory* dw, float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    IDWriteTextFormat* f = nullptr;
    if (!dw || FAILED(dw->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f))) return nullptr;
    f->SetTextAlignment(align);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
    IDWriteInlineObject* ellipsis = nullptr;
    if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(f, &ellipsis))) {
        f->SetTrimming(&trim, ellipsis);
        ellipsis->Release();
    }
    return f;
}

void Text(ID2D1RenderTarget* rt, IDWriteTextFormat* f, const std::wstring& s, D2D1_RECT_F r, D2D1_COLOR_F c) {
    if (!f || s.empty()) return;
    ID2D1SolidColorBrush* b = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(c, &b))) return;
    rt->DrawText(s.c_str(), static_cast<UINT32>(s.size()), f, r, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    b->Release();
}

void FillRound(ID2D1RenderTarget* rt, D2D1_RECT_F r, float radius, D2D1_COLOR_F c) {
    ID2D1SolidColorBrush* b = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(c, &b))) return;
    rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), b);
    b->Release();
}

void StrokeRound(ID2D1RenderTarget* rt, D2D1_RECT_F r, float radius, D2D1_COLOR_F c, float width) {
    ID2D1SolidColorBrush* b = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(c, &b))) return;
    rt->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), b, width);
    b->Release();
}

void FillCircle(ID2D1RenderTarget* rt, D2D1_POINT_2F c, float radius, D2D1_COLOR_F color) {
    ID2D1SolidColorBrush* b = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(color, &b))) return;
    rt->FillEllipse(D2D1::Ellipse(c, radius, radius), b);
    b->Release();
}

void StrokeCircle(ID2D1RenderTarget* rt, D2D1_POINT_2F c, float radius, D2D1_COLOR_F color, float width) {
    ID2D1SolidColorBrush* b = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(color, &b))) return;
    rt->DrawEllipse(D2D1::Ellipse(c, radius, radius), b, width);
    b->Release();
}

// A floating panel: a soft shadow made of a few widening, fading outlines, then the fill and a hairline border
void Panel(ID2D1RenderTarget* rt, const ThemeColors& theme, D2D1_RECT_F r, float radius, float alpha) {
    for (int i = 1; i <= 6; ++i) {
        const float grow = static_cast<float>(i) * 2.0f;
        D2D1_RECT_F s = { r.left - grow, r.top - grow + 3.0f, r.right + grow, r.bottom + grow + 3.0f };
        FillRound(rt, s, radius + grow, D2D1::ColorF(0, 0, 0, (theme.dark ? 0.07f : 0.035f) * alpha));
    }
    D2D1_COLOR_F bg = theme.panelBg;
    bg.a = 0.97f * alpha;
    FillRound(rt, r, radius, bg);
    StrokeRound(rt, r, radius, WithAlpha(theme.panelBorder, alpha), 1.0f);
}

// A round button badge with its letter: "A" in green...
void FaceBadge(ID2D1RenderTarget* rt, IDWriteTextFormat* f, unsigned button, const wchar_t* letter, D2D1_POINT_2F c, float radius, float alpha) {
    FillCircle(rt, c, radius, WithAlpha(FaceColor(button), alpha));
    Text(rt, f, letter, D2D1::RectF(c.x - radius, c.y - radius, c.x + radius, c.y + radius), D2D1::ColorF(0.08f, 0.08f, 0.09f, alpha));
}

// The gamepad outline in a 140 x 96 design box
ID2D1PathGeometry* GamepadBody(ID2D1Factory* factory) {
    ID2D1PathGeometry* geo = nullptr;
    if (FAILED(factory->CreatePathGeometry(&geo))) return nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (FAILED(geo->Open(&sink))) { geo->Release(); return nullptr; }
    auto P = [](float x, float y) { return D2D1::Point2F(x, y); };
    sink->BeginFigure(P(38, 14), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddBezier(D2D1::BezierSegment(P(50, 10), P(90, 10), P(102, 14)));
    sink->AddBezier(D2D1::BezierSegment(P(118, 18), P(128, 26), P(133, 44)));
    sink->AddBezier(D2D1::BezierSegment(P(140, 70), P(138, 90), P(124, 92)));
    sink->AddBezier(D2D1::BezierSegment(P(114, 93), P(108, 84), P(100, 74)));
    sink->AddBezier(D2D1::BezierSegment(P(96, 69), P(88, 66), P(70, 66)));
    sink->AddBezier(D2D1::BezierSegment(P(52, 66), P(44, 69), P(40, 74)));
    sink->AddBezier(D2D1::BezierSegment(P(32, 84), P(26, 93), P(16, 92)));
    sink->AddBezier(D2D1::BezierSegment(P(2, 90), P(0, 70), P(7, 44)));
    sink->AddBezier(D2D1::BezierSegment(P(12, 26), P(22, 18), P(38, 14)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    sink->Release();
    return geo;
}

} // namespace

bool HighContrastOn() {
    HIGHCONTRASTW hc = { sizeof(hc) };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

bool ReducedMotion() {
    // Settings > Appearance > Motion: "on" = less motion, "off" = full motion, "system" = Windows' animation effects
    const std::wstring& pref = Wincast::ConfigManager::Instance().GetConfig().reduceMotion;
    if (pref == L"on") return true;
    if (pref == L"off") return false;
    BOOL anim = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    return !anim;
}

ThemeColors HighContrastTheme() {
    auto sys = [](int index) {
        COLORREF c = GetSysColor(index);
        return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f);
    };
    ThemeColors t = ThemeColors::Dark();
    const D2D1_COLOR_F window = sys(COLOR_WINDOW), text = sys(COLOR_WINDOWTEXT), hi = sys(COLOR_HIGHLIGHT);
    t.dark = (window.r + window.g + window.b) < 1.5f;
    t.windowBg = t.panelBg = t.cardBg = window;
    t.panelBorder = t.border = t.cardBorder = t.controlBorder = text;
    t.text = t.textDim = t.textFaint = t.hintText = t.icon = t.keycapText = text;
    t.accent = hi;
    t.onAccent = sys(COLOR_HIGHLIGHTTEXT);
    t.rowSelected = hi;
    t.keycapBg = window;
    t.controlBg = window;
    t.hairline = text;
    return t;
}

D2D1_SIZE_F CardSize() { return D2D1::SizeF(kCardW + kCardMargin * 2, kCardH + kCardMargin * 2); }

D2D1_RECT_F CardButton(int index) {
    const float bottom = kCardMargin + kCardH - 18.0f, height = 34.0f;
    const float widths[3] = { 84.0f, 104.0f, 108.0f };
    float right = kCardMargin + kCardW - 20.0f;
    for (int i = 2; i > index; --i) right -= widths[i] + 8.0f;
    return D2D1::RectF(right - widths[index], bottom - height, right, bottom);
}

bool CardAnimating(const CardState& s) { return s.t < 1.5f || (s.fadeOut > 0.0f && s.fadeOut < 1.0f); }

void DrawGamepad(ID2D1RenderTarget* rt, const ThemeColors& theme, D2D1_RECT_F box, float draw, float fill, unsigned lit, float alpha) {
    namespace Pad = Wincast::Engine::Pad;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;
    ID2D1PathGeometry* body = GamepadBody(factory);
    if (!body) { factory->Release(); return; }

    // fit the 140 x 96 design into the box, centred
    const float scale = std::min((box.right - box.left) / 140.0f, (box.bottom - box.top) / 96.0f);
    const float ox = box.left + ((box.right - box.left) - 140.0f * scale) / 2.0f;
    const float oy = box.top + ((box.bottom - box.top) - 96.0f * scale) / 2.0f;
    D2D1_MATRIX_3X2_F old;
    rt->GetTransform(&old);
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(ox, oy) * old);

    ID2D1SolidColorBrush* brush = nullptr;
    rt->CreateSolidColorBrush(theme.text, &brush);
    if (brush) {
        // fill
        if (fill > 0.0f) {
            brush->SetColor(WithAlpha(theme.dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.06f), fill * alpha));
            rt->FillGeometry(body, brush);
        }
        // outline: drawn progressively with a dash whose visible part grows
        if (draw > 0.0f) {
            float length = 0.0f;
            body->ComputeLength(nullptr, &length);
            const float strokeW = 2.2f;
            ID2D1StrokeStyle* style = nullptr;
            if (draw < 1.0f && length > 0.0f) {
                const float dashes[2] = { length / strokeW, length / strokeW };
                D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                                 D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_CUSTOM, (1.0f - draw) * length / strokeW);
                factory->CreateStrokeStyle(props, dashes, 2, &style);
            } else {
                D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
                factory->CreateStrokeStyle(props, nullptr, 0, &style);
            }
            brush->SetColor(WithAlpha(theme.text, alpha));
            rt->DrawGeometry(body, brush, strokeW, style);
            SafeRelease(style);
        }
        // details appear with the fill
        const float d = fill * alpha;
        if (d > 0.0f) {
            auto litOr = [&](unsigned bit, D2D1_COLOR_F normal) { return (lit & bit) ? WithAlpha(theme.accent, alpha) : WithAlpha(normal, d); };
            const D2D1_COLOR_F line = theme.textDim;
            // sticks
            StrokeCircle(rt, D2D1::Point2F(40, 38), 9.0f, litOr(Pad::L3, line), 1.6f);
            FillCircle(rt, D2D1::Point2F(40, 38), 5.0f, litOr(Pad::L3, WithAlpha(line, 0.35f)));
            StrokeCircle(rt, D2D1::Point2F(88, 56), 8.0f, litOr(Pad::R3, line), 1.6f);
            FillCircle(rt, D2D1::Point2F(88, 56), 4.5f, litOr(Pad::R3, WithAlpha(line, 0.35f)));
            // D-pad
            ID2D1SolidColorBrush* b2 = nullptr;
            rt->CreateSolidColorBrush(line, &b2);
            if (b2) {
                const float cx = 54, cy = 56, arm = 6.5f, w = 4.2f;
                struct Arm { unsigned bit; D2D1_RECT_F r; };
                const Arm arms[4] = {
                    { Pad::Up, D2D1::RectF(cx - w / 2, cy - arm - w / 2, cx + w / 2, cy - w / 2) },
                    { Pad::Down, D2D1::RectF(cx - w / 2, cy + w / 2, cx + w / 2, cy + arm + w / 2) },
                    { Pad::Left, D2D1::RectF(cx - arm - w / 2, cy - w / 2, cx - w / 2, cy + w / 2) },
                    { Pad::Right, D2D1::RectF(cx + w / 2, cy - w / 2, cx + arm + w / 2, cy + w / 2) },
                };
                b2->SetColor(WithAlpha(line, d));
                rt->FillRectangle(D2D1::RectF(cx - w / 2, cy - w / 2, cx + w / 2, cy + w / 2), b2);
                for (const auto& a : arms) {
                    b2->SetColor(litOr(a.bit, line));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(a.r, 1.0f, 1.0f), b2);
                }
                // View / Menu
                b2->SetColor(litOr(Pad::View, line));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(59, 30, 66, 34), 2, 2), b2);
                b2->SetColor(litOr(Pad::Menu, line));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(74, 30, 81, 34), 2, 2), b2);
                // shoulders
                b2->SetColor(litOr(Pad::LB, WithAlpha(line, 0.6f)));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(22, 9, 46, 13), 2, 2), b2);
                b2->SetColor(litOr(Pad::RB, WithAlpha(line, 0.6f)));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(94, 9, 118, 13), 2, 2), b2);
                b2->SetColor(litOr(Pad::LT, WithAlpha(line, 0.4f)));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(26, 2, 42, 7), 2, 2), b2);
                b2->SetColor(litOr(Pad::RT, WithAlpha(line, 0.4f)));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(98, 2, 114, 7), 2, 2), b2);
                b2->Release();
            }
            // face buttons: Y top, X left, B right, A bottom
            struct Face { unsigned bit; float x, y; };
            const Face faces[4] = { { Pad::Y, 104, 26 }, { Pad::X, 96, 34 }, { Pad::B, 112, 34 }, { Pad::A, 104, 42 } };
            for (const auto& f : faces) {
                const bool on = (lit & f.bit) != 0;
                FillCircle(rt, D2D1::Point2F(f.x, f.y), 4.4f, WithAlpha(FaceColor(f.bit), (on ? 1.0f : 0.55f) * d));
                if (on) StrokeCircle(rt, D2D1::Point2F(f.x, f.y), 6.5f, WithAlpha(FaceColor(f.bit), 0.45f * alpha), 1.4f);
            }
        }
        brush->Release();
    }
    rt->SetTransform(old);
    body->Release();
    factory->Release();
}

void DrawCard(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const CardState& s) {
    namespace Pad = Wincast::Engine::Pad;
    const float t = s.reducedMotion ? 10.0f : s.t;
    const float appear = s.reducedMotion ? Clamp01(s.t / 0.2f) : EaseOut(Phase(t, 0.0f, 0.28f));
    const float alpha = appear * (1.0f - Clamp01(s.fadeOut));
    if (alpha <= 0.0f) return;
    const float rise = s.reducedMotion ? 0.0f : (1.0f - appear) * 18.0f + Clamp01(s.fadeOut) * 10.0f;

    D2D1_MATRIX_3X2_F old;
    rt->GetTransform(&old);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(0, rise) * old);

    const D2D1_RECT_F panel = D2D1::RectF(kCardMargin, kCardMargin, kCardMargin + kCardW, kCardMargin + kCardH);
    Panel(rt, theme, panel, 16.0f, alpha);

    // the gamepad: outline draws itself, fills, a ring pulses out, A B X Y light up one after another
    const D2D1_RECT_F padBox = D2D1::RectF(panel.left + 22, panel.top + 26, panel.left + 172, panel.top + 130);
    const D2D1_POINT_2F padCenter = D2D1::Point2F((padBox.left + padBox.right) / 2, (padBox.top + padBox.bottom) / 2);
    const float ring = Phase(t, 0.75f, 0.65f);
    if (ring > 0.0f && ring < 1.0f) {
        StrokeCircle(rt, padCenter, 40.0f + 50.0f * EaseOut(ring), WithAlpha(theme.accent, (1.0f - ring) * 0.55f * alpha), 2.0f);
    }
    unsigned lit = 0;
    const unsigned order[4] = { Pad::A, Pad::B, Pad::X, Pad::Y };
    for (int i = 0; i < 4; ++i) {
        const float start = 0.9f + 0.1f * static_cast<float>(i);
        if (t >= start && t < start + 0.22f) lit |= order[i];
    }
    DrawGamepad(rt, theme, padBox, EaseOut(Phase(t, 0.12f, 0.7f)), Phase(t, 0.65f, 0.35f), lit, alpha);

    // text
    const float textA = alpha * Phase(t, 0.25f, 0.35f);
    IDWriteTextFormat* title = MakeFormat(dw, 18.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* body = MakeFormat(dw, 14.0f, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* smallFmt = MakeFormat(dw, 12.0f, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* badge = MakeFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    IDWriteTextFormat* button = MakeFormat(dw, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const float x = panel.left + 190.0f;
    Text(rt, title, L"Controller connected", D2D1::RectF(x, panel.top + 22, panel.right - 18, panel.top + 48), WithAlpha(theme.text, textA));
    Text(rt, body, L"Use it to control this PC?", D2D1::RectF(x, panel.top + 50, panel.right - 18, panel.top + 72), WithAlpha(theme.textDim, textA));
    if (!s.chip.empty() && smallFmt) {
        IDWriteTextLayout* layout = nullptr;
        float chipW = 120.0f;
        if (SUCCEEDED(dw->CreateTextLayout(s.chip.c_str(), static_cast<UINT32>(s.chip.size()), smallFmt, 280.0f, 20.0f, &layout))) {
            DWRITE_TEXT_METRICS m = {};
            layout->GetMetrics(&m);
            chipW = std::min(280.0f, m.widthIncludingTrailingWhitespace + 20.0f);
            layout->Release();
        }
        const D2D1_RECT_F chip = D2D1::RectF(x, panel.top + 80, x + chipW, panel.top + 102);
        FillRound(rt, chip, 11.0f, WithAlpha(theme.keycapBg, textA));
        Text(rt, smallFmt, s.chip, D2D1::RectF(chip.left + 10, chip.top, chip.right - 6, chip.bottom), WithAlpha(theme.textDim, textA));
    }

    // buttons: Ⓐ Yes · Ⓨ Always · Ⓑ Not now
    struct Btn { unsigned bit; const wchar_t* letter; const wchar_t* label; };
    const Btn buttons[3] = { { Pad::A, L"A", L"Yes" }, { Pad::Y, L"Y", L"Always" }, { Pad::B, L"B", L"Not now" } };
    const float btnA = alpha * Phase(t, 0.4f, 0.35f);
    for (int i = 0; i < 3; ++i) {
        const D2D1_RECT_F r = CardButton(i);
        const bool primary = i == 0;
        FillRound(rt, r, 9.0f, WithAlpha(primary ? WithAlpha(theme.accent, 0.22f) : theme.controlBg, btnA));
        if (s.hover == i) FillRound(rt, r, 9.0f, WithAlpha(theme.rowSelected, btnA));
        StrokeRound(rt, r, 9.0f, WithAlpha(primary ? WithAlpha(theme.accent, 0.6f) : theme.controlBorder, btnA), 1.0f);
        FaceBadge(rt, badge, buttons[i].bit, buttons[i].letter, D2D1::Point2F(r.left + 17, (r.top + r.bottom) / 2), 9.0f, btnA);
        Text(rt, button, buttons[i].label, D2D1::RectF(r.left + 32, r.top, r.right - 6, r.bottom), WithAlpha(theme.text, btnA));
    }

    // the 12 seconds running out, as a thin line along the bottom edge
    if (s.countdown > 0.0f && s.countdown < 1.0f) {
        const float w = (kCardW - 32.0f) * s.countdown;
        FillRound(rt, D2D1::RectF(panel.left + 16, panel.bottom - 5, panel.left + 16 + w, panel.bottom - 3), 1.0f, WithAlpha(theme.accent, 0.5f * alpha));
    }

    SafeRelease(title);
    SafeRelease(body);
    SafeRelease(smallFmt);
    SafeRelease(badge);
    SafeRelease(button);
    rt->SetTransform(old);
}

// ---- Task card ----
namespace {
constexpr float kTaskPicH = 162.0f;      // 16:9 at the card's inner width (288)
constexpr float kTaskButtonsH = 32.0f;
float TaskPanelHeight(const TaskCardView& v) {
    if (v.waiting) return 14.0f + 20.0f + 6.0f + 24.0f + 4.0f + 36.0f + 12.0f + 4.0f + 14.0f + kTaskButtonsH + 14.0f;
    const float steps = static_cast<float>(std::min<size_t>(v.steps.size(), 3));
    return 14.0f + 20.0f + 8.0f + (v.hasPicture ? kTaskPicH + 10.0f : 0.0f) + 22.0f + 18.0f * steps + 12.0f + kTaskButtonsH + 14.0f;
}
} // namespace

D2D1_SIZE_F TaskCardSize(const TaskCardView& v) { return D2D1::SizeF(kTaskW + 2 * kCardMargin, TaskPanelHeight(v) + 2 * kCardMargin); }

D2D1_RECT_F TaskCardButton(const TaskCardView& v, int index) {
    const float bottom = kCardMargin + TaskPanelHeight(v) - 14.0f;
    const float right = kCardMargin + kTaskW - 16.0f;
    const float stopW = 72.0f, firstW = v.waiting ? 88.0f : 100.0f;
    if (index == 1) return D2D1::RectF(right - stopW, bottom - kTaskButtonsH, right, bottom);
    return D2D1::RectF(right - stopW - 8.0f - firstW, bottom - kTaskButtonsH, right - stopW - 8.0f, bottom);
}

void DrawTaskCard(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const TaskCardView& v, float alpha) {
    if (alpha <= 0.0f) return;
    const D2D1_RECT_F panel = D2D1::RectF(kCardMargin, kCardMargin, kCardMargin + kTaskW, kCardMargin + TaskPanelHeight(v));
    Panel(rt, theme, panel, 14.0f, alpha);
    IDWriteTextFormat* label = MakeFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* big = MakeFormat(dw, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* status = MakeFormat(dw, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* line = MakeFormat(dw, 12.0f, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* body = MakeFormat(dw, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* button = MakeFormat(dw, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (body) body->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    const float x0 = panel.left + 16.0f, x1 = panel.right - 16.0f;
    float y = panel.top + 14.0f;
    auto upper = [](std::wstring s) { for (auto& c : s) c = static_cast<wchar_t>(towupper(c)); return s; };

    if (v.waiting) {
        Text(rt, label, L"WINCAST NEEDS THE SCREEN", D2D1::RectF(x0, y, x1, y + 20), WithAlpha(theme.accent, alpha));
        y += 26.0f;
        // Held per group of steps since 0.9.4: a moment, and the user's window comes back right after
        Text(rt, big, v.app.empty() ? std::wstring(L"For a moment") : L"For a moment, in " + v.app, D2D1::RectF(x0, y, x1, y + 24), WithAlpha(theme.text, alpha));
        y += 28.0f;
        Text(rt, body, L"It starts when you pause for a second. Your window comes back right after.",
             D2D1::RectF(x0, y, x1, y + 36), WithAlpha(theme.textDim, alpha));
        y += 48.0f;
        // the pause filling up
        FillRound(rt, D2D1::RectF(x0, y, x1, y + 4), 2.0f, WithAlpha(theme.keycapBg, alpha));
        if (v.wait > 0.0f) FillRound(rt, D2D1::RectF(x0, y, x0 + (x1 - x0) * std::clamp(v.wait, 0.0f, 1.0f), y + 4), 2.0f, WithAlpha(theme.accent, alpha));
    } else {
        Text(rt, label, v.app.empty() ? std::wstring(L"WINCAST IS WORKING") : L"WORKING IN " + upper(v.app), D2D1::RectF(x0, y, x1, y + 20),
             WithAlpha(theme.accent, alpha));
        y += 28.0f;
        if (v.hasPicture) {
            const D2D1_RECT_F box = D2D1::RectF(x0, y, x1, y + kTaskPicH);
            FillRound(rt, box, 8.0f, WithAlpha(theme.keycapBg, alpha));
            if (v.picture) {
                // the whole window, letterboxed in the box
                const D2D1_SIZE_F s = v.picture->GetSize();
                const float bw = box.right - box.left, bh = box.bottom - box.top;
                const float k = s.width > 0 && s.height > 0 ? std::min(bw / s.width, bh / s.height) : 1.0f;
                const float w = s.width * k, h = s.height * k;
                const D2D1_RECT_F dst = D2D1::RectF(box.left + (bw - w) / 2, box.top + (bh - h) / 2, box.left + (bw + w) / 2, box.top + (bh + h) / 2);
                // clipped to the box's round corners
                ID2D1Factory* factory = nullptr;
                rt->GetFactory(&factory);
                ID2D1RoundedRectangleGeometry* clip = nullptr;
                if (factory) factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(box, 8.0f, 8.0f), &clip);
                ID2D1Layer* layer = nullptr;
                if (clip && SUCCEEDED(rt->CreateLayer(nullptr, &layer)))
                    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip), layer);
                rt->DrawBitmap(v.picture, dst, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                if (layer) rt->PopLayer();
                SafeRelease(layer);
                SafeRelease(clip);
                SafeRelease(factory);
            } else {
                Text(rt, line, L"Picture of the app in a moment", D2D1::RectF(x0 + 12, box.top, x1 - 12, box.bottom), WithAlpha(theme.textFaint, alpha));
            }
            StrokeRound(rt, box, 8.0f, WithAlpha(theme.hairline, alpha), 1.0f);
            y += kTaskPicH + 10.0f;
        }
        Text(rt, status, v.status.empty() ? std::wstring(L"Working") : v.status, D2D1::RectF(x0, y, x1, y + 22), WithAlpha(theme.text, alpha));
        y += 22.0f;
        const size_t first = v.steps.size() > 3 ? v.steps.size() - 3 : 0;
        for (size_t i = first; i < v.steps.size(); ++i) {
            Text(rt, line, v.steps[i], D2D1::RectF(x0, y, x1, y + 18), WithAlpha(theme.textDim, alpha));
            y += 18.0f;
        }
    }

    const wchar_t* labels[2] = { v.waiting ? L"Go now" : L"Take over", L"Stop" };
    for (int i = 0; i < 2; ++i) {
        const D2D1_RECT_F r = TaskCardButton(v, i);
        const bool primary = v.waiting && i == 0;
        FillRound(rt, r, 8.0f, WithAlpha(primary ? WithAlpha(theme.accent, 0.22f) : theme.controlBg, alpha));
        if (v.hover == i) FillRound(rt, r, 8.0f, WithAlpha(theme.rowSelected, alpha));
        StrokeRound(rt, r, 8.0f, WithAlpha(primary ? WithAlpha(theme.accent, 0.6f) : theme.controlBorder, alpha), 1.0f);
        Text(rt, button, labels[i], r, WithAlpha(theme.text, alpha));
    }
    SafeRelease(label);
    SafeRelease(big);
    SafeRelease(status);
    SafeRelease(line);
    SafeRelease(body);
    SafeRelease(button);
}

D2D1_SIZE_F HintsSize(size_t items) {
    const size_t rows = (items + 1) / 2;
    return D2D1::SizeF(460.0f + 2 * kCardMargin, 58.0f + 34.0f * static_cast<float>(rows) + 2 * kCardMargin);
}

void DrawHints(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const std::wstring& title,
               const std::vector<HintItem>& items, float alpha) {
    if (alpha <= 0.0f) return;
    const D2D1_SIZE_F size = HintsSize(items.size());
    const D2D1_RECT_F panel = D2D1::RectF(kCardMargin, kCardMargin, size.width - kCardMargin, size.height - kCardMargin);
    Panel(rt, theme, panel, 14.0f, alpha);
    IDWriteTextFormat* head = MakeFormat(dw, 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* label = MakeFormat(dw, 13.0f, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* chip = MakeFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(rt, head, title, D2D1::RectF(panel.left + 18, panel.top + 10, panel.right - 18, panel.top + 40), WithAlpha(theme.text, alpha));
    const float colW = (panel.right - panel.left - 36.0f) / 2.0f;
    for (size_t i = 0; i < items.size(); ++i) {
        const float cx = panel.left + 18.0f + colW * static_cast<float>(i % 2);
        const float cy = panel.top + 48.0f + 34.0f * static_cast<float>(i / 2);
        const D2D1_RECT_F c = D2D1::RectF(cx, cy + 4, cx + 40, cy + 28);
        namespace Pad = Wincast::Engine::Pad;
        const std::wstring& b = items[i].button;
        unsigned face = b == L"A" ? Pad::A : b == L"B" ? Pad::B : b == L"X" ? Pad::X : b == L"Y" ? Pad::Y : 0;
        if (face) {
            FaceBadge(rt, chip, face, b.c_str(), D2D1::Point2F(c.left + 12, (c.top + c.bottom) / 2), 10.0f, alpha);
        } else {
            FillRound(rt, c, 7.0f, WithAlpha(theme.keycapBg, alpha));
            Text(rt, chip, b, c, WithAlpha(theme.keycapText, alpha));
        }
        Text(rt, label, items[i].label, D2D1::RectF(cx + (face ? 30.0f : 50.0f), cy, cx + colW - 6, cy + 32), WithAlpha(theme.hintText, alpha));
    }
    SafeRelease(head);
    SafeRelease(label);
    SafeRelease(chip);
}

void DrawWheel(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const std::vector<std::wstring>& labels, int selected,
               float alpha, const std::wstring& centreText) {
    if (alpha <= 0.0f || labels.empty()) return;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;
    const int n = static_cast<int>(labels.size());
    const float size = WheelSize(labels.size());
    const D2D1_POINT_2F c = D2D1::Point2F(size / 2, size / 2);
    const float outer = size / 2 - 20.0f, inner = 62.0f;
    const float step = 360.0f / static_cast<float>(n);
    // a label may use most of its slice's width at the middle radius, never more than the 8-slice width
    const float labelHalf = std::min(52.0f, 3.14159265f * ((inner + outer) / 2 + 4) / static_cast<float>(n) * 0.92f);
    // the disc
    for (int i = 1; i <= 6; ++i) FillCircle(rt, D2D1::Point2F(c.x, c.y + 3), outer + i * 2.0f, D2D1::ColorF(0, 0, 0, (theme.dark ? 0.07f : 0.035f) * alpha));
    FillCircle(rt, c, outer, WithAlpha(WithAlpha(theme.panelBg, 0.97f), alpha));
    StrokeCircle(rt, c, outer, WithAlpha(theme.panelBorder, alpha), 1.0f);

    IDWriteTextFormat* label = MakeFormat(dw, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (label) label->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    IDWriteTextFormat* centre = MakeFormat(dw, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (centre) centre->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    const float pi = 3.14159265f;
    ID2D1SolidColorBrush* brush = nullptr;
    rt->CreateSolidColorBrush(theme.hairline, &brush);
    for (int i = 0; i < n; ++i) {
        const float a0 = (static_cast<float>(i) * step - step / 2) * pi / 180.0f, a1 = a0 + step * pi / 180.0f;
        auto at = [&](float angle, float r) { return D2D1::Point2F(c.x + std::sin(angle) * r, c.y - std::cos(angle) * r); };
        if (i == selected && brush) {
            ID2D1PathGeometry* wedge = nullptr;
            if (SUCCEEDED(factory->CreatePathGeometry(&wedge))) {
                ID2D1GeometrySink* sink = nullptr;
                if (SUCCEEDED(wedge->Open(&sink))) {
                    sink->BeginFigure(at(a0, inner), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(at(a0, outer - 4));
                    sink->AddArc(D2D1::ArcSegment(at(a1, outer - 4), D2D1::SizeF(outer - 4, outer - 4), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    sink->AddLine(at(a1, inner));
                    sink->AddArc(D2D1::ArcSegment(at(a0, inner), D2D1::SizeF(inner, inner), 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    sink->Release();
                }
                brush->SetColor(WithAlpha(WithAlpha(theme.accent, 0.30f), alpha));
                rt->FillGeometry(wedge, brush);
                wedge->Release();
            }
        }
        if (brush) {
            brush->SetColor(WithAlpha(theme.hairline, alpha));
            rt->DrawLine(at(a0, inner + 4), at(a0, outer - 8), brush, 1.0f);
        }
        const D2D1_POINT_2F mid = at((a0 + a1) / 2, (inner + outer) / 2 + 4);
        Text(rt, label, labels[static_cast<size_t>(i)].empty() ? std::wstring(L"–") : labels[static_cast<size_t>(i)],
             D2D1::RectF(mid.x - labelHalf, mid.y - 22, mid.x + labelHalf, mid.y + 22),
             WithAlpha(i == selected ? theme.text : theme.textDim, alpha));
    }
    StrokeCircle(rt, c, inner, WithAlpha(theme.hairline, alpha), 1.0f);
    const std::wstring hint = !centreText.empty() ? centreText : selected >= 0 ? std::wstring(L"Let go of View") : std::wstring(L"Push the right stick");
    Text(rt, centre, hint, D2D1::RectF(c.x - inner + 8, c.y - 26, c.x + inner - 8, c.y + 26),
         WithAlpha(theme.textFaint, alpha));
    SafeRelease(brush);
    SafeRelease(label);
    SafeRelease(centre);
    factory->Release();
}

D2D1_SIZE_F ToastSize(IDWriteFactory* dw, const std::wstring& text) {
    float w = 240.0f;
    if (IDWriteTextFormat* f = MakeFormat(dw, 13.5f, DWRITE_FONT_WEIGHT_NORMAL)) {
        IDWriteTextLayout* layout = nullptr;
        if (SUCCEEDED(dw->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), f, 600.0f, 40.0f, &layout))) {
            DWRITE_TEXT_METRICS m = {};
            layout->GetMetrics(&m);
            w = m.widthIncludingTrailingWhitespace;
            layout->Release();
        }
        f->Release();
    }
    return D2D1::SizeF(std::min(640.0f, w + 52.0f) + 2 * kCardMargin, 42.0f + 2 * kCardMargin);
}

void DrawToast(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const std::wstring& text, float alpha) {
    if (alpha <= 0.0f) return;
    const D2D1_SIZE_F size = ToastSize(dw, text);
    const D2D1_RECT_F panel = D2D1::RectF(kCardMargin, kCardMargin, size.width - kCardMargin, size.height - kCardMargin);
    Panel(rt, theme, panel, 21.0f, alpha);
    FillCircle(rt, D2D1::Point2F(panel.left + 20, (panel.top + panel.bottom) / 2), 4.0f, WithAlpha(theme.accent, alpha));
    IDWriteTextFormat* f = MakeFormat(dw, 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
    Text(rt, f, text, D2D1::RectF(panel.left + 34, panel.top, panel.right - 14, panel.bottom), WithAlpha(theme.text, alpha));
    SafeRelease(f);
}

D2D1_SIZE_F KeyboardSize() { return D2D1::SizeF(600.0f + 2 * kCardMargin, 330.0f + 2 * kCardMargin); }

void DrawKeyboard(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const KeyboardView& v, float alpha) {
    if (alpha <= 0.0f) return;
    const D2D1_SIZE_F size = KeyboardSize();
    const D2D1_RECT_F panel = D2D1::RectF(kCardMargin, kCardMargin, size.width - kCardMargin, size.height - kCardMargin);
    Panel(rt, theme, panel, 18.0f, alpha);
    IDWriteTextFormat* ch = MakeFormat(dw, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    IDWriteTextFormat* chBig = MakeFormat(dw, 22.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    IDWriteTextFormat* label = MakeFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* sug = MakeFormat(dw, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* badge = MakeFormat(dw, 11.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    IDWriteTextFormat* legend = MakeFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);

    // the circle of groups
    const D2D1_POINT_2F c = D2D1::Point2F(panel.left + 150.0f, panel.top + 145.0f);
    const float ring = 96.0f;
    StrokeCircle(rt, c, ring + 34.0f, WithAlpha(theme.hairline, alpha), 1.0f);
    const float pi = 3.14159265f;
    for (int g = 0; g < 8; ++g) {
        const float a = static_cast<float>(g) * 45.0f * pi / 180.0f;
        const D2D1_POINT_2F gc = D2D1::Point2F(c.x + std::sin(a) * ring, c.y - std::cos(a) * ring);
        const bool on = g == v.selected;
        if (on) FillCircle(rt, gc, 33.0f, WithAlpha(WithAlpha(theme.accent, 0.25f), alpha));
        else FillCircle(rt, gc, 28.0f, WithAlpha(WithAlpha(theme.keycapBg, 0.45f), alpha));
        if (on) StrokeCircle(rt, gc, 33.0f, WithAlpha(theme.accent, alpha), 2.0f);
        const std::wstring& grp = v.groups[g];
        // the four characters around the group's centre: up, right, down, left (the right stick's flicks)
        const float off = on ? 17.0f : 14.0f, box = on ? 20.0f : 16.0f;
        const D2D1_POINT_2F spots[4] = { { gc.x, gc.y - off }, { gc.x + off, gc.y }, { gc.x, gc.y + off }, { gc.x - off, gc.y } };
        for (int k = 0; k < 4 && k < static_cast<int>(grp.size()); ++k) {
            std::wstring s(1, v.shift ? static_cast<wchar_t>(towupper(grp[static_cast<size_t>(k)])) : grp[static_cast<size_t>(k)]);
            Text(rt, on ? chBig : ch, s, D2D1::RectF(spots[k].x - box, spots[k].y - box, spots[k].x + box, spots[k].y + box),
                 WithAlpha(on ? theme.text : theme.textDim, alpha));
        }
    }
    Text(rt, label, v.symbols ? L"SYMBOLS" : (v.shift ? L"CAPITALS" : L"LETTERS"), D2D1::RectF(c.x - 40, c.y - 10, c.x + 40, c.y + 10),
         WithAlpha(theme.textFaint, alpha));

    // suggestions
    const float sx = panel.left + 320.0f;
    Text(rt, label, L"SUGGESTIONS", D2D1::RectF(sx, panel.top + 24, panel.right - 20, panel.top + 44), WithAlpha(theme.textFaint, alpha));
    if (v.suggestions.empty()) {
        Text(rt, legend, v.word.empty() ? std::wstring(L"Start a word") : L"No suggestion for \u201C" + v.word + L"\u201D",
             D2D1::RectF(sx, panel.top + 50, panel.right - 20, panel.top + 74), WithAlpha(theme.textDim, alpha));
    }
    for (size_t i = 0; i < v.suggestions.size() && i < 3; ++i) {
        const float y = panel.top + 50.0f + static_cast<float>(i) * 40.0f;
        const D2D1_RECT_F row = D2D1::RectF(sx, y, panel.right - 20, y + 34);
        if (i == 0) {
            FillRound(rt, row, 9.0f, WithAlpha(WithAlpha(theme.accent, 0.18f), alpha));
            FaceBadge(rt, badge, Wincast::Engine::Pad::X, L"X", D2D1::Point2F(row.left + 16, (row.top + row.bottom) / 2), 10.0f, alpha);
        }
        Text(rt, sug, v.suggestions[i], D2D1::RectF(row.left + 34, row.top, row.right - 8, row.bottom), WithAlpha(i == 0 ? theme.text : theme.textDim, alpha));
    }

    // what the buttons do
    const wchar_t* lines[] = { L"Left stick  pick a group", L"Right stick  flick a character", L"A  space      B  delete",
                               L"X  take the word      Y  symbols", L"RT  capitals      LT  Enter", L"LB / RB  move      Menu  close" };
    for (int i = 0; i < 6; ++i) {
        const float y = panel.top + 178.0f + static_cast<float>(i) * 20.0f;
        Text(rt, legend, lines[i], D2D1::RectF(sx, y, panel.right - 20, y + 20), WithAlpha(theme.hintText, alpha));
    }
    SafeRelease(ch);
    SafeRelease(chBig);
    SafeRelease(label);
    SafeRelease(sug);
    SafeRelease(badge);
    SafeRelease(legend);
}

D2D1_SIZE_F PracticeSize() { return D2D1::SizeF(460.0f + 2 * kCardMargin, 96.0f + 2 * kCardMargin); }

void DrawPractice(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, int step, int total, const std::wstring& text, float alpha) {
    if (alpha <= 0.0f) return;
    const D2D1_SIZE_F size = PracticeSize();
    const D2D1_RECT_F panel = D2D1::RectF(kCardMargin, kCardMargin, size.width - kCardMargin, size.height - kCardMargin);
    Panel(rt, theme, panel, 16.0f, alpha);
    IDWriteTextFormat* label = MakeFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* big = MakeFormat(dw, 16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* hint = MakeFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    Text(rt, label, L"PRACTICE  \u00B7  STEP " + std::to_wstring(step + 1) + L" OF " + std::to_wstring(total),
         D2D1::RectF(panel.left + 20, panel.top + 10, panel.right - 20, panel.top + 30), WithAlpha(theme.accent, alpha));
    Text(rt, big, text, D2D1::RectF(panel.left + 20, panel.top + 32, panel.right - 20, panel.top + 62), WithAlpha(theme.text, alpha));
    // progress dots
    for (int i = 0; i < total; ++i) {
        const D2D1_POINT_2F c = D2D1::Point2F(panel.left + 26.0f + static_cast<float>(i) * 16.0f, panel.bottom - 16.0f);
        if (i <= step) FillCircle(rt, c, 4.0f, WithAlpha(theme.accent, alpha));
        else StrokeCircle(rt, c, 4.0f, WithAlpha(theme.textFaint, alpha), 1.2f);
    }
    Text(rt, hint, L"Menu skips", D2D1::RectF(panel.left + 20, panel.bottom - 26, panel.right - 20, panel.bottom - 6), WithAlpha(theme.textFaint, alpha));
    SafeRelease(label);
    SafeRelease(big);
    SafeRelease(hint);
}

D2D1_SIZE_F SwitcherSize(size_t items) {
    const size_t visible = std::clamp<size_t>(items, 1, kSwitchVisible);
    const float w = static_cast<float>(visible) * kSwitchTile + static_cast<float>(visible - 1) * kSwitchGap + 40.0f;
    const float h = 20.0f + kSwitchTile + 12.0f + 26.0f + 22.0f + 14.0f;
    return D2D1::SizeF(std::max(w, 360.0f) + 2 * kCardMargin, h + 2 * kCardMargin);
}

void DrawSwitcher(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ThemeColors& theme, const std::vector<SwitcherItem>& items,
                  int selected, float alpha) {
    if (alpha <= 0.0f || items.empty()) return;
    const D2D1_SIZE_F size = SwitcherSize(items.size());
    const D2D1_RECT_F panel = D2D1::RectF(kCardMargin, kCardMargin, size.width - kCardMargin, size.height - kCardMargin);
    Panel(rt, theme, panel, 16.0f, alpha);
    IDWriteTextFormat* app = MakeFormat(dw, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    IDWriteTextFormat* letter = MakeFormat(dw, 24.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    IDWriteTextFormat* title = MakeFormat(dw, 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    IDWriteTextFormat* hint = MakeFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);

    const size_t n = items.size();
    const size_t visible = std::min(n, kSwitchVisible);
    const int sel = std::clamp(selected, 0, static_cast<int>(n) - 1);
    const size_t first = static_cast<size_t>(std::clamp(sel - static_cast<int>(visible / 2), 0, static_cast<int>(n - visible)));
    const float rowW = static_cast<float>(visible) * kSwitchTile + static_cast<float>(visible - 1) * kSwitchGap;
    const float x0 = (panel.left + panel.right - rowW) / 2.0f, y0 = panel.top + 20.0f;
    for (size_t k = 0; k < visible; ++k) {
        const size_t i = first + k;
        const auto& it = items[i];
        const D2D1_RECT_F tile = D2D1::RectF(x0 + static_cast<float>(k) * (kSwitchTile + kSwitchGap), y0,
                                             x0 + static_cast<float>(k) * (kSwitchTile + kSwitchGap) + kSwitchTile, y0 + kSwitchTile);
        const bool on = static_cast<int>(i) == sel;
        FillRound(rt, tile, 12.0f, on ? WithAlpha(WithAlpha(theme.accent, 0.22f), alpha) : WithAlpha(WithAlpha(theme.keycapBg, 0.55f), alpha));
        if (on) StrokeRound(rt, tile, 12.0f, WithAlpha(theme.accent, alpha), 2.0f);
        const D2D1_POINT_2F c = D2D1::Point2F((tile.left + tile.right) / 2.0f, tile.top + 42.0f);
        if (it.icon) {
            rt->DrawBitmap(it.icon, D2D1::RectF(c.x - 24, c.y - 24, c.x + 24, c.y + 24), alpha);
        } else {
            // a letter tile in a colour that stays the same for each app
            unsigned h = 2166136261u;
            for (wchar_t ch : it.app) h = (h ^ static_cast<unsigned>(ch)) * 16777619u;
            const float hue = static_cast<float>(h % 360) / 60.0f;
            const float x = 1.0f - std::fabs(std::fmod(hue, 2.0f) - 1.0f);
            float r = 0, g = 0, b = 0;
            switch (static_cast<int>(hue)) { case 0: r = 1; g = x; break; case 1: r = x; g = 1; break; case 2: g = 1; b = x; break;
                                             case 3: g = x; b = 1; break; case 4: r = x; b = 1; break; default: r = 1; b = x; break; }
            FillCircle(rt, c, 24.0f, D2D1::ColorF(0.25f + r * 0.5f, 0.25f + g * 0.5f, 0.25f + b * 0.5f, alpha));
            const std::wstring first1 = it.app.empty() ? std::wstring(L"?") : std::wstring(1, static_cast<wchar_t>(towupper(it.app[0])));
            Text(rt, letter, first1, D2D1::RectF(c.x - 24, c.y - 24, c.x + 24, c.y + 24), D2D1::ColorF(1, 1, 1, alpha));
        }
        std::wstring name = it.app.empty() ? it.title : it.app;
        if (!name.empty()) name[0] = static_cast<wchar_t>(towupper(name[0]));
        Text(rt, app, name, D2D1::RectF(tile.left + 6, tile.top + 74, tile.right - 6, tile.bottom - 8), WithAlpha(on ? theme.text : theme.textDim, alpha));
    }
    const float ty = y0 + kSwitchTile + 12.0f;
    Text(rt, title, items[static_cast<size_t>(sel)].title, D2D1::RectF(panel.left + 20, ty, panel.right - 20, ty + 26), WithAlpha(theme.text, alpha));
    Text(rt, hint, std::to_wstring(sel + 1) + L" of " + std::to_wstring(n) + L"   \u00B7   let go of LB to switch   \u00B7   B cancels",
         D2D1::RectF(panel.left + 20, ty + 26, panel.right - 20, ty + 48), WithAlpha(theme.textFaint, alpha));
    SafeRelease(app);
    SafeRelease(letter);
    SafeRelease(title);
    SafeRelease(hint);
}

void DrawHopRing(ID2D1RenderTarget* rt, const ThemeColors& theme, D2D1_SIZE_F size, float alpha) {
    if (alpha <= 0.0f) return;
    const D2D1_RECT_F r = D2D1::RectF(kRingPad - 3.0f, kRingPad - 3.0f, size.width - kRingPad + 3.0f, size.height - kRingPad + 3.0f);
    // a soft glow, then the ring
    for (int i = 3; i >= 1; --i) {
        const float g = static_cast<float>(i) * 2.0f;
        StrokeRound(rt, D2D1::RectF(r.left - g, r.top - g, r.right + g, r.bottom + g), 8.0f + g, WithAlpha(WithAlpha(theme.accent, 0.12f), alpha), 2.0f);
    }
    StrokeRound(rt, r, 8.0f, WithAlpha(theme.accent, alpha), 3.0f);
}

void DrawPointerRing(ID2D1RenderTarget* rt, const ThemeColors& theme, float alpha) {
    if (alpha <= 0.0f) return;
    const D2D1_POINT_2F c = D2D1::Point2F(kPointerRing / 2, kPointerRing / 2);
    FillCircle(rt, c, kPointerRing / 2 - 6, WithAlpha(WithAlpha(theme.accent, 0.10f), alpha));
    StrokeCircle(rt, c, kPointerRing / 2 - 6, WithAlpha(theme.accent, alpha), 3.0f);
    StrokeCircle(rt, c, kPointerRing / 2 - 3, D2D1::ColorF(0, 0, 0, 0.25f * alpha), 1.0f);
}

} // namespace Wincast::UI::PadVisuals
