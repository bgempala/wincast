#pragma once

#include <string>
#include <string_view>
#include <windows.h>

namespace Wincast::Util {

// Another program (a clipboard manager, a sync tool) often has the clipboard open for a few milliseconds right
// after it changed. Opening it once and giving up would make copy and paste fail at random.
inline bool OpenClipboardPatiently() {
    for (int attempt = 0; attempt < 25; ++attempt) {
        if (OpenClipboard(nullptr)) return true;
        Sleep(10);
    }
    return false;
}

inline bool CopyToClipboard(std::wstring_view text) {
    if (!OpenClipboardPatiently()) {
        return false;
    }
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hGlob) {
        CloseClipboard();
        return false;
    }
    wchar_t* pData = static_cast<wchar_t*>(GlobalLock(hGlob));
    if (!pData) {
        GlobalFree(hGlob);
        CloseClipboard();
        return false;
    }
    memcpy(pData, text.data(), text.size() * sizeof(wchar_t));
    pData[text.size()] = L'\0';
    GlobalUnlock(hGlob);

    SetClipboardData(CF_UNICODETEXT, hGlob);
    CloseClipboard();
    return true;
}

inline std::wstring GetClipboardText() {
    if (!OpenClipboardPatiently()) {
        return {};
    }
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (!hData) {
        CloseClipboard();
        return {};
    }
    const wchar_t* pData = static_cast<const wchar_t*>(GlobalLock(hData));
    if (!pData) {
        CloseClipboard();
        return {};
    }
    std::wstring result(pData);
    GlobalUnlock(hData);
    CloseClipboard();
    return result;
}

} // namespace Wincast::Util
