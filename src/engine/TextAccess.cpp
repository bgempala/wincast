#include "engine/TextAccess.h"
#include "engine/Automation.h"
#include "utils/StringUtil.h"
#include "utils/PathUtil.h"
#include "utils/InputTag.h"
#include <objbase.h>
#include <oleauto.h>
#include <unknwn.h>
#include <UIAutomationClient.h>
#include <algorithm>
#include <memory>
#include <vector>

namespace Wincast::Engine::TextAccess {

namespace {

template <class T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { if (p) p->Release(); }
    T** operator&() { if (p) { p->Release(); p = nullptr; } return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

struct ComScope {
    bool initialised = false;
    ComScope() { initialised = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)); }
    ~ComScope() { if (initialised) CoUninitialize(); }
};

// ---- Clipboard snapshot -----------------------------------------------------------------------

struct ClipFormat {
    UINT format = 0;
    std::vector<BYTE> bytes;
};
using ClipSnapshot = std::vector<ClipFormat>;

bool OpenClipboardRetry() {
    for (int i = 0; i < 25; ++i) {
        if (OpenClipboard(nullptr)) return true;
        Sleep(10);
    }
    return false;
}

// Formats whose handle is a GDI object, not memory: Windows rebuilds them from the DIB, so skipping is safe.
bool IsGdiFormat(UINT f) {
    return f == CF_BITMAP || f == CF_METAFILEPICT || f == CF_PALETTE || f == CF_ENHMETAFILE || f == CF_OWNERDISPLAY ||
           (f >= CF_DSPTEXT && f <= CF_DSPENHMETAFILE) || (f >= CF_GDIOBJFIRST && f <= CF_GDIOBJLAST);
}

ClipSnapshot TakeSnapshot() {
    ClipSnapshot snap;
    if (!OpenClipboardRetry()) return snap;
    for (UINT f = EnumClipboardFormats(0); f != 0; f = EnumClipboardFormats(f)) {
        if (IsGdiFormat(f)) continue;
        HANDLE h = GetClipboardData(f);
        if (!h) continue;
        SIZE_T size = GlobalSize(h);
        if (size == 0 || size > 64u * 1024 * 1024) continue;
        const void* data = GlobalLock(h);
        if (!data) continue;
        ClipFormat cf;
        cf.format = f;
        cf.bytes.assign(static_cast<const BYTE*>(data), static_cast<const BYTE*>(data) + size);
        GlobalUnlock(h);
        snap.push_back(std::move(cf));
    }
    CloseClipboard();
    return snap;
}

bool SetBytes(UINT format, const void* data, size_t size) {
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!mem) return false;
    void* dst = GlobalLock(mem);
    if (!dst) { GlobalFree(mem); return false; }
    memcpy(dst, data, size);
    GlobalUnlock(mem);
    if (!SetClipboardData(format, mem)) { GlobalFree(mem); return false; }
    return true;
}

void RestoreSnapshot(const ClipSnapshot& snap) {
    if (!OpenClipboardRetry()) return;
    EmptyClipboard();
    for (const auto& cf : snap) SetBytes(cf.format, cf.bytes.data(), cf.bytes.size());
    CloseClipboard();
}

