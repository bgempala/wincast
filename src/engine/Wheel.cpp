#include "engine/Wheel.h"
#include "engine/Actions.h"
#include <algorithm>
#include <cmath>
#include <windows.h>

namespace Wincast::Engine::Wheel {

namespace {
constexpr double kPi = 3.14159265358979323846;

// angle clockwise from up, 0..360, for a screen direction (y down)
double AngleOf(double dx, double dy) {
    double deg = std::atan2(dx, -dy) * 180.0 / kPi;
    if (deg < 0) deg += 360.0;
    return deg;
}
} // namespace

const std::vector<int>& SliceChoices() {
    static const std::vector<int> kChoices = { 4, 6, 8, 10, 12 };
    return kChoices;
}

int ClampSlices(int slices) {
    int best = 8;
    for (int c : SliceChoices()) if (std::abs(c - slices) < std::abs(best - slices)) best = c;
    return best;
}

std::wstring SliceName(int index, int slices) {
    slices = ClampSlices(slices);
    index = ((index % slices) + slices) % slices;
    if (slices == 4) {
        static const wchar_t* const k4[] = { L"Up", L"Right", L"Down", L"Left" };
        return k4[index];
    }
    if (slices == 8) {
        static const wchar_t* const k8[] = { L"Up", L"Up-right", L"Right", L"Down-right", L"Down", L"Down-left", L"Left", L"Up-left" };
        return k8[index];
    }
    const double deg = 360.0 * index / slices;
    int hour = static_cast<int>(std::lround(deg / 30.0)) % 12;
    if (hour == 0) hour = 12;
    return std::to_wstring(hour) + L" o'clock";
}

int SliceAt(double dx, double dy, int slices, double deadRadius) {
    slices = std::clamp(slices, 1, kMaxSlices);
    if (std::sqrt(dx * dx + dy * dy) < deadRadius) return -1;
    const double size = 360.0 / slices;
    return static_cast<int>(std::floor((AngleOf(dx, dy) + size / 2) / size)) % slices;
}

int SliceForArrow(int current, int slices, int vk) {
    slices = std::clamp(slices, 1, kMaxSlices);
    if (current < 0) {
        switch (vk) {
            case VK_UP: return SliceAt(0, -1, slices, 0);
            case VK_RIGHT: return SliceAt(1, 0, slices, 0);
            case VK_DOWN: return SliceAt(0, 1, slices, 0);
            case VK_LEFT: return SliceAt(-1, 0, slices, 0);
            default: return -1;
        }
    }
    const int step = (vk == VK_RIGHT || vk == VK_DOWN) ? 1 : (vk == VK_LEFT || vk == VK_UP) ? -1 : 0;
    return ((current + step) % slices + slices) % slices;
}

std::vector<std::wstring> DefaultDesktop() {
    return { L"wincast_ai", L"snip", L"explorer", L"quick_settings", L"desktop", L"wincast_clipboard", L"notifications", L"wincast_settings" };
}

std::vector<std::wstring> DesktopSlices(const std::vector<std::wstring>& saved, int slices) {
    std::vector<std::wstring> out = saved.empty() ? DefaultDesktop() : saved;
    out.resize(static_cast<size_t>(ClampSlices(slices)));
    for (auto& id : out) if (Actions::IsPadOnly(id)) id.clear();   // never run a controller-only action from the keyboard
    return out;
}

std::vector<std::wstring> ControllerSlices(const Pad::Map& map, const std::wstring& appProfile, int slices) {
    std::vector<std::wstring> out;
    const int n = ClampSlices(slices);
    for (int i = 0; i < n; ++i) out.push_back(map.Wedge(appProfile, i));
    return out;
}

std::vector<std::wstring> CopyToDesktop(const std::vector<std::wstring>& controller, std::vector<std::wstring>& skipped) {
    skipped.clear();
    std::vector<std::wstring> out = controller;
    for (auto& id : out) {
        if (Actions::IsPadOnly(id)) {
            skipped.push_back(Actions::Title(id));
            id.clear();
        }
    }
    return out;
}

void CopyToController(Pad::Map& map, const std::vector<std::wstring>& desktop) {
    for (int i = 0; i < static_cast<int>(desktop.size()) && i < kMaxSlices; ++i) map.SetWedge(L"global", i, desktop[static_cast<size_t>(i)]);
}

} // namespace Wincast::Engine::Wheel
