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

    std::vector<SearchResultItem> GetWindowCommands(std::wstring_view query);

private:
    WindowManager();
    void SnapToRect(HWND hwnd, const RECT& targetRect);

    HWND m_targetWindow = nullptr;
};

} // namespace Wincast::Engine
