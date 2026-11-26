#include "ui/SnipOverlay.h"
#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <string>

namespace Wincast::UI {

namespace {

constexpr wchar_t kClass[] = L"WincastSnipOverlay";
constexpr UINT_PTR kTestTimer = 1;
bool g_active = false;

struct State {
    HWND notify = nullptr;
    UINT doneMessage = 0;
    int vx = 0, vy = 0, vw = 0, vh = 0;      // the virtual screen (all monitors), in pixels
    HBITMAP bmpOrig = nullptr, bmpDim = nullptr;
    HDC dcOrig = nullptr, dcDim = nullptr;
    HGDIOBJ oldOrig = nullptr, oldDim = nullptr;
    uint8_t* bitsOrig = nullptr;
    bool dragging = false;
    bool hasSelection = false;
    POINT a = {}, b = {};                     // selection corners, in window coordinates
    bool ready = false;                       // the picker has been activated once
    bool finished = false;
    int testRect[4] = { 0, 0, 0, 0 };         // WINCAST_TEST_SNIP="x,y,w,h": picks this screen area by itself (automated tests)
    bool hasTestRect = false;
    int testStep = 0;
};

RECT SelectionRect(const State& s) {
    RECT r = { std::min(s.a.x, s.b.x), std::min(s.a.y, s.b.y), std::max(s.a.x, s.b.x), std::max(s.a.y, s.b.y) };
    r.left = std::clamp<LONG>(r.left, 0, s.vw);
    r.right = std::clamp<LONG>(r.right, 0, s.vw);
    r.top = std::clamp<LONG>(r.top, 0, s.vh);
    r.bottom = std::clamp<LONG>(r.bottom, 0, s.vh);
    return r;
}

bool MakeSurface(HDC screen, int w, int h, HBITMAP& bmp, HDC& dc, HGDIOBJ& old, uint8_t*& bits) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* p = nullptr;
    bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
    if (!bmp) return false;
    dc = CreateCompatibleDC(screen);
    old = SelectObject(dc, bmp);
    bits = static_cast<uint8_t*>(p);
    return true;
}

void FreeSurfaces(State* s) {
    if (s->dcOrig) { SelectObject(s->dcOrig, s->oldOrig); DeleteDC(s->dcOrig); }
    if (s->dcDim) { SelectObject(s->dcDim, s->oldDim); DeleteDC(s->dcDim); }
    if (s->bmpOrig) DeleteObject(s->bmpOrig);
    if (s->bmpDim) DeleteObject(s->bmpDim);
    s->dcOrig = s->dcDim = nullptr;
    s->bmpOrig = s->bmpDim = nullptr;
}

void Finish(HWND hwnd, State* s, bool keep) {
    if (s->finished) return;
    s->finished = true;
    if (GetCapture() == hwnd) ReleaseCapture();

    SnipImage* image = nullptr;
    if (keep && s->hasSelection) {
        const RECT r = SelectionRect(*s);
        const int w = r.right - r.left, h = r.bottom - r.top;
        if (w >= 8 && h >= 8) {
            image = new SnipImage;
            image->width = w;
            image->height = h;
            image->bgra.resize(static_cast<size_t>(w) * h * 4);
            GdiFlush();
            for (int y = 0; y < h; ++y) {
                const uint8_t* src = s->bitsOrig + (static_cast<size_t>(r.top + y) * s->vw + r.left) * 4;
                uint8_t* dst = image->bgra.data() + static_cast<size_t>(y) * w * 4;
                memcpy(dst, src, static_cast<size_t>(w) * 4);
                for (int x = 0; x < w; ++x) dst[x * 4 + 3] = 255; // the screen has no transparency
            }
        }
    }
    if (!PostMessageW(s->notify, s->doneMessage, reinterpret_cast<WPARAM>(image), 0)) delete image;
    DestroyWindow(hwnd);
}

void Invalidate(HWND hwnd, const RECT& r) {
    RECT inflated = { r.left - 40, r.top - 40, r.right + 40, r.bottom + 40 };
    InvalidateRect(hwnd, &inflated, FALSE);
}

void Paint(HWND hwnd, State* s) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    const RECT& p = ps.rcPaint;

