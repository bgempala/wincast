#include "ui/PadOverlay.h"
#include "engine/PadEngine.h"
#include "Config.h"
#include <wincodec.h>
#include <cmath>
#include <d2d1.h>
#include <shellscalingapi.h>
#include <algorithm>

namespace Wincast::UI::PadOverlay {

namespace {

constexpr wchar_t kClass[] = L"WincastPadOverlay";
constexpr UINT_PTR kTimer = 1;
constexpr float kFade = 0.14f;           // seconds for hints / wheel / toast to fade in or out
constexpr float kToastLife = 2.4f;

enum class Content { None, Card, Hints, Wheel, Toast, Switcher, Practice, Keyboard };

struct State {
    HWND hwnd = nullptr;
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* dw = nullptr;
    ID2D1DCRenderTarget* rt = nullptr;
    HDC memDC = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ oldBitmap = nullptr;
    int bmpW = 0, bmpH = 0;
    ThemeColors theme = ThemeColors::Dark();
    bool hasTheme = false;

    // card
    bool card = false;
    bool cardOut = false;
    ULONGLONG cardStart = 0, cardOutStart = 0;
    std::wstring chip;
    int hover = -1;
    bool tracking = false;
    // hints
    bool hints = false;
    ULONGLONG hintsStart = 0;
    std::wstring hintTitle;
    std::vector<PadVisuals::HintItem> hintItems;
    // wheel
    bool wheel = false;
    ULONGLONG wheelStart = 0;
    std::vector<std::wstring> wheelLabels;
    std::wstring wheelCentre;
    bool wheelAnchored = false;
    POINT wheelAnchor = {};
    int wedge = -1;
    // toast
    std::wstring toast;
    ULONGLONG toastStart = 0;
    // window switcher
    bool switcher = false;
    ULONGLONG switcherStart = 0;
    std::vector<SwitcherEntry> switchEntries;
    std::vector<ID2D1Bitmap*> switchIcons;   // made from the HICONs for the current render target
    bool switchIconsMade = false;
    int switchSel = 0;
    // keyboard
    bool keyboard = false;
    ULONGLONG keyboardStart = 0;
    PadVisuals::KeyboardView kb;
    // practice
    bool practice = false;
    ULONGLONG practiceStart = 0;
    int practiceStep = 0, practiceTotal = 5;
    std::wstring practiceText;

    Content shown = Content::None;
    float scale = 1.0f;
    POINT pos = {};
};

State g;

// seconds since `start` (negative while it is still ahead, e.g. a toast waiting for the card to go)
float Since(ULONGLONG start) { return static_cast<float>(static_cast<long long>(GetTickCount64() - start)) / 1000.0f; }

ThemeColors Theme() {
    if (PadVisuals::HighContrastOn()) return PadVisuals::HighContrastTheme();
    return g.theme;
}

bool ToastAlive() { return !g.toast.empty() && Since(g.toastStart) < kToastLife; }

bool CardAlive() {
    if (!g.card) return false;
    if (g.cardOut && Since(g.cardOutStart) >= (PadVisuals::ReducedMotion() ? 0.15f : 0.25f)) {
        g.card = false;
        g.cardOut = false;
        return false;
    }
    return true;
}

Content Current() {
    if (g.switcher) return Content::Switcher;
    if (g.keyboard) return Content::Keyboard;
    if (g.wheel) return Content::Wheel;
    if (g.hints) return Content::Hints;
    if (CardAlive()) return Content::Card;
    if (g.practice) return Content::Practice;
    if (ToastAlive()) return Content::Toast;
    return Content::None;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

} // namespace
void Destroy();
namespace {

bool EnsureWindow() {
    if (g.hwnd) return true;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = kClass;
        if (!RegisterClassExW(&wc)) return false;
        registered = true;
    }
    g.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                             kClass, L"Wincast controller", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g.hwnd) return false;
    if (!g.d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g.d2d);
    if (!g.dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&g.dw));
    return g.d2d && g.dw;
}

void FreeSurface() {
    if (g.memDC) {
        SelectObject(g.memDC, g.oldBitmap);
        DeleteDC(g.memDC);
        g.memDC = nullptr;
    }
    if (g.bitmap) DeleteObject(g.bitmap);
    g.bitmap = nullptr;
    g.bmpW = g.bmpH = 0;
}

