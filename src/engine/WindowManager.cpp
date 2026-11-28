#include "engine/WindowManager.h"
#include "utils/StringUtil.h"
#include "Config.h"
#include <dwmapi.h>
#include <algorithm>

#pragma comment(lib, "dwmapi.lib")

namespace Wincast::Engine {

WindowManager& WindowManager::Instance() {
    static WindowManager s_instance;
    return s_instance;
}

WindowManager::WindowManager() {}

void WindowManager::SetTargetWindow(HWND hwnd) {
    if (hwnd && IsWindow(hwnd)) {
        m_targetWindow = hwnd;
    }
}

void WindowManager::SnapToRect(HWND hwnd, const RECT& targetRect) {
    if (!hwnd || !IsWindow(hwnd)) return;

    // Restore if maximized or minimized
    WINDOWPLACEMENT wp = { sizeof(wp) };
    GetWindowPlacement(hwnd, &wp);
    if (wp.showCmd == SW_SHOWMAXIMIZED || wp.showCmd == SW_SHOWMINIMIZED) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    // Determine invisible border offsets using DwmGetWindowAttribute
    RECT frameBounds = { 0 };
    RECT winRect = { 0 };
    GetWindowRect(hwnd, &winRect);

    int leftBorder = 0, rightBorder = 0, topBorder = 0, bottomBorder = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frameBounds, sizeof(frameBounds)))) {
        leftBorder = frameBounds.left - winRect.left;
        rightBorder = winRect.right - frameBounds.right;
        topBorder = frameBounds.top - winRect.top;
        bottomBorder = winRect.bottom - frameBounds.bottom;
    }

    int targetW = targetRect.right - targetRect.left;
    int targetH = targetRect.bottom - targetRect.top;

    int adjX = targetRect.left - leftBorder;
    int adjY = targetRect.top - topBorder;
    int adjW = targetW + leftBorder + rightBorder;
    int adjH = targetH + topBorder + bottomBorder;

    SetWindowPos(hwnd, nullptr, adjX, adjY, adjW, adjH, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

RECT WindowManager::ApplyGaps(RECT dest, const RECT& work, int gap, int edge) {
    gap = std::clamp(gap, 0, 64);
    edge = std::clamp(edge, 0, 64);
    if (gap == 0 && edge == 0) return dest;
    const int half = gap / 2;
    const int otherHalf = gap - half;
    dest.left += dest.left <= work.left ? edge : otherHalf;
    dest.top += dest.top <= work.top ? edge : otherHalf;
    dest.right -= dest.right >= work.right ? edge : half;
    dest.bottom -= dest.bottom >= work.bottom ? edge : half;
    // never collapse a window
    if (dest.right - dest.left < 120) dest.right = dest.left + 120;
    if (dest.bottom - dest.top < 80) dest.bottom = dest.top + 80;
    return dest;
}

double WindowManager::CycleFraction(int step) {
    switch (((step % 3) + 3) % 3) {
        case 1: return 2.0 / 3.0;
        case 2: return 1.0 / 3.0;
        default: return 0.5;
    }
}

bool WindowManager::TryParsePosition(const std::wstring& text, WindowSnapType& out) {
    static const std::pair<const wchar_t*, WindowSnapType> table[] = {
        { L"left", WindowSnapType::LeftHalf },       { L"right", WindowSnapType::RightHalf },
        { L"top", WindowSnapType::TopHalf },         { L"bottom", WindowSnapType::BottomHalf },
        { L"maximize", WindowSnapType::Maximize },   { L"max", WindowSnapType::Maximize },
        { L"fullscreen", WindowSnapType::Maximize }, { L"minimize", WindowSnapType::Minimize },
        { L"min", WindowSnapType::Minimize },        { L"center", WindowSnapType::Center },
        { L"restore", WindowSnapType::Restore },
        { L"left third", WindowSnapType::LeftThird }, { L"first third", WindowSnapType::LeftThird },
        { L"center third", WindowSnapType::CenterThird }, { L"middle third", WindowSnapType::CenterThird },
        { L"right third", WindowSnapType::RightThird }, { L"last third", WindowSnapType::RightThird },
        { L"left two thirds", WindowSnapType::LeftTwoThirds }, { L"right two thirds", WindowSnapType::RightTwoThirds },
        { L"top left", WindowSnapType::TopLeftQuarter }, { L"top right", WindowSnapType::TopRightQuarter },
        { L"bottom left", WindowSnapType::BottomLeftQuarter }, { L"bottom right", WindowSnapType::BottomRightQuarter },
        { L"almost maximize", WindowSnapType::AlmostMaximize }, { L"reasonable size", WindowSnapType::ReasonableSize },
        { L"next display", WindowSnapType::NextDisplay }, { L"next monitor", WindowSnapType::NextDisplay },
        { L"previous display", WindowSnapType::PreviousDisplay }, { L"previous monitor", WindowSnapType::PreviousDisplay },
        { L"always on top", WindowSnapType::ToggleOnTop }, { L"on top", WindowSnapType::ToggleOnTop },
    };
    std::wstring key = Util::ToLowerW(Util::TrimW(text));
    for (const auto& [name, type] : table) {
        if (key == name) { out = type; return true; }
    }
    return false;
}

bool WindowManager::SnapWindow(WindowSnapType type, HWND specificHwnd) {
    HWND hwnd = specificHwnd;
    if (!hwnd || !IsWindow(hwnd)) {
        HWND fg = GetForegroundWindow();
        if (fg && IsWindow(fg)) {
            wchar_t fgClass[256] = { 0 };
            GetClassNameW(fg, fgClass, 255);
            if (wcscmp(fgClass, L"WincastMainWindowClass") == 0 && m_targetWindow && IsWindow(m_targetWindow)) {
                hwnd = m_targetWindow;
            } else {
                hwnd = fg;
            }
        } else {
            hwnd = m_targetWindow;
        }
    }
    if (!hwnd || !IsWindow(hwnd)) return false;

    // If minimized or shell/desktop window, skip
    wchar_t className[256] = { 0 };
    GetClassNameW(hwnd, className, 255);
    if (wcscmp(className, L"Progman") == 0 || wcscmp(className, L"Shell_TrayWnd") == 0) {
        return false;
    }

    if (type == WindowSnapType::Maximize) {
        ShowWindow(hwnd, SW_MAXIMIZE);
        return true;
    }
    if (type == WindowSnapType::Minimize) {
        ShowWindow(hwnd, SW_MINIMIZE);
        return true;
    }
    if (type == WindowSnapType::Restore) {
        ShowWindow(hwnd, SW_RESTORE);
        return true;
    }
    if (type == WindowSnapType::ToggleOnTop) {
        const bool onTop = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        return SetWindowPos(hwnd, onTop ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE;
    }

    HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoW(hMon, &mi)) return false;

    RECT rcWork = mi.rcWork;
    int workW = rcWork.right - rcWork.left;
    int workH = rcWork.bottom - rcWork.top;

    RECT dest = rcWork;

    if (type == WindowSnapType::NextDisplay || type == WindowSnapType::PreviousDisplay) {
        // Same place and proportions on the next monitor (left to right, wrapping round)
        std::vector<RECT> works;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM lp) -> BOOL {
            MONITORINFO info = { sizeof(info) };
            if (GetMonitorInfoW(m, &info)) reinterpret_cast<std::vector<RECT>*>(lp)->push_back(info.rcWork);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&works));
        if (works.size() < 2) return false;
        std::sort(works.begin(), works.end(), [](const RECT& a, const RECT& b) { return a.left != b.left ? a.left < b.left : a.top < b.top; });
        size_t cur = 0;
        for (size_t i = 0; i < works.size(); ++i) if (EqualRect(&works[i], &rcWork)) cur = i;
        const size_t next = type == WindowSnapType::NextDisplay ? (cur + 1) % works.size() : (cur + works.size() - 1) % works.size();
        const bool wasMax = IsZoomed(hwnd) != FALSE;
        RECT frame = {};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) GetWindowRect(hwnd, &frame);
        const RECT& to = works[next];
        const double sx = static_cast<double>(to.right - to.left) / std::max(1, workW);
        const double sy = static_cast<double>(to.bottom - to.top) / std::max(1, workH);
        dest.left = to.left + static_cast<LONG>((frame.left - rcWork.left) * sx);
        dest.top = to.top + static_cast<LONG>((frame.top - rcWork.top) * sy);
        dest.right = dest.left + static_cast<LONG>((frame.right - frame.left) * sx);
        dest.bottom = dest.top + static_cast<LONG>((frame.bottom - frame.top) * sy);
        SnapToRect(hwnd, dest);
        if (wasMax) ShowWindow(hwnd, SW_MAXIMIZE);
        return true;
    }

    const int third = workW / 3;
    switch (type) {
        case WindowSnapType::LeftThird: dest.right = rcWork.left + third; break;
        case WindowSnapType::CenterThird: dest.left = rcWork.left + third; dest.right = rcWork.left + 2 * third; break;
        case WindowSnapType::RightThird: dest.left = rcWork.right - third; break;
        case WindowSnapType::LeftTwoThirds: dest.right = rcWork.left + 2 * third; break;
        case WindowSnapType::RightTwoThirds: dest.left = rcWork.right - 2 * third; break;
        case WindowSnapType::TopLeftQuarter: dest.right = rcWork.left + workW / 2; dest.bottom = rcWork.top + workH / 2; break;
        case WindowSnapType::TopRightQuarter: dest.left = rcWork.left + workW / 2; dest.bottom = rcWork.top + workH / 2; break;
        case WindowSnapType::BottomLeftQuarter: dest.right = rcWork.left + workW / 2; dest.top = rcWork.top + workH / 2; break;
        case WindowSnapType::BottomRightQuarter: dest.left = rcWork.left + workW / 2; dest.top = rcWork.top + workH / 2; break;
        case WindowSnapType::AlmostMaximize:
        case WindowSnapType::ReasonableSize: {
            int w = static_cast<int>(workW * (type == WindowSnapType::AlmostMaximize ? 0.9 : 0.6));
            int h = static_cast<int>(workH * (type == WindowSnapType::AlmostMaximize ? 0.9 : 0.6));
            if (type == WindowSnapType::ReasonableSize) { w = std::min(w, 1025); h = std::min(h, 900); }
            dest.left = rcWork.left + (workW - w) / 2;
            dest.top = rcWork.top + (workH - h) / 2;
            dest.right = dest.left + w;
            dest.bottom = dest.top + h;
            break;
        }
        default: break;
    }
    const auto& cfg = ConfigManager::Instance().GetConfig();
    if (type >= WindowSnapType::LeftThird && type <= WindowSnapType::ReasonableSize) {
        const bool tiled = type < WindowSnapType::AlmostMaximize;   // thirds and quarters sit next to other windows
        SnapToRect(hwnd, tiled ? ApplyGaps(dest, rcWork, cfg.snapGap, cfg.snapEdgeGap) : dest);
        return true;
    }

    // Settings > Windows > Cycle sizes: the same half again on the same window makes it 2/3, then 1/3
    const bool halfType = type == WindowSnapType::LeftHalf || type == WindowSnapType::RightHalf
                       || type == WindowSnapType::TopHalf || type == WindowSnapType::BottomHalf;
    int step = 0;
    if (halfType && cfg.snapCycle && hwnd == m_cycleHwnd && type == m_cycleType) {
        RECT now = {};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &now, sizeof(now)))) GetWindowRect(hwnd, &now);
        const bool unmoved = std::abs(now.left - m_cycleRect.left) <= 8 && std::abs(now.top - m_cycleRect.top) <= 8
                          && std::abs(now.right - m_cycleRect.right) <= 8 && std::abs(now.bottom - m_cycleRect.bottom) <= 8;
        if (unmoved) step = m_cycleStep + 1;
    }
    const double frac = CycleFraction(step);

    switch (type) {
        case WindowSnapType::LeftHalf:
            dest.right = rcWork.left + static_cast<LONG>(workW * frac);
            break;
        case WindowSnapType::RightHalf:
            dest.left = rcWork.right - static_cast<LONG>(workW * frac);
            break;
        case WindowSnapType::TopHalf:
            dest.bottom = rcWork.top + static_cast<LONG>(workH * frac);
            break;
        case WindowSnapType::BottomHalf:
            dest.top = rcWork.bottom - static_cast<LONG>(workH * frac);
            break;
        case WindowSnapType::Center: {
            int targetW = static_cast<int>(workW * 0.70);
            int targetH = static_cast<int>(workH * 0.75);
            dest.left = rcWork.left + (workW - targetW) / 2;
            dest.top = rcWork.top + (workH - targetH) / 2;
            dest.right = dest.left + targetW;
            dest.bottom = dest.top + targetH;
            break;
        }
        default:
            return false;
    }

    if (halfType) {
        dest = ApplyGaps(dest, rcWork, cfg.snapGap, cfg.snapEdgeGap);
        m_cycleHwnd = hwnd;
        m_cycleType = type;
        m_cycleStep = step % 3;
        m_cycleRect = dest;
    }
    SnapToRect(hwnd, dest);
    return true;
}

