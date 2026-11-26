#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::ScreenCapture {

// A picture of one app window for the AI: read its text (OCR) or show it to a vision model.
struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> bgra;   // top-down, 4 bytes per pixel
    RECT source{};               // the part of the screen it shows (physical pixels), for turning picture points into clicks
};

// A point in a picture of `source` that is width x height pixels -> the screen point it shows.
POINT MapToScreen(const RECT& source, int width, int height, double x, double y);

// Draws the window into a bitmap (PrintWindow, so Wincast's own window on top doesn't get in the way), scaled so
// the longer side is at most maxDim pixels. Plain GDI: nothing extra is loaded.
bool CaptureWindow(HWND hwnd, int maxDim, Image& out);

// Compresses the picture to JPEG in WincastOcr.exe (--jpeg), so the image encoder never loads into the launcher.
// Blocks for a fraction of a second; call from a worker thread.
bool EncodeJpeg(const Image& image, int quality, std::vector<uint8_t>& jpeg, std::wstring& error);

std::string Base64(const std::vector<uint8_t>& data);

} // namespace Wincast::Engine::ScreenCapture