bool EnsureSurface(int w, int h) {
    if (g.bitmap && g.bmpW == w && g.bmpH == h) return true;
    FreeSurface();
    HDC screen = GetDC(nullptr);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    g.bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    g.memDC = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!g.bitmap || !g.memDC) { FreeSurface(); return false; }
    g.oldBitmap = SelectObject(g.memDC, g.bitmap);
    g.bmpW = w;
    g.bmpH = h;
    if (!g.rt) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(g.d2d->CreateDCRenderTarget(&props, &g.rt))) return false;
    }
    return true;
}

// The monitor the user is looking at: where the pointer is (or where the anchored wheel was opened)
void MonitorInfo(RECT& work, float& scale) {
    POINT pt;
    if (g.wheel && g.wheelAnchored) pt = g.wheelAnchor;
    else GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    work = mi.rcWork;
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    scale = static_cast<float>(dx) / 96.0f;
    if (BigScreen()) scale *= 1.35f;   // read from the sofa: everything a third bigger
}

void FreeSwitchIcons() {
    for (auto* b : g.switchIcons) if (b) b->Release();
    g.switchIcons.clear();
    g.switchIconsMade = false;
}

// The windows' icons as Direct2D bitmaps for the overlay's render target (made once per showing)
void MakeSwitchIcons() {
    if (g.switchIconsMade || !g.rt) return;
    g.switchIconsMade = true;
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) return;
    for (const auto& e : g.switchEntries) {
        ID2D1Bitmap* bmp = nullptr;
        IWICBitmap* src = nullptr;
        IWICFormatConverter* conv = nullptr;
        if (e.icon && SUCCEEDED(wic->CreateBitmapFromHICON(e.icon, &src)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            g.rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
        }
        if (conv) conv->Release();
        if (src) src->Release();
        g.switchIcons.push_back(bmp);
    }
    wic->Release();
}