std::vector<SearchResultItem> WindowManager::GetWindowCommands(std::wstring_view query) {
    struct CmdDef {
        WindowSnapType type;
        std::wstring id;
        std::wstring title;
        std::wstring subtitle;
        std::wstring shortcut;
        std::vector<std::wstring> aliases;
    };

    static const std::vector<CmdDef> defs = {
        { WindowSnapType::LeftHalf,  L"win_left",     L"Snap Left Half",       L"Snap window to left 50% of screen",   L"Alt+Win+Left",  { L"left", L"left half", L"snap left" } },
        { WindowSnapType::RightHalf, L"win_right",    L"Snap Right Half",      L"Snap window to right 50% of screen",  L"Alt+Win+Right", { L"right", L"right half", L"snap right" } },
        { WindowSnapType::Maximize,  L"win_max",      L"Maximize Window",      L"Expand window to fill screen",        L"Alt+Win+Up",    { L"max", L"maximize", L"fullscreen" } },
        { WindowSnapType::Minimize,  L"win_min",      L"Minimize Window",      L"Hide window to taskbar",              L"Alt+Win+Down",  { L"min", L"minimize", L"hide" } },
        { WindowSnapType::Center,    L"win_center",   L"Center Window",        L"Center window on current monitor",    L"Alt+Win+C",     { L"center", L"center window", L"middle" } },
        { WindowSnapType::TopHalf,   L"win_top",      L"Snap Top Half",        L"Snap window to top 50% of screen",    L"",              { L"top", L"top half", L"snap top" } },
        { WindowSnapType::BottomHalf,L"win_bottom",   L"Snap Bottom Half",     L"Snap window to bottom 50% of screen", L"",              { L"bottom", L"bottom half", L"snap bottom" } },
        { WindowSnapType::Restore,   L"win_restore",  L"Restore Window",       L"Restore window to normal size",       L"",              { L"restore", L"unmaximize" } },
        { WindowSnapType::LeftThird,  L"win_third_l", L"Left Third",           L"Window fills the left third",          L"",              { L"left third", L"first third", L"third left" } },
        { WindowSnapType::CenterThird,L"win_third_c", L"Center Third",         L"Window fills the middle third",        L"",              { L"center third", L"middle third" } },
        { WindowSnapType::RightThird, L"win_third_r", L"Right Third",          L"Window fills the right third",         L"",              { L"right third", L"last third" } },
        { WindowSnapType::LeftTwoThirds,  L"win_23_l", L"Left Two Thirds",     L"Window fills the left two thirds",     L"",              { L"left two thirds", L"two thirds left" } },
        { WindowSnapType::RightTwoThirds, L"win_23_r", L"Right Two Thirds",    L"Window fills the right two thirds",    L"",              { L"right two thirds", L"two thirds right" } },
        { WindowSnapType::TopLeftQuarter,     L"win_q_tl", L"Top Left Quarter",     L"Window fills the top-left quarter",     L"", { L"top left", L"quarter top left" } },
        { WindowSnapType::TopRightQuarter,    L"win_q_tr", L"Top Right Quarter",    L"Window fills the top-right quarter",    L"", { L"top right", L"quarter top right" } },
        { WindowSnapType::BottomLeftQuarter,  L"win_q_bl", L"Bottom Left Quarter",  L"Window fills the bottom-left quarter",  L"", { L"bottom left", L"quarter bottom left" } },
        { WindowSnapType::BottomRightQuarter, L"win_q_br", L"Bottom Right Quarter", L"Window fills the bottom-right quarter", L"", { L"bottom right", L"quarter bottom right" } },
        { WindowSnapType::AlmostMaximize, L"win_almost", L"Almost Maximize",    L"90% of the screen, centred",           L"",              { L"almost maximize", L"almost full" } },
        { WindowSnapType::ReasonableSize, L"win_reason", L"Reasonable Size",    L"A comfortable size in the middle",     L"",              { L"reasonable size", L"normal size" } },
        { WindowSnapType::NextDisplay,     L"win_next",  L"Move to Next Display",     L"Same place on the next monitor",     L"",          { L"next display", L"next monitor", L"other screen" } },
        { WindowSnapType::PreviousDisplay, L"win_prev",  L"Move to Previous Display", L"Same place on the previous monitor", L"",          { L"previous display", L"previous monitor" } },
        { WindowSnapType::ToggleOnTop, L"win_ontop",  L"Toggle Always on Top", L"Keep the window above the others (or stop)", L"",       { L"always on top", L"pin window", L"on top" } },
    };

    std::vector<SearchResultItem> results;
    std::wstring q = Util::ToLowerW(Util::TrimW(query));

    for (const auto& cmd : defs) {
        int bestScore = 0;
        int titleScore = Util::FuzzyScore(q, cmd.title);
        bestScore = std::max(bestScore, titleScore);

        for (const auto& alias : cmd.aliases) {
            int aliasScore = Util::FuzzyScore(q, alias);
            bestScore = std::max(bestScore, aliasScore);
        }

        if (bestScore > 100 || q.empty()) {
            SearchResultItem item;
            item.id = cmd.id;
            item.type = ItemType::WindowAction;
            item.title = cmd.title;
            item.subtitle = cmd.subtitle;
            item.accessory = cmd.shortcut.empty() ? L"Window" : cmd.shortcut;
            item.iconGlyph = L"🪟";
            item.score = q.empty() ? 200 : bestScore;
            item.snapType = cmd.type;
            results.push_back(item);
        }
    }

    return results;
}

} // namespace Wincast::Engine