    // Everything dimmed, then the chosen area at full brightness
    BitBlt(dc, p.left, p.top, p.right - p.left, p.bottom - p.top, s->dcDim, p.left, p.top, SRCCOPY);
    if (s->hasSelection) {
        const RECT r = SelectionRect(*s);
        RECT visible = {};
        if (IntersectRect(&visible, &r, &p)) {
            BitBlt(dc, visible.left, visible.top, visible.right - visible.left, visible.bottom - visible.top, s->dcOrig, visible.left, visible.top, SRCCOPY);
        }
        HPEN pen = CreatePen(PS_SOLID, 2, RGB(240, 240, 242));   // Graphite: a quiet white edge
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, r.left, r.top, r.right, r.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);

        // size label next to the corner
        const std::wstring label = std::to_wstring(r.right - r.left) + L" × " + std::to_wstring(r.bottom - r.top);
        HFONT font = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ oldFont = SelectObject(dc, font);
        SetBkMode(dc, OPAQUE);
        SetBkColor(dc, RGB(32, 32, 35));
        SetTextColor(dc, RGB(255, 255, 255));
        TextOutW(dc, r.left, std::max(0L, r.top - 26), label.c_str(), static_cast<int>(label.size()));
        SelectObject(dc, oldFont);
        DeleteObject(font);
    }

    // instructions, top centre
    {
        const std::wstring hint = L"Drag over the text you want to read   ·   Esc to cancel";
        HFONT font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ oldFont = SelectObject(dc, font);
        SIZE size = {};
        GetTextExtentPoint32W(dc, hint.c_str(), static_cast<int>(hint.size()), &size);
        // a monitor's top edge, wherever the cursor is: use the monitor under the cursor
        POINT cursor = {};
        GetCursorPos(&cursor);
        HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(mon, &mi);
        const int cx = (mi.rcMonitor.left + mi.rcMonitor.right) / 2 - s->vx;
        const int top = mi.rcMonitor.top - s->vy + 24;
        RECT pill = { cx - size.cx / 2 - 18, top, cx + size.cx / 2 + 18, top + size.cy + 14 };
        RECT dummy;
        if (IntersectRect(&dummy, &pill, &p)) {
            HBRUSH brush = CreateSolidBrush(RGB(32, 32, 35));
            HGDIOBJ oldBrush = SelectObject(dc, brush);
            HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
            RoundRect(dc, pill.left, pill.top, pill.right, pill.bottom, 20, 20);
            SelectObject(dc, oldPen);
            SelectObject(dc, oldBrush);
            DeleteObject(brush);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(236, 236, 239));
            TextOutW(dc, pill.left + 18, pill.top + 7, hint.c_str(), static_cast<int>(hint.size()));
        }
        SelectObject(dc, oldFont);
        DeleteObject(font);
    }
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    State* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wParam, lParam);

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            if (s) Paint(hwnd, s);
            else ValidateRect(hwnd, nullptr);
            return 0;

        case WM_SETCURSOR:
            SetCursor(LoadCursor(nullptr, IDC_CROSS));
            return TRUE;

        case WM_LBUTTONDOWN:
            if (!s) return 0;
            if (s->hasSelection) Invalidate(hwnd, SelectionRect(*s));
            s->dragging = true;
            s->hasSelection = true;
            s->a = s->b = { static_cast<int>(static_cast<short>(LOWORD(lParam))), static_cast<int>(static_cast<short>(HIWORD(lParam))) };
            SetCapture(hwnd);
            return 0;

        case WM_MOUSEMOVE:
            if (s && s->dragging) {
                Invalidate(hwnd, SelectionRect(*s));
                s->b = { static_cast<int>(static_cast<short>(LOWORD(lParam))), static_cast<int>(static_cast<short>(HIWORD(lParam))) };
                Invalidate(hwnd, SelectionRect(*s));
            }
            return 0;

        case WM_LBUTTONUP:
            if (s && s->dragging) {
                s->dragging = false;
                s->b = { static_cast<int>(static_cast<short>(LOWORD(lParam))), static_cast<int>(static_cast<short>(HIWORD(lParam))) };
                Finish(hwnd, s, true);
            }
            return 0;

        case WM_RBUTTONDOWN:
            if (s) Finish(hwnd, s, false);
            return 0;

        case WM_KEYDOWN:
            if (s && wParam == VK_ESCAPE) Finish(hwnd, s, false);
            return 0;

        case WM_ACTIVATE:
            // Another window took over (Alt+Tab, a notification): leave nothing dimmed on screen
            if (s && LOWORD(wParam) == WA_INACTIVE && s->ready) Finish(hwnd, s, false);
            else if (s && LOWORD(wParam) != WA_INACTIVE) s->ready = true;
            return 0;

        case WM_TIMER:
            if (s && wParam == kTestTimer && s->hasTestRect) {
                // automated tests: show the selection first so a screenshot can see it, then confirm it
                if (s->testStep == 0) {
                    s->hasSelection = true;
                    s->a = { s->testRect[0] - s->vx, s->testRect[1] - s->vy };
                    s->b = { s->testRect[0] + s->testRect[2] - s->vx, s->testRect[1] + s->testRect[3] - s->vy };
                    InvalidateRect(hwnd, nullptr, FALSE);
                    s->testStep = 1;
                } else {
                    KillTimer(hwnd, kTestTimer);
                    Finish(hwnd, s, true);
                }
            }
            return 0;

        case WM_DESTROY:
            if (s) {
                FreeSurfaces(s);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                delete s;
            }
            g_active = false;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool SnipActive() { return g_active; }