void Render() {
    const Content content = Current();
    if (content == Content::None) {
        // nothing to show: the window and its drawing surfaces go away (no memory kept between uses)
        if (g.hwnd) Destroy();
        return;
    }
    if (!EnsureWindow()) return;

    RECT work;
    float scale = 1.0f;
    MonitorInfo(work, scale);
    D2D1_SIZE_F size = {};
    switch (content) {
        case Content::Card: size = PadVisuals::CardSize(); break;
        case Content::Hints: size = PadVisuals::HintsSize(g.hintItems.size()); break;
        case Content::Wheel: size = D2D1::SizeF(PadVisuals::WheelSize(g.wheelLabels.size()), PadVisuals::WheelSize(g.wheelLabels.size())); break;
        case Content::Toast: size = PadVisuals::ToastSize(g.dw, g.toast); break;
        case Content::Switcher: size = PadVisuals::SwitcherSize(g.switchEntries.size()); break;
        case Content::Practice: size = PadVisuals::PracticeSize(); break;
        case Content::Keyboard: size = PadVisuals::KeyboardSize(); break;
        default: break;
    }
    const int w = static_cast<int>(size.width * scale + 0.5f), h = static_cast<int>(size.height * scale + 0.5f);
    if (!EnsureSurface(w, h)) return;

    const int workW = work.right - work.left, workH = work.bottom - work.top;
    POINT pos;
    pos.x = work.left + (workW - w) / 2;
    if (content == Content::Wheel && g.wheelAnchored) {
        // centred on where the shortcut was pressed, kept inside the screen
        pos.x = std::clamp(static_cast<int>(g.wheelAnchor.x) - w / 2, static_cast<int>(work.left), std::max(static_cast<int>(work.left), static_cast<int>(work.right) - w));
        pos.y = std::clamp(static_cast<int>(g.wheelAnchor.y) - h / 2, static_cast<int>(work.top), std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - h));
    } else if (content == Content::Wheel || content == Content::Switcher) pos.y = work.top + (workH - h) / 2;
    else if (content == Content::Toast) pos.y = work.bottom - h - static_cast<int>(56 * scale);
    else pos.y = work.bottom - h - static_cast<int>(28 * scale);

    // only the card takes clicks; everything else lets the mouse through
    if (content != g.shown) {
        LONG_PTR ex = GetWindowLongPtrW(g.hwnd, GWL_EXSTYLE);
        ex = content == Content::Card ? (ex & ~WS_EX_TRANSPARENT) : (ex | WS_EX_TRANSPARENT);
        SetWindowLongPtrW(g.hwnd, GWL_EXSTYLE, ex);
    }

    RECT bind = { 0, 0, w, h };
    g.rt->BindDC(g.memDC, &bind);
    g.rt->SetDpi(96.0f * scale, 96.0f * scale);
    g.rt->BeginDraw();
    g.rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    g.rt->SetTransform(D2D1::Matrix3x2F::Identity());
    const ThemeColors theme = Theme();
    const bool reduced = PadVisuals::ReducedMotion();
    auto fadeIn = [&](ULONGLONG start) { return reduced ? 1.0f : std::min(1.0f, Since(start) / kFade); };
    bool animating = false;
    switch (content) {
        case Content::Card: {
            PadVisuals::CardState s;
            s.t = Since(g.cardStart);
            s.reducedMotion = reduced;
            s.chip = g.chip;
            s.hover = g.hover;
            s.countdown = g.cardOut ? 0.0f : std::clamp(1.0f - s.t / 12.0f, 0.0f, 1.0f);
            s.fadeOut = g.cardOut ? std::min(1.0f, Since(g.cardOutStart) / (reduced ? 0.15f : 0.25f)) : 0.0f;
            PadVisuals::DrawCard(g.rt, g.dw, theme, s);
            animating = true;   // the countdown line moves
            break;
        }
        case Content::Hints:
            PadVisuals::DrawHints(g.rt, g.dw, theme, g.hintTitle, g.hintItems, fadeIn(g.hintsStart));
            animating = fadeIn(g.hintsStart) < 1.0f;
            break;
        case Content::Wheel: {
            PadVisuals::DrawWheel(g.rt, g.dw, theme, g.wheelLabels, g.wedge, fadeIn(g.wheelStart), g.wheelCentre);
            animating = fadeIn(g.wheelStart) < 1.0f;
            break;
        }
        case Content::Switcher: {
            MakeSwitchIcons();
            std::vector<PadVisuals::SwitcherItem> items;
            for (size_t i = 0; i < g.switchEntries.size(); ++i)
                items.push_back({ g.switchEntries[i].title, g.switchEntries[i].app, i < g.switchIcons.size() ? g.switchIcons[i] : nullptr });
            PadVisuals::DrawSwitcher(g.rt, g.dw, theme, items, g.switchSel, fadeIn(g.switcherStart));
            animating = fadeIn(g.switcherStart) < 1.0f;
            break;
        }
        case Content::Keyboard:
            PadVisuals::DrawKeyboard(g.rt, g.dw, theme, g.kb, fadeIn(g.keyboardStart));
            animating = fadeIn(g.keyboardStart) < 1.0f;
            break;
        case Content::Practice:
            PadVisuals::DrawPractice(g.rt, g.dw, theme, g.practiceStep, g.practiceTotal, g.practiceText, fadeIn(g.practiceStart));
            animating = fadeIn(g.practiceStart) < 1.0f;
            break;
        case Content::Toast: {
            const float t = Since(g.toastStart);
            const float a = std::min(fadeIn(g.toastStart), std::clamp((kToastLife - t) / kFade, 0.0f, 1.0f));
            PadVisuals::DrawToast(g.rt, g.dw, theme, g.toast, a);
            animating = true;   // it fades out by itself
            break;
        }
        default:
            break;
    }
    if (g.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        FreeSwitchIcons();   // they belong to the old target
        g.rt->Release();
        g.rt = nullptr;
    }

    HDC screen = GetDC(nullptr);
    SIZE sz = { w, h };
    POINT src = { 0, 0 };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g.hwnd, screen, &pos, &sz, g.memDC, &src, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    if (g.shown == Content::None || !IsWindowVisible(g.hwnd)) {
        SetWindowPos(g.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    g.shown = content;
    g.scale = scale;
    g.pos = pos;
    if (animating) SetTimer(g.hwnd, kTimer, 16, nullptr);
    else KillTimer(g.hwnd, kTimer);
}

int HitButton(LPARAM lParam) {
    const float x = static_cast<float>(static_cast<short>(LOWORD(lParam))) / g.scale;
    const float y = static_cast<float>(static_cast<short>(HIWORD(lParam))) / g.scale;
    for (int i = 0; i < 3; ++i) {
        const D2D1_RECT_F r = PadVisuals::CardButton(i);
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return i;
    }
    return -1;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_TIMER:
            if (wParam == kTimer) Render();
            return 0;
        case WM_MOUSEMOVE:
            if (g.shown == Content::Card) {
                if (!g.tracking) {
                    TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                    TrackMouseEvent(&tme);
                    g.tracking = true;
                }
                const int hit = HitButton(lParam);
                if (hit != g.hover) { g.hover = hit; Render(); }
            }
            return 0;
        case WM_MOUSELEAVE:
            g.tracking = false;
            if (g.hover != -1) { g.hover = -1; Render(); }
            return 0;
        case WM_LBUTTONUP:
            if (g.shown == Content::Card && !g.cardOut) {
                const int hit = HitButton(lParam);
                if (hit >= 0) {
                    Engine::PadEngine::AnswerCard(hit == 0 ? Engine::Pad::Answer::Yes : hit == 1 ? Engine::Pad::Answer::Always : Engine::Pad::Answer::NotNow);
                }
            }
            return 0;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(g.hover >= 0 ? 32649 : 32512)));
            return TRUE;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace

void SetTheme(const ThemeColors& theme) {
    g.theme = theme;
    g.hasTheme = true;
    if (g.shown != Content::None) Render();
}

void ShowCard(const std::wstring& chip) {
    g.card = true;
    g.cardOut = false;
    g.cardStart = GetTickCount64();
    g.chip = chip;
    g.hover = -1;
    Render();
}

void HideCard(bool /*accepted*/) {
    if (!g.card || g.cardOut) return;
    g.cardOut = true;
    g.cardOutStart = GetTickCount64();
    Render();
}

bool CardShowing() { return g.card && !g.cardOut; }

void ShowToast(const std::wstring& text) {
    g.toast = text;
    // after a card that is fading out, the toast starts once it's gone
    g.toastStart = GetTickCount64() + (g.card && g.cardOut ? 250 : 0);
    Render();
    if (g.hwnd) SetTimer(g.hwnd, kTimer, 16, nullptr);
}

void ShowHints(const std::wstring& title, const std::vector<PadVisuals::HintItem>& items) {
    g.hints = true;
    g.hintsStart = GetTickCount64();
    g.hintTitle = title;
    g.hintItems = items;
    Render();
}

void HideHints() {
    if (!g.hints) return;
    g.hints = false;
    Render();
}

void ShowWheel(const std::vector<std::wstring>& labels, int selected, const std::wstring& centre, const POINT* anchor) {
    if (!g.wheel) g.wheelStart = GetTickCount64();
    g.wheel = true;
    g.wheelLabels = labels;
    g.wheelCentre = centre;
    g.wheelAnchored = anchor != nullptr;
    if (anchor) g.wheelAnchor = *anchor;
    g.wedge = selected;
    Render();
}

bool WheelShowing() { return g.wheel; }

void HideWheel() {
    if (!g.wheel) return;
    g.wheel = false;
    g.wedge = -1;
    Render();
}

void ShowSwitcher(const std::vector<SwitcherEntry>& entries, int selected) {
    FreeSwitchIcons();
    if (!g.switcher) g.switcherStart = GetTickCount64();
    g.switcher = true;
    g.switchEntries = entries;
    g.switchSel = selected;
    Render();
}

void SetSwitcherSelection(int selected) {
    if (!g.switcher) return;
    g.switchSel = selected;
    Render();
}

void ShowKeyboard(const PadVisuals::KeyboardView& view) {
    if (!g.keyboard) g.keyboardStart = GetTickCount64();
    g.keyboard = true;
    g.kb = view;
    Render();
}

void HideKeyboard() {
    if (!g.keyboard) return;
    g.keyboard = false;
    Render();
}

void ShowPractice(int step, int total, const std::wstring& text) {
    if (!g.practice) g.practiceStart = GetTickCount64();
    g.practice = true;
    g.practiceStep = step;
    g.practiceTotal = total;
    g.practiceText = text;
    Render();
}

void HidePractice() {
    if (!g.practice) return;
    g.practice = false;
    Render();
}

void HideSwitcher() {
    if (!g.switcher) return;
    g.switcher = false;
    g.switchEntries.clear();
    FreeSwitchIcons();
    Render();
}

void Destroy() {
    FreeSwitchIcons();
    if (g.hwnd) DestroyWindow(g.hwnd);
    g.hwnd = nullptr;
    FreeSurface();
    if (g.rt) { g.rt->Release(); g.rt = nullptr; }
    if (g.dw) { g.dw->Release(); g.dw = nullptr; }
    if (g.d2d) { g.d2d->Release(); g.d2d = nullptr; }
    g.card = g.hints = g.wheel = false;
    g.toast.clear();
    g.shown = Content::None;
}