// Temporary text that Windows' clipboard history and cloud sync must not keep.
bool SetTemporaryText(const std::wstring& text) {
    if (!OpenClipboardRetry()) return false;
    EmptyClipboard();
    bool ok = SetBytes(CF_UNICODETEXT, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
    const DWORD zero = 0;
    const BYTE one = 1;
    if (UINT f = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing")) SetBytes(f, &one, 1);
    if (UINT f = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory")) SetBytes(f, &zero, sizeof(zero));
    if (UINT f = RegisterClipboardFormatW(L"CanUploadToCloudClipboard")) SetBytes(f, &zero, sizeof(zero));
    CloseClipboard();
    return ok;
}

std::wstring ReadClipboardText() {
    if (!OpenClipboardRetry()) return {};
    std::wstring out;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            out = p;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

// ---- Keys -------------------------------------------------------------------------------------

void WaitForModifiersUp(DWORD maxMs) {
    const int mods[] = { VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN };
    for (DWORD waited = 0; waited < maxMs; waited += 15) {
        bool anyDown = false;
        for (int vk : mods) anyDown = anyDown || (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (!anyDown) return;
        Sleep(15);
    }
}

void SendCtrlChord(WORD key) {
    INPUT in[4] = {};
    for (int i = 0; i < 4; ++i) in[i].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_CONTROL;
    in[1].ki.wVk = key;
    in[2].ki.wVk = key;
    in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = VK_CONTROL;
    in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}

// ---- UI Automation ----------------------------------------------------------------------------

// True when the focused control exposes a text pattern; `out` is then its selection (possibly empty).
bool SelectionFromUia(std::wstring& out) {
    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) return false;

    ComPtr<IUIAutomationElement> focused;
    if (FAILED(uia->GetFocusedElement(&focused)) || !focused) return false;

    ComPtr<IUIAutomationTextPattern> pattern;
    if (FAILED(focused->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern))) || !pattern) return false;

    ComPtr<IUIAutomationTextRangeArray> ranges;
    if (FAILED(pattern->GetSelection(&ranges)) || !ranges) return false;

    int count = 0;
    ranges->get_Length(&count);
    for (int i = 0; i < count && out.size() < 200000; ++i) {
        ComPtr<IUIAutomationTextRange> range;
        if (FAILED(ranges->GetElement(i, &range)) || !range) continue;
        BSTR text = nullptr;
        if (SUCCEEDED(range->GetText(200000, &text)) && text) {
            out.append(text, SysStringLen(text));
            SysFreeString(text);
        }
    }
    return true;
}

} // namespace

std::wstring SelectionInWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return {};
    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) return {};
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return {};

    VARIANT vTrue; vTrue.vt = VT_BOOL; vTrue.boolVal = VARIANT_TRUE;
    ComPtr<IUIAutomationCondition> hasText;
    if (FAILED(uia->CreatePropertyCondition(UIA_IsTextPatternAvailablePropertyId, vTrue, &hasText)) || !hasText) return {};
    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAll(TreeScope_Subtree, hasText.p, &found)) || !found) return {};

    int count = 0;
    found->get_Length(&count);
    for (int i = 0; i < count && i < 12; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(found->GetElement(i, &el)) || !el) continue;
        ComPtr<IUIAutomationTextPattern> pattern;
        if (FAILED(el->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern))) || !pattern) continue;
        ComPtr<IUIAutomationTextRangeArray> ranges;
        if (FAILED(pattern->GetSelection(&ranges)) || !ranges) continue;
        int n = 0;
        ranges->get_Length(&n);
        std::wstring text;
        for (int r = 0; r < n && text.size() < 100000; ++r) {
            ComPtr<IUIAutomationTextRange> range;
            if (FAILED(ranges->GetElement(r, &range)) || !range) continue;
            BSTR b = nullptr;
            if (SUCCEEDED(range->GetText(100000, &b)) && b) {
                text.append(b, SysStringLen(b));
                SysFreeString(b);
            }
        }
        if (!Util::TrimW(text).empty()) return text;
    }
    return {};
}

bool IsTerminalWindow(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    static const wchar_t* terminals[] = {
        L"ConsoleWindowClass", L"CASCADIA_HOSTING_WINDOW_CLASS", L"VirtualConsoleClass", L"mintty", L"PuTTY",
        L"Alacritty", L"org.wezfurlong.wezterm", L"kitty", L"TMobaXterm"
    };
    for (const wchar_t* t : terminals) {
        if (_wcsicmp(cls, t) == 0) return true;
    }
    return false;
}

