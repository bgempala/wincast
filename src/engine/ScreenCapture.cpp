#include "engine/ScreenCapture.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <dwmapi.h>
#include <algorithm>
#include <atomic>
#include <thread>

namespace Wincast::Engine::ScreenCapture {

namespace {

bool WriteAll(HANDLE h, const void* data, size_t bytes) {
    auto* p = static_cast<const uint8_t*>(data);
    while (bytes > 0) {
        DWORD n = 0;
        if (!WriteFile(h, p, static_cast<DWORD>(std::min<size_t>(bytes, 1 << 20)), &n, nullptr) || n == 0) return false;
        p += n;
        bytes -= n;
    }
    return true;
}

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
    const std::wstring exe = Util::GetExeDir() + L"\\WincastOcr.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = L"WincastOcr.exe is missing next to Wincast.exe.";
        return false;
    }

    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
    HANDLE outRead = nullptr, outWrite = nullptr, inRead = nullptr, inWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0)) { error = L"Couldn't start the picture helper."; return false; }
    if (!CreatePipe(&inRead, &inWrite, &sa, 0)) {
        CloseHandle(outRead);
        CloseHandle(outWrite);
        error = L"Couldn't start the picture helper.";
        return false;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmd = L"\"" + exe + L"\" --jpeg " + std::to_wstring(std::clamp(quality, 30, 95));
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = inRead;
    si.hStdOutput = outWrite;
    si.hStdError = outWrite;
    PROCESS_INFORMATION pi = {};
    const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                        nullptr, nullptr, &si, &pi);
    CloseHandle(outWrite);
    CloseHandle(inRead);
    if (!started) {
        CloseHandle(outRead);
        CloseHandle(inWrite);
        error = L"Couldn't start the picture helper.";
        return false;
    }
    CloseHandle(pi.hThread);

    std::thread feeder([inWrite, &image]() {
        const uint32_t header[2] = { static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height) };
        if (WriteAll(inWrite, header, sizeof(header))) WriteAll(inWrite, image.bgra.data(), image.bgra.size());
        CloseHandle(inWrite);
    });
    std::atomic<bool> done{ false }, timedOut{ false };
    std::thread watchdog([&]() {
        for (int i = 0; i < 150 && !done; ++i) Sleep(100);   // 15 s
        if (!done) { timedOut = true; TerminateProcess(pi.hProcess, 1); }
    });

    std::string output;
    char buf[65536];
    DWORD n = 0;
    while (ReadFile(outRead, buf, sizeof(buf), &n, nullptr) && n > 0) output.append(buf, n);
    done = true;
    watchdog.join();
    feeder.join();
    CloseHandle(outRead);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);

    if (timedOut) { error = L"Preparing the picture took too long."; return false; }
    if (code != 0 || output.size() < 4 || static_cast<uint8_t>(output[0]) != 0xFF || static_cast<uint8_t>(output[1]) != 0xD8) {
        error = output.empty() || (output.size() >= 2 && static_cast<uint8_t>(output[0]) == 0xFF) ? L"Couldn't prepare the picture." : Util::ToWide(output);
        return false;
    }
    jpeg.assign(output.begin(), output.end());
    return true;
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
