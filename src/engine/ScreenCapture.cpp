#include "engine/ScreenCapture.h"
#include "engine/StepCheck.h"
#include <objbase.h>
#include <wincodec.h>
#include <dwmapi.h>
#include <algorithm>

#pragma comment(lib, "windowscodecs.lib")

namespace Wincast::Engine::ScreenCapture {

namespace {

// Releases a COM interface when it goes out of scope
template <typename T>
struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T** operator&() { return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

} // namespace

bool CaptureWindow(HWND hwnd, int maxDim, Image& out) {
    if (!hwnd || !IsWindow(hwnd) || IsIconic(hwnd)) return false;
    RECT rc = {};
    if (!GetWindowRect(hwnd, &rc)) return false;
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w < 8 || h < 8) return false;

    HDC screen = GetDC(nullptr);
    HDC full = CreateCompatibleDC(screen);
    HBITMAP fullBmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ oldFull = SelectObject(full, fullBmp);
    // PW_RENDERFULLCONTENT (2) also captures Chromium / DirectX content; fall back to the screen pixels
    if (!PrintWindow(hwnd, full, 2)) BitBlt(full, 0, 0, w, h, screen, rc.left, rc.top, SRCCOPY);

    // The visible frame without the invisible resize borders
    RECT frame = rc;
    DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame));
    const int cropX = std::clamp(static_cast<int>(frame.left - rc.left), 0, w - 1);
    const int cropY = std::clamp(static_cast<int>(frame.top - rc.top), 0, h - 1);
    const int cropW = std::clamp(static_cast<int>(frame.right - frame.left), 1, w - cropX);
    const int cropH = std::clamp(static_cast<int>(frame.bottom - frame.top), 1, h - cropY);

    out.source = { rc.left + cropX, rc.top + cropY, rc.left + cropX + cropW, rc.top + cropY + cropH };
    const double scale = std::min(1.0, static_cast<double>(std::max(64, maxDim)) / std::max(cropW, cropH));
    const int outW = std::max(1, static_cast<int>(cropW * scale)), outH = std::max(1, static_cast<int>(cropH * scale));

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = outW;
    bi.bmiHeader.biHeight = -outH; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC scaled = CreateCompatibleDC(screen);
    HBITMAP scaledBmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (scaledBmp && bits) {
        HGDIOBJ oldScaled = SelectObject(scaled, scaledBmp);
        SetStretchBltMode(scaled, HALFTONE);
        SetBrushOrgEx(scaled, 0, 0, nullptr);
        StretchBlt(scaled, 0, 0, outW, outH, full, cropX, cropY, cropW, cropH, SRCCOPY);
        GdiFlush();
        out.width = outW;
        out.height = outH;
        out.bgra.assign(static_cast<const uint8_t*>(bits), static_cast<const uint8_t*>(bits) + static_cast<size_t>(outW) * outH * 4);
        for (size_t i = 3; i < out.bgra.size(); i += 4) out.bgra[i] = 255; // GDI leaves alpha at 0
        SelectObject(scaled, oldScaled);
        ok = true;
    }
    if (scaledBmp) DeleteObject(scaledBmp);
    DeleteDC(scaled);
    SelectObject(full, oldFull);
    DeleteObject(fullBmp);
    DeleteDC(full);
    ReleaseDC(nullptr, screen);
    return ok;
}