// ---- Rings ----------------------------------------------------------------------------------------------

namespace {

struct RingWin {
    HWND hwnd = nullptr;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    int w = 0, h = 0;
};

struct Rings {
    ID2D1Factory* d2d = nullptr;
    ID2D1DCRenderTarget* rt = nullptr;
    RingWin hop, pointer;
    RECT hopRect = {};
    ULONGLONG hopStart = 0;
    bool pointerEnabled = false;
    bool pointerShown = false;
    POINT pointerAt = { -10000, -10000 };
};
Rings r;
constexpr wchar_t kRingClass[] = L"WincastPadRing";
constexpr UINT_PTR kHopTimer = 1, kPointerTimer = 2;
constexpr float kHopLife = 0.7f;

LRESULT CALLBACK RingProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

bool EnsureRingWin(RingWin& w) {
    if (w.hwnd) return true;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = RingProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kRingClass;
        if (!RegisterClassExW(&wc)) return false;
        registered = true;
    }
    w.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                             kRingClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!r.d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &r.d2d);
    if (r.d2d && !r.rt) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        r.d2d->CreateDCRenderTarget(&props, &r.rt);
    }
    return w.hwnd && r.rt;
}

void FreeRingWin(RingWin& w) {
    if (w.dc) { SelectObject(w.dc, w.old); DeleteDC(w.dc); w.dc = nullptr; }
    if (w.bmp) { DeleteObject(w.bmp); w.bmp = nullptr; }
    if (w.hwnd) { DestroyWindow(w.hwnd); w.hwnd = nullptr; }
    w.w = w.h = 0;
}

void MaybeFreeRingObjects() {
    if (r.hop.hwnd || r.pointer.hwnd) return;
    if (r.rt) { r.rt->Release(); r.rt = nullptr; }
    if (r.d2d) { r.d2d->Release(); r.d2d = nullptr; }
}

