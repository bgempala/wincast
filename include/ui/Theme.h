#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#ifdef DrawText
#undef DrawText
#endif

#include <d2d1.h>

namespace Wincast::UI {

// "Graphite": neutral glass, one quiet accent (the Windows accent colour), hairlines instead of boxes.
// Colours with alpha are drawn over the window tint, so they work over the frosted backdrop and the solid one.
struct ThemeColors {
    bool dark = true;
    bool solid = false;          // never drawn on the frosted backdrop (high contrast: legibility first)
    bool festive = false;        // a Christmas theme: snow and fairy lights may be drawn over it (Settings > Appearance)

    D2D1_COLOR_F windowBg;       // solid background (no frosted backdrop)
    D2D1_COLOR_F windowTint;     // laid over the frosted backdrop Windows draws behind the window
    D2D1_COLOR_F border;         // window edge (DWM border colour, or drawn when Windows doesn't draw one)
    D2D1_COLOR_F hairline;       // separators
    D2D1_COLOR_F text;
    D2D1_COLOR_F textDim;        // subtitles, hints
    D2D1_COLOR_F textFaint;      // result type labels, section labels
    D2D1_COLOR_F placeholder;
    D2D1_COLOR_F accent;         // caret, switches, focus
    D2D1_COLOR_F onAccent;       // switch knob on the accent
    D2D1_COLOR_F selectionBg;    // selected text

    D2D1_COLOR_F rowHover;
    D2D1_COLOR_F rowSelected;    // the one mark of the selected row: a soft fill

    D2D1_COLOR_F icon;           // symbol icons (Segoe Fluent Icons)
    D2D1_COLOR_F keycapBg;
    D2D1_COLOR_F keycapText;
    D2D1_COLOR_F hintText;       // "Open", "Actions" next to keycaps

    D2D1_COLOR_F panelBg;        // Ctrl+K actions panel
    D2D1_COLOR_F panelBorder;
    D2D1_COLOR_F shadow;

    D2D1_COLOR_F bubbleBg;       // your messages in the chat
    D2D1_COLOR_F codeBg;
    D2D1_COLOR_F codeBorder;

    D2D1_COLOR_F cardBg;         // settings groups
    D2D1_COLOR_F cardBorder;
    D2D1_COLOR_F controlBg;      // value boxes, input fields
    D2D1_COLOR_F controlBorder;
    D2D1_COLOR_F segmentTrack;
    D2D1_COLOR_F segmentOn;
    D2D1_COLOR_F switchOffRing;
    D2D1_COLOR_F switchOffKnob;
    D2D1_COLOR_F sidebarBg;

    D2D1_COLOR_F success;
    D2D1_COLOR_F warning;
    D2D1_COLOR_F danger;

    static D2D1_COLOR_F Rgb(int r, int g, int b, float a = 1.0f) {
        return D2D1::ColorF(static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, a);
    }

