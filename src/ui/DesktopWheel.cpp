#include "ui/DesktopWheel.h"
#include "ui/PadOverlay.h"
#include "engine/ActionRunner.h"
#include "engine/Actions.h"
#include "engine/Wheel.h"
#include "hotkey/HotkeyRules.h"
#include "hotkey/KeyboardHook.h"
#include "Config.h"
#include "utils/Log.h"
#include <cmath>
#include <string>
#include <vector>

namespace Wincast::UI::DesktopWheel {

namespace {
namespace W = Engine::Wheel;

constexpr double kDeadRadiusDip = 30.0;   // the centre: no slice, letting go here cancels
constexpr ULONGLONG kMaxOpenMs = 60000;   // a key-up Windows never delivered: give up
constexpr ULONGLONG kMaxWaitMs = 1500;    // after letting go, how long to wait for the modifiers to come up

struct State {
    bool open = false;
    HWND wnd = nullptr;
    UINT_PTR timer = 0;
    std::vector<std::wstring> ids;
    std::vector<std::wstring> labels;
    std::wstring centre;
    POINT anchor = {};
    POINT lastCursor = {};
    int selected = -1;
    UINT mods = 0;                 // the shortcut's modifiers (for the missed-key-up check)
    ULONGLONG openedAt = 0;
    int modsUpTicks = 0;
    std::wstring pending;          // let go: runs once the modifiers are up
    ULONGLONG pendingSince = 0;
} g;

bool AnyModifierHeld() {
    for (int vk : { VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN })
        if (GetAsyncKeyState(vk) & 0x8000) return true;
    return false;
}

bool ShortcutModsHeld() {
    if ((g.mods & Hotkey::kModCtrl) && (GetAsyncKeyState(VK_CONTROL) & 0x8000)) return true;
    if ((g.mods & Hotkey::kModAlt) && (GetAsyncKeyState(VK_MENU) & 0x8000)) return true;
    if ((g.mods & Hotkey::kModShift) && (GetAsyncKeyState(VK_SHIFT) & 0x8000)) return true;
    if ((g.mods & Hotkey::kModWin) && ((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000))) return true;
    return false;
}

void Show() {
    PadOverlay::ShowWheel(g.labels, g.selected, g.centre, &g.anchor);
}

void StopTimerIfIdle() {
    if (!g.open && g.pending.empty() && g.wnd) KillTimer(g.wnd, g.timer);
}

void Select(int slice) {
    if (slice == g.selected) return;
    g.selected = slice;
    Show();
}
} // namespace

bool IsOpen() { return g.open; }

void Open(HWND wnd, UINT_PTR timerId) {
    const auto& cfg = ConfigManager::Instance().GetConfig();
    if (!cfg.desktopWheelEnabled) return;
    const int slices = W::ClampSlices(cfg.desktopWheelSlices);
    g.ids = W::DesktopSlices(cfg.desktopWheel, slices);
    g.labels.clear();
    for (const auto& id : g.ids) g.labels.push_back(id.empty() ? std::wstring() : Engine::Actions::Title(id));
    UINT vk = 0;
    g.mods = 0;
    Hotkey::ParseChord(cfg.desktopWheelKeys, g.mods, vk);
    g.centre = L"Release " + Hotkey::FormatChord(g.mods, vk);
    GetCursorPos(&g.anchor);
    g.lastCursor = g.anchor;
    g.selected = -1;
    g.open = true;
    g.openedAt = GetTickCount64();
    g.modsUpTicks = 0;
    g.pending.clear();
    g.wnd = wnd;
    g.timer = timerId;
    Show();
    SetTimer(wnd, timerId, 16, nullptr);
}

void OnKey(UINT vk) {
    if (!g.open) return;
    const int n = static_cast<int>(g.ids.size());
    if (vk == VK_ESCAPE) { Cancel(); return; }
    if (vk == VK_RETURN) { Release(); return; }
    int digit = -1;
    if (vk >= '1' && vk <= '9') digit = static_cast<int>(vk - '1');
    else if (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9) digit = static_cast<int>(vk - VK_NUMPAD1);
    if (digit >= 0) {   // a number runs that slice straight away
        if (digit < n) { g.selected = digit; Release(); }
        return;
    }
    Select(W::SliceForArrow(g.selected, n, static_cast<int>(vk)));
}

void Release() {
    if (!g.open) return;
    g.open = false;
    PadOverlay::HideWheel();
    if (g.selected >= 0 && g.selected < static_cast<int>(g.ids.size()) && !g.ids[static_cast<size_t>(g.selected)].empty()) {
        g.pending = g.ids[static_cast<size_t>(g.selected)];
        g.pendingSince = GetTickCount64();
        Tick();   // runs now if nothing is held
    }
    StopTimerIfIdle();
}

void Cancel() {
    if (!g.open) return;
    g.open = false;
    PadOverlay::HideWheel();
    StopTimerIfIdle();
}

void Tick() {
    const ULONGLONG now = GetTickCount64();
    if (!g.pending.empty()) {
        // the shortcut's Ctrl / Alt must be up first, or a chord slice would reach the app as Ctrl+Alt+<chord>
        if (!AnyModifierHeld() || now - g.pendingSince > kMaxWaitMs) {
            const std::wstring id = std::move(g.pending);
            g.pending.clear();
            if (!Engine::ActionRunner::RunOnce(id)) Log::Info("wheel", L"nothing ran for " + id);
        }
    }
    if (g.open) {
        // a key-up Windows never delivered (the shortcut's modifiers are no longer down): treat it as letting go
        if (!ShortcutModsHeld()) {
            if (++g.modsUpTicks >= 3) { Hotkey::KeyboardHook::Instance().ResetWheel(); Release(); }
        } else {
            g.modsUpTicks = 0;
        }
        if (g.open && now - g.openedAt > kMaxOpenMs) { Hotkey::KeyboardHook::Instance().ResetWheel(); Cancel(); }
    }
    if (g.open) {
        POINT pt;
        if (GetCursorPos(&pt) && (pt.x != g.lastCursor.x || pt.y != g.lastCursor.y)) {
            g.lastCursor = pt;   // only a moving mouse changes the slice, so an arrow-key choice stays
            const double scale = GetDpiForSystem() / 96.0;
            Select(W::SliceAt(pt.x - g.anchor.x, pt.y - g.anchor.y, static_cast<int>(g.ids.size()), kDeadRadiusDip * scale));
        }
    }
    StopTimerIfIdle();
}

} // namespace Wincast::UI::DesktopWheel
