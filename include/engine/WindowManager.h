#pragma once

#include "Types.h"
#include <windows.h>
#include <vector>
#include <string_view>
#include <string>

namespace Wincast::Engine {

class WindowManager {
public:
    static WindowManager& Instance();

    void SetTargetWindow(HWND hwnd);
    HWND GetTargetWindow() const { return m_targetWindow; }

    bool SnapWindow(WindowSnapType type, HWND specificHwnd = nullptr);

    // "left", "right", "top", "bottom", "maximize", "minimize", "center", "restore" (and a few synonyms)
    static bool TryParsePosition(const std::wstring& text, WindowSnapType& out);

    // Pure helpers (unit tested). Settings > Windows: sides on the screen edge move in by `edge`, sides shared with
    // another snapped window by half of `gap` (so two windows end up `gap` apart).
    static RECT ApplyGaps(RECT dest, const RECT& work, int gap, int edge);
    // Cycle sizes: the same half again goes 1/2 -> 2/3 -> 1/3 -> 1/2. Step 0, 1, 2.
    static double CycleFraction(int step);

    std::vector<SearchResultItem> GetWindowCommands(std::wstring_view query);

private:
    WindowManager();
    void SnapToRect(HWND hwnd, const RECT& targetRect);

    HWND m_targetWindow = nullptr;
    // The last half snapped (Cycle sizes): the same half again on the same window, still where it was put, steps on
    HWND m_cycleHwnd = nullptr;
    WindowSnapType m_cycleType = WindowSnapType::Maximize;
    int m_cycleStep = 0;
    RECT m_cycleRect{};
};

} // namespace Wincast::Engine