void DrawMarks(Image& image, const std::vector<std::pair<RECT, int>>& marks) {
    if (marks.empty() || image.width <= 0 || image.height <= 0 || image.bgra.size() < static_cast<size_t>(image.width) * image.height * 4) return;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = image.width;
    bi.bmiHeader.biHeight = -image.height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
        return;
    }
    memcpy(bits, image.bgra.data(), static_cast<size_t>(image.width) * image.height * 4);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    // Magenta boxes and white-on-magenta numbers: a colour apps rarely use, readable on light and dark windows
    const COLORREF color = RGB(230, 0, 140);
    HPEN pen = CreatePen(PS_SOLID, 2, color);
    HBRUSH badge = CreateSolidBrush(color);
    HFONT font = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    for (const auto& [r, n] : marks) Rectangle(dc, r.left, r.top, r.right, r.bottom);
    for (const auto& [r, n] : marks) {   // the numbers last, so no box is drawn over one
        const std::wstring text = std::to_wstring(n);
        SIZE size{};
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
        RECT b = { r.left, r.top, r.left + size.cx + 6, r.top + size.cy + 1 };
        if (b.right > image.width) OffsetRect(&b, image.width - b.right, 0);
        if (b.left < 0) OffsetRect(&b, -b.left, 0);
        FillRect(dc, &b, badge);
        DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &b, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    GdiFlush();
    memcpy(image.bgra.data(), bits, static_cast<size_t>(image.width) * image.height * 4);
    for (size_t i = 3; i < image.bgra.size(); i += 4) image.bgra[i] = 255;
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBmp);
    DeleteObject(font);
    DeleteObject(badge);
    DeleteObject(pen);
    DeleteObject(bmp);
    DeleteDC(dc);
}

POINT MapToScreen(const RECT& source, int width, int height, double x, double y) {
    const double sw = static_cast<double>(source.right - source.left), sh = static_cast<double>(source.bottom - source.top);
    if (width <= 0 || height <= 0) return { source.left, source.top };
    // The middle of the picture pixel, clamped inside the source rectangle
    const double fx = std::clamp((x + 0.5) * sw / width, 0.0, std::max(0.0, sw - 1));
    const double fy = std::clamp((y + 0.5) * sh / height, 0.0, std::max(0.0, sh - 1));
    return { source.left + static_cast<LONG>(fx), source.top + static_cast<LONG>(fy) };
}

bool EncodeJpeg(const Image& image, int quality, std::vector<uint8_t>& jpeg, std::wstring& error) {
    jpeg.clear();
    if (image.width < 4 || image.height < 4 || image.bgra.size() != static_cast<size_t>(image.width) * image.height * 4) {
        error = L"The picture is empty.";
        return false;
    }
    // Windows' own encoder (WIC, plain COM: the launcher already has it loaded for icons and the controller overlay), in
    // a few milliseconds where starting a helper process took 50-150 ms (speed plan, item 17)
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // RPC_E_CHANGED_MODE: an MTA thread, also fine
    auto fail = [&](const wchar_t* why) {
        if (SUCCEEDED(com)) CoUninitialize();
        error = why;
        return false;
    };
    {
        Com<IWICImagingFactory> factory;
        Com<IWICBitmap> bitmap;
        Com<IStream> stream;
        Com<IWICBitmapEncoder> encoder;
        Com<IWICBitmapFrameEncode> frame;
        Com<IPropertyBag2> props;
        const UINT stride = static_cast<UINT>(image.width) * 4;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateBitmapFromMemory(static_cast<UINT>(image.width), static_cast<UINT>(image.height), GUID_WICPixelFormat32bppBGR,
                                                   stride, static_cast<UINT>(image.bgra.size()), const_cast<BYTE*>(image.bgra.data()), &bitmap)) ||
            FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
            FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
            FAILED(encoder->Initialize(stream.p, WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &props)))
            return fail(L"Windows couldn't compress the picture.");
        PROPBAG2 option = {};
        option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value;
        VariantInit(&value);
        value.vt = VT_R4;
        value.fltVal = static_cast<float>(std::clamp(quality, 30, 95)) / 100.0f;
        props->Write(1, &option, &value);
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;   // what the JPEG encoder takes; WriteSource converts to it
        if (FAILED(frame->Initialize(props.p)) || FAILED(frame->SetSize(static_cast<UINT>(image.width), static_cast<UINT>(image.height))) ||
            FAILED(frame->SetPixelFormat(&format)) || FAILED(frame->WriteSource(bitmap.p, nullptr)) || FAILED(frame->Commit()) ||
            FAILED(encoder->Commit()))
            return fail(L"Windows couldn't compress the picture.");
        STATSTG stat = {};
        HGLOBAL memory = nullptr;
        if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || FAILED(GetHGlobalFromStream(stream.p, &memory)) || !memory)
            return fail(L"Windows couldn't compress the picture.");
        const size_t size = static_cast<size_t>(stat.cbSize.QuadPart);
        if (const void* bytes = GlobalLock(memory)) {
            jpeg.assign(static_cast<const uint8_t*>(bytes), static_cast<const uint8_t*>(bytes) + size);
            GlobalUnlock(memory);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    if (jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) {
        jpeg.clear();
        error = L"Couldn't prepare the picture.";
        return false;
    }
    return true;
}