// Draws into the ring window and shows it at `pos` (screen pixels)
template <class Draw>
void PresentRing(RingWin& w, POINT pos, int width, int height, float scale, Draw draw) {
    if (!EnsureRingWin(w)) return;
    if (!w.bmp || w.w != width || w.h != height) {
        if (w.dc) { SelectObject(w.dc, w.old); DeleteDC(w.dc); w.dc = nullptr; }
        if (w.bmp) { DeleteObject(w.bmp); w.bmp = nullptr; }
        HDC screen = GetDC(nullptr);
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = width;
        bi.bmiHeader.biHeight = -height;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        w.bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        w.dc = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!w.bmp || !w.dc) return;
        w.old = SelectObject(w.dc, w.bmp);
        w.w = width;
        w.h = height;
    }
    RECT bind = { 0, 0, width, height };
    r.rt->BindDC(w.dc, &bind);
    r.rt->SetDpi(96.0f * scale, 96.0f * scale);
    r.rt->BeginDraw();
    r.rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    draw(r.rt);
    r.rt->EndDraw();
    HDC screen = GetDC(nullptr);
    SIZE sz = { width, height };
    POINT src = { 0, 0 };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(w.hwnd, screen, &pos, &sz, w.dc, &src, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    if (!IsWindowVisible(w.hwnd)) SetWindowPos(w.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

float ScaleAt(POINT pt) {
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    return static_cast<float>(dx) / 96.0f;
}

void RenderHop() {
    const float t = Since(r.hopStart);
    if (t >= kHopLife) {
        FreeRingWin(r.hop);
        MaybeFreeRingObjects();
        return;
    }
    const POINT centre = { (r.hopRect.left + r.hopRect.right) / 2, (r.hopRect.top + r.hopRect.bottom) / 2 };
    const float scale = ScaleAt(centre);
    const int pad = static_cast<int>(PadVisuals::kRingPad * scale);
    const int width = r.hopRect.right - r.hopRect.left + 2 * pad, height = r.hopRect.bottom - r.hopRect.top + 2 * pad;
    const float alpha = PadVisuals::ReducedMotion() ? (t < kHopLife - 0.15f ? 1.0f : 0.0f) : std::clamp((kHopLife - t) / 0.35f, 0.0f, 1.0f);
    const ThemeColors theme = Theme();
    PresentRing(r.hop, POINT{ r.hopRect.left - pad, r.hopRect.top - pad }, width, height, scale, [&](ID2D1RenderTarget* target) {
        PadVisuals::DrawHopRing(target, theme, D2D1::SizeF(width / scale, height / scale), alpha);
    });
    if (r.hop.hwnd) SetTimer(r.hop.hwnd, kHopTimer, 16, nullptr);
}

void UpdatePointerRing() {
    // shown while the controller moved the pointer in the last 2.5 s, following it
    const uint64_t last = Engine::PadEngine::LastInputTick();
    const bool active = r.pointerEnabled && Engine::PadEngine::Controlling() && last && GetTickCount64() - last < 2500;
    if (!active) {
        if (r.pointerShown && r.pointer.hwnd) ShowWindow(r.pointer.hwnd, SW_HIDE);
        r.pointerShown = false;
        return;
    }
    POINT pt;
    GetCursorPos(&pt);
    const float scale = ScaleAt(pt);
    const int size = static_cast<int>(PadVisuals::kPointerRing * scale);
    const POINT pos = { pt.x - size / 2, pt.y - size / 2 };
    if (!r.pointerShown || !r.pointer.hwnd) {
        const ThemeColors theme = Theme();
        PresentRing(r.pointer, pos, size, size, scale, [&](ID2D1RenderTarget* target) { PadVisuals::DrawPointerRing(target, theme, 1.0f); });
        r.pointerShown = true;
        r.pointerAt = pt;
    } else if (pt.x != r.pointerAt.x || pt.y != r.pointerAt.y) {
        UpdateLayeredWindow(r.pointer.hwnd, nullptr, const_cast<POINT*>(&pos), nullptr, nullptr, nullptr, 0, nullptr, 0);
        if (!IsWindowVisible(r.pointer.hwnd)) ShowWindow(r.pointer.hwnd, SW_SHOWNOACTIVATE);
        r.pointerAt = pt;
    }
}

LRESULT CALLBACK RingProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_TIMER) {
        if (wParam == kHopTimer) RenderHop();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// A message-only timer window for the pointer ring (it must keep checking even while the ring is hidden)
HWND g_pointerTicker = nullptr;
LRESULT CALLBACK TickerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TIMER && wParam == kPointerTimer) { UpdatePointerRing(); return 0; }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void ShowHopRing(const RECT& screenRect) {
    r.hopRect = screenRect;
    r.hopStart = GetTickCount64();
    RenderHop();
}

void SetPointerRing(bool enabled) {
    r.pointerEnabled = enabled;
    if (enabled && !g_pointerTicker) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = TickerProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WincastPadPointerTicker";
        RegisterClassW(&wc);
        g_pointerTicker = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        if (g_pointerTicker) SetTimer(g_pointerTicker, kPointerTimer, 33, nullptr);
    } else if (!enabled && g_pointerTicker) {
        KillTimer(g_pointerTicker, kPointerTimer);
        DestroyWindow(g_pointerTicker);
        g_pointerTicker = nullptr;
        FreeRingWin(r.pointer);
        r.pointerShown = false;
        MaybeFreeRingObjects();
    }
}

bool BigScreen() {
    const std::wstring mode = ConfigManager::Instance().GetConfig().controllerBigScreen;
    if (mode == L"on") return true;
    if (mode == L"off") return false;
    // Auto: the physical size Windows reads from the monitor (EDID), 40 inches or more across; checked now and then
    static HMONITOR s_mon = nullptr;
    static ULONGLONG s_at = 0;
    static bool s_big = false;
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    if (mon == s_mon && GetTickCount64() - s_at < 10000) return s_big;
    s_mon = mon;
    s_at = GetTickCount64();
    s_big = false;
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        if (HDC dc = CreateDCW(L"DISPLAY", mi.szDevice, nullptr, nullptr)) {
            const double wmm = GetDeviceCaps(dc, HORZSIZE), hmm = GetDeviceCaps(dc, VERTSIZE);
            DeleteDC(dc);
            const double inches = std::sqrt(wmm * wmm + hmm * hmm) / 25.4;
            s_big = inches >= 40.0 && inches < 200.0;   // a nonsense size (projectors report 0 or huge) counts as normal
        }
    }
    return s_big;
}

} // namespace Wincast::UI::PadOverlay
