#pragma once

#include <cstdint>
#include <utility>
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

// Draws numbered boxes on the picture (set-of-marks: the model names a control by its number instead of guessing
// pixels). Rectangles are in picture pixels; each pair is (box, number). Plain GDI.
void DrawMarks(Image& image, const std::vector<std::pair<RECT, int>>& marks);

// Compresses the picture to JPEG with Windows' own encoder (WIC). A few milliseconds; any thread (it sets up COM itself).
bool EncodeJpeg(const Image& image, int quality, std::vector<uint8_t>& jpeg, std::wstring& error);

// A StepCheck-sized grey picture of part of the screen, read straight off the screen (what is in front there): a few
// milliseconds, where PrintWindow has the app redraw its whole window into a bitmap
std::vector<uint8_t> ScreenThumb(const RECT& r);
// One of Wincast's own windows (the launcher, which stays on top, or a controller overlay) covers part of `r`: a picture
// off the screen would show Wincast's status changing, not the app
bool WincastCovers(const RECT& r);
// A tiny grey picture of a window (StepCheck::Thumb size): off the screen when it is in front and nothing of Wincast's
// covers it (fast, and it shows the menus and popups a step opened), otherwise the window's own drawing
std::vector<uint8_t> WindowLook(HWND hwnd);
// Waits until a window that just came to the front is ready for the next step, instead of a fixed pause: it is in front,
// answers messages, and its picture has stayed the same for `quietMs` (a fresh window paints its first screens, then
// settles). Returns as soon as it is (true), or after `maxMs` (false): the fixed pause it replaces, so never slower.
// `needFront` false: a window opened behind the others (background mode) only has to answer and settle.
bool WaitUntilSettled(HWND hwnd, int quietMs, int maxMs, bool needFront = true);

std::string Base64(const std::vector<uint8_t>& data);

} // namespace Wincast::Engine::ScreenCapture
