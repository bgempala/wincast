#include "ui/Tour.h"
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace Wincast::UI::Tour {

std::wstring ChordTitle(const std::wstring& chord) {
    std::wstring out;
    bool start = true;
    for (wchar_t c : chord) {
        if (c == L'+') { out += L'+'; start = true; continue; }
        out += start ? static_cast<wchar_t>(std::towupper(c)) : c;
        start = false;
    }
    return out;
}

std::vector<Page> Pages(const AppConfig& cfg, bool replay) {
    const std::wstring open = cfg.activationKey.empty() ? std::wstring(L"Win") : cfg.activationKey;
    const std::wstring openSay = open == L"Win" ? std::wstring(L"Tap the Windows key") : L"Press " + open;
    std::vector<Page> p;
    p.push_back({ Scene::Hello, L"Meet Wincast",
                  L"One key for everything on your PC. " + openSay + L", type what you want and press Enter: an app, a file, a setting, a sum.",
                  open });
    p.push_back({ Scene::Search, L"Find anything as you type",
                  L"Apps and files, Windows settings, a calculator, currency and the web, in one list. Ctrl+K shows everything you can do with a result.",
                  L"Ctrl+K" });
    p.push_back({ Scene::Ai, L"Ask, and it gets done",
                  L"Press Tab to ask the AI, on this PC or with your own key. It can open apps, change settings and work with files, "
                  L"and asks before anything it can't undo.",
                  L"Tab" });
    {
        std::wstring body = L"Select text in any app";
        body += cfg.writingHotkey.empty() ? std::wstring(L" and open Writing tools") : L" and press " + cfg.writingHotkey;
        body += L" to rewrite, shorten or translate it.";
        if (!cfg.ocrHotkey.empty()) body += L" " + cfg.ocrHotkey + L" reads text straight off the screen.";
        p.push_back({ Scene::Writing, L"Write and read anywhere", body, cfg.writingHotkey });
    }
    {
        std::wstring body;
        if (cfg.clipboardHistory && !cfg.clipboardHotkey.empty()) body = cfg.clipboardHotkey + L" brings back anything you copied. ";
        else body = L"Clipboard history keeps what you copy, when you turn it on. ";
        body += L"Snippets like :sig expand anywhere, and Alt+Win+arrows snaps a window to a side or corner.";
        p.push_back({ Scene::Clipboard, L"Your clipboard and windows", body, cfg.clipboardHistory ? cfg.clipboardHotkey : std::wstring() });
    }
    {
        const std::wstring chord = ChordTitle(cfg.desktopWheelKeys.empty() ? std::wstring(L"ctrl+alt+space") : cfg.desktopWheelKeys);
        p.push_back({ Scene::Wheel, L"Your actions on a wheel",
                      L"Hold " + chord + L", move the mouse towards a slice and let go. Put your favourite actions on it in Settings > Wheel.",
                      cfg.desktopWheelEnabled ? chord : std::wstring() });
    }
    p.push_back({ Scene::Controller, L"Or pick up a controller",
                  L"Connect an Xbox-style controller and Wincast asks before it takes over. The left stick moves the pointer, A clicks, "
                  L"and holding LB switches apps. Games keep their controller.",
                  L"View+Menu" });
    if (replay) {
        p.push_back({ Scene::Ready, L"That's the tour",
                      L"Everything here can be changed in Settings. Type “tour” in Wincast any time to see it again.", L"" });
    } else {
        p.push_back({ Scene::Ready, L"Let's set it up",
                      L"Four quick choices: how to open Wincast, the AI, what stays on this PC, and starting with Windows. "
                      L"Nothing changes how Windows behaves until you say so.",
                      L"" });
    }
    return p;
}

double LoopSeconds(Scene scene) {
    switch (scene) {
        case Scene::Hello: return 9.6;        // four words typed, 2.4 s each
        case Scene::Search: return 5.0;
        case Scene::Ai: return 6.5;
        case Scene::Writing: return 6.0;
        case Scene::Clipboard: return 5.0;
        case Scene::Wheel: return 6.4;
        case Scene::Controller: return 6.0;
        default: return 4.0;
    }
}

double RestSeconds(Scene scene) {
    switch (scene) {
        case Scene::Hello: return 2.0;
        case Scene::Search: return 2.6;
        case Scene::Ai: return 5.0;
        case Scene::Writing: return 4.0;
        case Scene::Clipboard: return 3.5;
        case Scene::Wheel: return 2.6;
        case Scene::Controller: return 1.2;
        default: return 3.5;
    }
}

float Phase(double t, double start, double length) {
    if (length <= 0.0) return t >= start ? 1.0f : 0.0f;
    const double x = std::clamp((t - start) / length, 0.0, 1.0);
    const double inv = 1.0 - x;
    return static_cast<float>(1.0 - inv * inv * inv);   // ease out
}

double LoopTime(double t, Scene scene) {
    const double loop = LoopSeconds(scene);
    if (t < 0.0) return 0.0;
    return std::fmod(t, loop);
}

} // namespace Wincast::UI::Tour