Selection Capture(HWND target) {
    Selection sel;
    ComScope com;

    HWND focus = target ? target : GetForegroundWindow();
    sel.terminal = IsTerminalWindow(focus);

    std::wstring uiaText;
    const bool uiaWorked = SelectionFromUia(uiaText);
    Util::TestLog(L"capture: uia worked=" + std::to_wstring(uiaWorked) + L" chars=" + std::to_wstring(uiaText.size()) +
                  L" terminal=" + std::to_wstring(sel.terminal));
    if (uiaWorked && !Util::TrimW(uiaText).empty()) {
        sel.text = uiaText;
        return sel;
    }
    if (sel.terminal) return sel; // Ctrl+C would interrupt the running program

    // Ctrl+C round trip. A sentinel tells "nothing was copied" apart from "the clipboard already held this".
    ClipSnapshot snapshot = TakeSnapshot();
    const std::wstring sentinel = L"\x1\x2wincast-selection-probe\x3\x4";
    if (!SetTemporaryText(sentinel)) return sel;
    const DWORD seqAfterSet = GetClipboardSequenceNumber();

    WaitForModifiersUp(600); // the hotkey's own Ctrl/Alt must be released or the app sees Ctrl+Alt+C
    SendCtrlChord('C');
    for (int i = 0; i < 30 && GetClipboardSequenceNumber() == seqAfterSet; ++i) Sleep(20);
    Util::TestLog(L"capture: clipboard changed after Ctrl+C=" + std::to_wstring(GetClipboardSequenceNumber() != seqAfterSet) +
                  L" foreground=" + std::to_wstring(reinterpret_cast<uintptr_t>(GetForegroundWindow())));

    if (GetClipboardSequenceNumber() != seqAfterSet) {
        std::wstring copied = ReadClipboardText();
        if (copied != sentinel) sel.text = copied;
        sel.viaClipboard = true;
    }
    RestoreSnapshot(snapshot);
    return sel;
}

bool IsPasswordFieldFocused() {
    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) return true; // can't tell: don't type
    ComPtr<IUIAutomationElement> focused;
    if (FAILED(uia->GetFocusedElement(&focused)) || !focused) return false;
    BOOL isPassword = FALSE;
    return SUCCEEDED(focused->get_CurrentIsPassword(&isPassword)) && isPassword;
}

bool ReplaceTypedText(HWND target, size_t eraseChars, const std::wstring& text) {
    if (!target || !IsWindow(target) || IsTerminalWindow(target) || text.empty()) return false;
    if (GetForegroundWindow() != target) return false; // the user already moved on
    if (IsPasswordFieldFocused()) return false;

    auto key = [](WORD vk, WORD scan, DWORD flags) {
        INPUT in = {};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.wScan = scan;
        in.ki.dwFlags = flags;
        in.ki.dwExtraInfo = kOwnInputTag; // our own hook must not take this for typing
        return in;
    };

    std::vector<INPUT> batch;
    for (size_t i = 0; i < eraseChars; ++i) {
        batch.push_back(key(VK_BACK, 0, 0));
        batch.push_back(key(VK_BACK, 0, KEYEVENTF_KEYUP));
    }
    if (!batch.empty()) SendInput(static_cast<UINT>(batch.size()), batch.data(), sizeof(INPUT));

    if (text.find(L'\n') != std::wstring::npos) {
        std::wstring crlf;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == L'\n' && (i == 0 || text[i - 1] != L'\r')) crlf += L'\r';
            crlf += text[i];
        }
        Sleep(30);
        return Replace(target, crlf);
    }

    batch.clear();
    for (wchar_t c : text) {
        batch.push_back(key(0, c, KEYEVENTF_UNICODE));
        batch.push_back(key(0, c, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));
        if (batch.size() >= 200) {
            SendInput(static_cast<UINT>(batch.size()), batch.data(), sizeof(INPUT));
            batch.clear();
        }
    }
    if (!batch.empty()) SendInput(static_cast<UINT>(batch.size()), batch.data(), sizeof(INPUT));
    return true;
}

bool Replace(HWND target, const std::wstring& text) {
    if (!target || !IsWindow(target) || IsTerminalWindow(target)) return false;
    if (!Automation::BringToForeground(target)) return false;
    Sleep(80);
    WaitForModifiersUp(400);

    ComScope com;
    ClipSnapshot snapshot = TakeSnapshot();
    if (!SetTemporaryText(text)) return false;
    SendCtrlChord('V');
    Sleep(400); // the app reads the clipboard asynchronously: give it time before it is restored
    RestoreSnapshot(snapshot);
    return true;
}

} // namespace Wincast::Engine::TextAccess