std::vector<uint8_t> ScreenThumb(const RECT& r) {
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 2 || h <= 2) return {};
    std::vector<uint8_t> out;
    HDC screen = GetDC(nullptr);
    if (!screen) return out;
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = StepCheck::kThumbW;
    bi.bmiHeader.biHeight = -StepCheck::kThumbH;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = mem ? CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        SetStretchBltMode(mem, HALFTONE);   // each cell the average of the pixels under it, like StepCheck::Thumb
        SetBrushOrgEx(mem, 0, 0, nullptr);
        if (StretchBlt(mem, 0, 0, StepCheck::kThumbW, StepCheck::kThumbH, screen, r.left, r.top, w, h, SRCCOPY)) {
            GdiFlush();
            out = StepCheck::Thumb(static_cast<const uint8_t*>(bits), StepCheck::kThumbW, StepCheck::kThumbH);
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return out;
}

bool WincastCovers(const RECT& r) {
    struct Probe { RECT r; bool hit = false; } probe{ r };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* p = reinterpret_cast<Probe*>(lp);
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        RECT wr{}, both{};
        if (pid == GetCurrentProcessId() && IsWindowVisible(h) && GetWindowRect(h, &wr) && IntersectRect(&both, &wr, &p->r)) {
            p->hit = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&probe));
    return probe.hit;
}

std::vector<uint8_t> WindowLook(HWND hwnd) {
    RECT wr{};
    HWND fg = GetForegroundWindow();
    const bool front = hwnd && fg && !IsIconic(hwnd) && GetAncestor(fg, GA_ROOT) == GetAncestor(hwnd, GA_ROOT);
    if (front && GetWindowRect(hwnd, &wr) && !WincastCovers(wr)) {
        std::vector<uint8_t> look = ScreenThumb(wr);
        if (!look.empty()) return look;
    }
    Image img;
    if (hwnd && CaptureWindow(hwnd, 480, img)) return StepCheck::Thumb(img.bgra.data(), img.width, img.height);
    return {};
}

bool WaitUntilSettled(HWND hwnd, int quietMs, int maxMs, bool needFront) {
    const ULONGLONG start = GetTickCount64();
    std::vector<uint8_t> last;
    ULONGLONG quietSince = 0;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        DWORD_PTR answer = 0;
        HWND fg = GetForegroundWindow();
        const bool inFront = fg && GetAncestor(fg, GA_ROOT) == GetAncestor(hwnd, GA_ROOT);
        const bool ready = hwnd && IsWindow(hwnd) && (inFront || !needFront) &&
                           SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, &answer) != 0;
        std::vector<uint8_t> look = ready ? WindowLook(hwnd) : std::vector<uint8_t>{};
        const double changed = look.empty() || last.empty() ? -1.0 : StepCheck::ChangedShare(last, look);
        if (ready && changed >= 0 && changed <= 0.01) {
            if (!quietSince) quietSince = now;
            if (now - quietSince >= static_cast<ULONGLONG>(quietMs)) return true;
        } else {
            quietSince = 0;
        }
        last = std::move(look);
        if (GetTickCount64() - start >= static_cast<ULONGLONG>(std::max(0, maxMs))) return false;
        Sleep(50);
    }
}

std::string Base64(const std::vector<uint8_t>& data) {
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < data.size(); i += 3) {
        const uint32_t v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
        out += table[(v >> 18) & 63];
        out += table[(v >> 12) & 63];
        out += table[(v >> 6) & 63];
        out += table[v & 63];
    }
    if (i < data.size()) {
        uint32_t v = data[i] << 16;
        if (i + 1 < data.size()) v |= data[i + 1] << 8;
        out += table[(v >> 18) & 63];
        out += table[(v >> 12) & 63];
        out += i + 1 < data.size() ? table[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

} // namespace Wincast::Engine::ScreenCapture