void BeginSnip(HWND notify, UINT doneMessage) {
    if (g_active) return;

    auto* s = new State;
    s->notify = notify;
    s->doneMessage = doneMessage;
    s->vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    s->vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    s->vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    s->vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    // Freeze the screen as it is right now (before the picker covers it)
    HDC screen = GetDC(nullptr);
    uint8_t* dimBits = nullptr;
    const bool ok = s->vw > 0 && s->vh > 0 &&
                    MakeSurface(screen, s->vw, s->vh, s->bmpOrig, s->dcOrig, s->oldOrig, s->bitsOrig) &&
                    MakeSurface(screen, s->vw, s->vh, s->bmpDim, s->dcDim, s->oldDim, dimBits);
    if (ok) {
        BitBlt(s->dcOrig, 0, 0, s->vw, s->vh, screen, s->vx, s->vy, SRCCOPY | CAPTUREBLT);
        GdiFlush();
        const size_t count = static_cast<size_t>(s->vw) * s->vh * 4;
        for (size_t i = 0; i < count; i += 4) { // 45% brightness
            dimBits[i] = static_cast<uint8_t>(s->bitsOrig[i] * 45 / 100);
            dimBits[i + 1] = static_cast<uint8_t>(s->bitsOrig[i + 1] * 45 / 100);
            dimBits[i + 2] = static_cast<uint8_t>(s->bitsOrig[i + 2] * 45 / 100);
            dimBits[i + 3] = 255;
        }
    }
    ReleaseDC(nullptr, screen);
    if (!ok) {
        FreeSurfaces(s);
        delete s;
        PostMessageW(notify, doneMessage, 0, 0);
        return;
    }

    wchar_t test[96] = {};
    if (GetEnvironmentVariableW(L"WINCAST_TEST_SNIP", test, ARRAYSIZE(test)) > 0) {
        s->hasTestRect = swscanf_s(test, L"%d,%d,%d,%d", &s->testRect[0], &s->testRect[1], &s->testRect[2], &s->testRect[3]) == 4;
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_CROSS);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc); // already registered the second time: harmless

    g_active = true;
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, L"Wincast snip", WS_POPUP, s->vx, s->vy, s->vw, s->vh,
                                nullptr, nullptr, wc.hInstance, s);
    if (!hwnd) {
        g_active = false;
        FreeSurfaces(s);
        delete s;
        PostMessageW(notify, doneMessage, 0, 0);
        return;
    }
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    if (s->hasTestRect) SetTimer(hwnd, kTestTimer, 900, nullptr);
}

} // namespace Wincast::UI
