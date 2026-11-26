#pragma once

#include <cstdint>
#include <vector>
#include <windows.h>

namespace Wincast::UI {

// A picture of part of the screen, top-down BGRA.
struct SnipImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;
};

// "Snip" picker: freezes the screen, dims it, and lets the user drag a rectangle (Esc or right click cancels).
// When it ends, `doneMessage` is posted to `notify`: wParam = a new SnipImage (the receiver deletes it), or 0 when
// cancelled. The screen picture exists only while the picker is open and is never saved anywhere.
// Does nothing if a picker is already open. Call from the UI thread.
void BeginSnip(HWND notify, UINT doneMessage);

// True while the picker is on screen.
bool SnipActive();

} // namespace Wincast::UI
