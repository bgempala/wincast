#include "ui/TaskCard.h"
#include "ui/PadVisuals.h"
#include "engine/ScreenBorrow.h"
#include "engine/ScreenCapture.h"
#include <d2d1.h>
#include <dwrite.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

namespace Wincast::UI::TaskCard {

namespace {

constexpr wchar_t kClass[] = L"WincastTaskCard";
constexpr UINT_PTR kTimer = 1;
constexpr UINT WM_PICTURE = WM_APP + 1;   // the picture thread has a new picture in `Pictures::latest`
constexpr float kFade = 0.14f;            // seconds to fade in
constexpr float kEdge = 12.0f;            // DIPs between the card's panel and the screen's edge

// The work window once a second, taken on its own thread (a busy app can take a moment to draw itself, and the card
// never waits for it). The thread stops at its next tick once `card` is cleared.
struct Pictures {
    std::mutex m;
    HWND card = nullptr;
    HWND work = nullptr;
    Engine::ScreenCapture::Image latest;
    bool fresh = false;
};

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
    std::function<void(Button)> onButton;
    PadVisuals::TaskCardView view;
    HWND work = nullptr;
    Engine::ScreenCapture::Image picture;   // kept, so a new render target can make its bitmap again
    ID2D1Bitmap* pictureBmp = nullptr;
    ULONGLONG shownAt = 0;
    float scale = 1.0f;
    bool tracking = false;
    std::shared_ptr<Pictures> pictures;
};

State g;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

void StopPictures() {
    if (!g.pictures) return;
    {
        std::lock_guard<std::mutex> lock(g.pictures->m);
        g.pictures->card = nullptr;
    }
    g.pictures.reset();
}

void StartPictures(HWND work) {
    if (g.pictures) {
        std::lock_guard<std::mutex> lock(g.pictures->m);
        g.pictures->work = work;
        return;
    }
    auto p = std::make_shared<Pictures>();
    p->card = g.hwnd;
    p->work = work;
    g.pictures = p;
    std::thread([p] {
        for (;;) {
            HWND card = nullptr, work = nullptr;
            {
                std::lock_guard<std::mutex> lock(p->m);
                card = p->card;
                work = p->work;
            }
            if (!card) return;
            Engine::ScreenCapture::Image img;
            if (work && IsWindow(work) && Engine::ScreenCapture::CaptureWindow(work, 480, img)) {
                std::lock_guard<std::mutex> lock(p->m);
                if (!p->card) return;
                p->latest = std::move(img);
                p->fresh = true;
                PostMessageW(p->card, WM_PICTURE, 0, 0);
            }
            for (int i = 0; i < 10; ++i) {   // a second, in short naps so a stop is seen at once
                Sleep(100);
                std::lock_guard<std::mutex> lock(p->m);
                if (!p->card) return;
            }
        }
    }).detach();
}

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
    g.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"Wincast task", WS_POPUP,
                             0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g.hwnd) return false;
    if (!g.d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g.d2d);
    if (!g.dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&g.dw));
    g.shownAt = GetTickCount64();
    return g.d2d && g.dw;
}

void FreeSurface() {
    SafeRelease(g.pictureBmp);   // belongs to the render target
    SafeRelease(g.rt);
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
    if (g.bitmap && g.rt && g.bmpW == w && g.bmpH == h) return true;
    if (g.memDC) {
        SelectObject(g.memDC, g.oldBitmap);
        DeleteDC(g.memDC);
        g.memDC = nullptr;
    }
    if (g.bitmap) DeleteObject(g.bitmap);
    g.bitmap = nullptr;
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
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(g.d2d->CreateDCRenderTarget(&props, &g.rt))) return false;
    }
    return true;
}

// The picture as a bitmap for the current render target (made again after a new picture or a new target)
void MakePictureBitmap() {
    if (g.pictureBmp || !g.rt || g.picture.bgra.empty() || g.picture.width <= 0 || g.picture.height <= 0) return;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    g.rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(g.picture.width), static_cast<UINT32>(g.picture.height)), g.picture.bgra.data(),
                       static_cast<UINT32>(g.picture.width) * 4, props, &g.pictureBmp);
}

// The monitor of the window being worked in (else the pointer's) and its scale
void MonitorInfo(RECT& work, float& scale) {
    HMONITOR mon = nullptr;
    if (g.work && IsWindow(g.work)) mon = MonitorFromWindow(g.work, MONITOR_DEFAULTTONEAREST);
    if (!mon) {
        POINT pt{};
        GetCursorPos(&pt);
        mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    }
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    work = mi.rcWork;
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    scale = static_cast<float>(dx) / 96.0f;
}