    static ThemeColors Dark(const D2D1_COLOR_F* accent = nullptr) {
        ThemeColors t;
        t.dark = true;
        t.windowBg      = Rgb(32, 32, 35);
        t.windowTint    = Rgb(30, 30, 33, 0.62f);
        t.border        = Rgb(60, 60, 65);
        t.hairline      = Rgb(255, 255, 255, 0.07f);
        t.text          = Rgb(240, 240, 242);
        t.textDim       = Rgb(160, 160, 167);
        t.textFaint     = Rgb(141, 141, 148);
        t.placeholder   = Rgb(138, 138, 144);
        t.accent        = accent ? *accent : Rgb(138, 180, 255);
        t.onAccent      = Rgb(27, 27, 30);
        t.selectionBg   = D2D1::ColorF(t.accent.r, t.accent.g, t.accent.b, 0.35f);
        t.rowHover      = Rgb(255, 255, 255, 0.035f);
        t.rowSelected   = Rgb(255, 255, 255, 0.085f);
        t.icon          = Rgb(200, 200, 205);
        t.keycapBg      = Rgb(255, 255, 255, 0.09f);
        t.keycapText    = Rgb(216, 216, 221);
        t.hintText      = Rgb(196, 196, 201);
        t.panelBg       = Rgb(44, 44, 48);
        t.panelBorder   = Rgb(255, 255, 255, 0.10f);
        t.shadow        = Rgb(0, 0, 0, 0.10f);
        t.bubbleBg      = Rgb(255, 255, 255, 0.085f);
        t.codeBg        = Rgb(0, 0, 0, 0.30f);
        t.codeBorder    = Rgb(255, 255, 255, 0.06f);
        t.cardBg        = Rgb(255, 255, 255, 0.04f);
        t.cardBorder    = Rgb(255, 255, 255, 0.06f);
        t.controlBg     = Rgb(255, 255, 255, 0.06f);
        t.controlBorder = Rgb(255, 255, 255, 0.09f);
        t.segmentTrack  = Rgb(0, 0, 0, 0.25f);
        t.segmentOn     = Rgb(255, 255, 255, 0.13f);
        t.switchOffRing = Rgb(255, 255, 255, 0.55f);
        t.switchOffKnob = Rgb(207, 207, 212);
        t.sidebarBg     = Rgb(255, 255, 255, 0.02f);
        t.success       = Rgb(127, 209, 160);
        t.warning       = Rgb(240, 192, 96);
        t.danger        = Rgb(255, 138, 128);
        return t;
    }

    static ThemeColors Light(const D2D1_COLOR_F* accent = nullptr) {
        ThemeColors t;
        t.dark = false;
        t.windowBg      = Rgb(247, 247, 248);
        t.windowTint    = Rgb(250, 250, 251, 0.66f);
        t.border        = Rgb(214, 214, 218);
        t.hairline      = Rgb(0, 0, 0, 0.08f);
        t.text          = Rgb(27, 27, 31);
        t.textDim       = Rgb(90, 90, 98);
        t.textFaint     = Rgb(104, 104, 112);
        t.placeholder   = Rgb(128, 128, 136);
        t.accent        = accent ? *accent : Rgb(36, 89, 209);
        t.onAccent      = Rgb(255, 255, 255);
        t.selectionBg   = D2D1::ColorF(t.accent.r, t.accent.g, t.accent.b, 0.25f);
        t.rowHover      = Rgb(0, 0, 0, 0.028f);
        t.rowSelected   = Rgb(0, 0, 0, 0.06f);
        t.icon          = Rgb(58, 58, 64);
        t.keycapBg      = Rgb(0, 0, 0, 0.06f);
        t.keycapText    = Rgb(58, 58, 64);
        t.hintText      = Rgb(70, 70, 78);
        t.panelBg       = Rgb(252, 252, 253);
        t.panelBorder   = Rgb(0, 0, 0, 0.10f);
        t.shadow        = Rgb(0, 0, 0, 0.035f);
        t.bubbleBg      = Rgb(0, 0, 0, 0.055f);
        t.codeBg        = Rgb(0, 0, 0, 0.04f);
        t.codeBorder    = Rgb(0, 0, 0, 0.07f);
        t.cardBg        = Rgb(255, 255, 255, 0.70f);
        t.cardBorder    = Rgb(0, 0, 0, 0.07f);
        t.controlBg     = Rgb(255, 255, 255, 0.85f);
        t.controlBorder = Rgb(0, 0, 0, 0.11f);
        t.segmentTrack  = Rgb(0, 0, 0, 0.05f);
        t.segmentOn     = Rgb(255, 255, 255, 1.0f);
        t.switchOffRing = Rgb(0, 0, 0, 0.55f);
        t.switchOffKnob = Rgb(90, 90, 98);
        t.sidebarBg     = Rgb(0, 0, 0, 0.02f);
        t.success       = Rgb(31, 122, 69);
        t.warning       = Rgb(154, 103, 0);
        t.danger        = Rgb(196, 56, 43);
        return t;
    }

    static COLORREF ToColorRef(const D2D1_COLOR_F& c) {
        return RGB(static_cast<int>(c.r * 255.0f + 0.5f), static_cast<int>(c.g * 255.0f + 0.5f), static_cast<int>(c.b * 255.0f + 0.5f));
    }
};

} // namespace Wincast::UI