void Render() {
    if (!g.hwnd) return;
    RECT work{};
    float scale = 1.0f;
    MonitorInfo(work, scale);
    if (g.view.waiting) g.view.wait = Engine::ScreenBorrow::WaitProgress(Engine::ScreenBorrow::IdleMs());
    const D2D1_SIZE_F size = PadVisuals::TaskCardSize(g.view);
    const int w = static_cast<int>(size.width * scale + 0.5f), h = static_cast<int>(size.height * scale + 0.5f);
    if (!EnsureSurface(w, h)) return;
    MakePictureBitmap();
    g.view.picture = g.pictureBmp;

    // bottom right, the panel kEdge from the edges (the shadow margin hangs over them)
    const int over = static_cast<int>((PadVisuals::kCardMargin - kEdge) * scale);
    POINT pos = { work.right - w + over, work.bottom - h + over };

    RECT bind = { 0, 0, w, h };
    g.rt->BindDC(g.memDC, &bind);
    g.rt->SetDpi(96.0f * scale, 96.0f * scale);
    g.rt->BeginDraw();
    g.rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    g.rt->SetTransform(D2D1::Matrix3x2F::Identity());
    const ThemeColors theme = PadVisuals::HighContrastOn() ? PadVisuals::HighContrastTheme() : g.theme;
    const float since = static_cast<float>(GetTickCount64() - g.shownAt) / 1000.0f;
    const float alpha = PadVisuals::ReducedMotion() ? 1.0f : std::min(1.0f, since / kFade);
    PadVisuals::DrawTaskCard(g.rt, g.dw, theme, g.view, alpha);
    if (g.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        SafeRelease(g.pictureBmp);
        SafeRelease(g.rt);
    }

    HDC screen = GetDC(nullptr);
    SIZE sz = { w, h };
    POINT src = { 0, 0 };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g.hwnd, screen, &pos, &sz, g.memDC, &src, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    if (!IsWindowVisible(g.hwnd)) SetWindowPos(g.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    g.scale = scale;
    // waiting: the line fills as the user stays still; otherwise only while it fades in
    if (g.view.waiting || alpha < 1.0f) SetTimer(g.hwnd, kTimer, 50, nullptr);
    else KillTimer(g.hwnd, kTimer);
}

int HitButton(LPARAM lParam) {
    const float x = static_cast<float>(static_cast<short>(LOWORD(lParam))) / g.scale;
    const float y = static_cast<float>(static_cast<short>(HIWORD(lParam))) / g.scale;
    for (int i = 0; i < 2; ++i) {
        const D2D1_RECT_F r = PadVisuals::TaskCardButton(g.view, i);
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
        case WM_PICTURE: {
            if (!g.pictures) return 0;
            {
                std::lock_guard<std::mutex> lock(g.pictures->m);
                if (!g.pictures->fresh) return 0;
                g.picture = std::move(g.pictures->latest);
                g.pictures->latest = {};
                g.pictures->fresh = false;
            }
            SafeRelease(g.pictureBmp);
            Render();
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!g.tracking) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                g.tracking = true;
            }
            const int hit = HitButton(lParam);
            if (hit != g.view.hover) {
                g.view.hover = hit;
                Render();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            g.tracking = false;
            if (g.view.hover != -1) {
                g.view.hover = -1;
                Render();
            }
            return 0;
        case WM_LBUTTONUP: {
            const int hit = HitButton(lParam);
            if (hit < 0) return 0;
            const Button b = hit == 1 ? Button::Stop : g.view.waiting ? Button::GoNow : Button::TakeOver;
            auto onButton = g.onButton;   // it may hide the card: nothing of the card is touched after it
            if (onButton) onButton(b);
            return 0;
        }
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(g.view.hover >= 0 ? 32649 : 32512)));
            return TRUE;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace

void SetTheme(const ThemeColors& theme) {
    g.theme = theme;
    if (g.hwnd) Render();
}

void SetOnButton(std::function<void(Button)> onButton) { g.onButton = std::move(onButton); }

void ShowWorking(HWND work, const std::wstring& app, const std::wstring& status, const std::vector<std::wstring>& steps) {
    if (!EnsureWindow()) return;
    if (work != g.work) {   // another app: its own picture, from the next one taken
        g.work = work;
        g.picture = {};
        SafeRelease(g.pictureBmp);
    }
    g.view.waiting = false;
    g.view.app = app;
    g.view.status = status;
    g.view.steps = steps;
    g.view.hasPicture = work != nullptr;
    if (work) StartPictures(work);
    else StopPictures();
    Render();
}

void ShowWaiting(const std::wstring& app) {
    if (!EnsureWindow()) return;
    StopPictures();   // not shown while it waits
    g.view.waiting = true;
    g.view.app = app;
    Render();
}

void Hide() {
    StopPictures();
    if (!g.hwnd) return;
    HWND hwnd = g.hwnd;
    g.hwnd = nullptr;
    KillTimer(hwnd, kTimer);
    FreeSurface();
    DestroyWindow(hwnd);
    g.view = {};
    g.work = nullptr;
    g.picture = {};
    g.tracking = false;
}

bool Showing() { return g.hwnd != nullptr; }

} // namespace Wincast::UI::TaskCard
