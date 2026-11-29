#include "engine/Automation.h"
#include "engine/AppScanner.h"
#include "engine/TextAccess.h"
#include "hotkey/HotkeyRules.h"
#include "utils/StringUtil.h"
#include <objbase.h>
#include <oleauto.h>
#include <unknwn.h>
#include <UIAutomationClient.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <memory>
#include <filesystem>
#include <set>

namespace Wincast::Engine::Automation {

namespace {

template <class T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& o) noexcept : p(o.p) { o.p = nullptr; }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != std::addressof(o)) { reset(); p = o.p; o.p = nullptr; }
        return *this;
    }
    ~ComPtr() { reset(); }
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T** operator&() { reset(); return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

struct ComScope {
    bool initialised = false;
    ComScope() { initialised = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
    ~ComScope() { if (initialised) CoUninitialize(); }
};

std::wstring ExeStemOf(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD len = ARRAYSIZE(buf);
    std::wstring stem;
    if (QueryFullProcessImageNameW(process, 0, buf, &len)) {
        stem = Util::ToLowerW(std::filesystem::path(buf).stem().wstring());
    }
    CloseHandle(process);
    return stem;
}

struct WindowInfo {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring title;       // lower-case
    std::wstring titleRaw;
    std::wstring exeStem;     // lower-case
};

std::vector<WindowInfo> EnumAppWindows() {
    std::vector<WindowInfo> windows;
    const DWORD self = GetCurrentProcessId();

    struct Ctx { std::vector<WindowInfo>* out; DWORD self; } ctx{ &windows, self };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) != nullptr) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return TRUE;
        int len = GetWindowTextLengthW(h);
        if (len <= 0) return TRUE;

        BOOL cloaked = FALSE;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == c->self) return TRUE;

        std::wstring title(static_cast<size_t>(len) + 1, L'\0');
        GetWindowTextW(h, title.data(), len + 1);
        title.resize(static_cast<size_t>(len));

        WindowInfo info;
        info.hwnd = h;
        info.pid = pid;
        info.titleRaw = title;
        info.title = Util::ToLowerW(title);
        info.exeStem = ExeStemOf(pid);
        c->out->push_back(std::move(info));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return windows;
}

// Best running window for an app name ("whatsapp", "chrome", "notepad"), or nullptr.
const WindowInfo* BestWindowFor(const std::vector<WindowInfo>& windows, const std::wstring& nameLower) {
    const WindowInfo* best = nullptr;
    int bestScore = 0;
    for (const auto& w : windows) {
        int score = 0;
        const bool hostProcess = (w.exeStem == L"applicationframehost");
        if (!hostProcess && !w.exeStem.empty()) {
            if (w.exeStem == nameLower) score = 100;
            else if (w.exeStem.find(nameLower) != std::wstring::npos) score = 80;
            else if (w.exeStem.size() >= 4 && nameLower.find(w.exeStem) != std::wstring::npos) score = 70;
        }
        if (score < 60 && w.title.find(nameLower) != std::wstring::npos) score = std::max(score, 60);
        if (score > bestScore) { bestScore = score; best = &w; }
    }
    return bestScore >= 60 ? best : nullptr;
}

bool IsInteresting(CONTROLTYPEID type) {
    switch (type) {
        case UIA_ButtonControlTypeId:
        case UIA_CheckBoxControlTypeId:
        case UIA_ComboBoxControlTypeId:
        case UIA_EditControlTypeId:
        case UIA_HyperlinkControlTypeId:
        case UIA_ListItemControlTypeId:
        case UIA_MenuItemControlTypeId:
        case UIA_RadioButtonControlTypeId:
        case UIA_TabItemControlTypeId:
        case UIA_SplitButtonControlTypeId:
        case UIA_TreeItemControlTypeId:
        case UIA_DocumentControlTypeId:
        case UIA_DataItemControlTypeId:
            return true;
        default:
            return false;
    }
}

const wchar_t* TypeLabel(CONTROLTYPEID type) {
    switch (type) {
        case UIA_ButtonControlTypeId: return L"Button";
        case UIA_CheckBoxControlTypeId: return L"Checkbox";
        case UIA_ComboBoxControlTypeId: return L"Dropdown";
        case UIA_EditControlTypeId: return L"Text box";
        case UIA_HyperlinkControlTypeId: return L"Link";
        case UIA_ListItemControlTypeId: return L"List item";
        case UIA_MenuItemControlTypeId: return L"Menu item";
        case UIA_RadioButtonControlTypeId: return L"Radio";
        case UIA_TabItemControlTypeId: return L"Tab";
        case UIA_SplitButtonControlTypeId: return L"Button";
        case UIA_TreeItemControlTypeId: return L"Tree item";
        case UIA_DocumentControlTypeId: return L"Text area";
        case UIA_DataItemControlTypeId: return L"Item";
        default: return L"Control";
    }
}

struct Control {
    std::wstring name;
    CONTROLTYPEID type = 0;
    ComPtr<IUIAutomationElement> element;
    RECT rect{};             // on screen (physical pixels); empty when it has no box
};

bool CollectControls(IUIAutomation* uia, HWND hwnd, std::vector<Control>& out, int maxScan) {
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return false;

    VARIANT vFalse; vFalse.vt = VT_BOOL; vFalse.boolVal = VARIANT_FALSE;
    VARIANT vTrue;  vTrue.vt = VT_BOOL;  vTrue.boolVal = VARIANT_TRUE;
    ComPtr<IUIAutomationCondition> notOffscreen, enabled, both;
    uia->CreatePropertyCondition(UIA_IsOffscreenPropertyId, vFalse, &notOffscreen);
    uia->CreatePropertyCondition(UIA_IsEnabledPropertyId, vTrue, &enabled);
    if (!notOffscreen || !enabled || FAILED(uia->CreateAndCondition(notOffscreen.p, enabled.p, &both))) return false;

    ComPtr<IUIAutomationCacheRequest> cache;
    if (FAILED(uia->CreateCacheRequest(&cache)) || !cache) return false;
    cache->AddProperty(UIA_NamePropertyId);
    cache->AddProperty(UIA_ControlTypePropertyId);
    cache->AddProperty(UIA_BoundingRectanglePropertyId);
    cache->put_TreeScope(TreeScope_Element);

    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, both.p, cache.p, &found)) || !found) return false;

    int count = 0;
    found->get_Length(&count);
    int unnamedKept = 0;
    for (int i = 0; i < count && i < maxScan; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(found->GetElement(i, &el)) || !el) continue;

        CONTROLTYPEID type = 0;
        el->get_CachedControlType(&type);
        if (!IsInteresting(type)) continue;

        BSTR bname = nullptr;
        el->get_CachedName(&bname);
        std::wstring name = bname ? std::wstring(bname, SysStringLen(bname)) : std::wstring();
        SysFreeString(bname);
        name = Util::TrimW(name);
        for (auto& c : name) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        if (name.size() > 70) name.resize(70);

        if (name.empty()) {
            // Unnamed text boxes / text areas are still useful targets to focus and type into
            if ((type == UIA_EditControlTypeId || type == UIA_DocumentControlTypeId) && unnamedKept < 3) ++unnamedKept;
            else continue;
        }

        Control c;
        c.name = std::move(name);
        c.type = type;
        el->get_CachedBoundingRectangle(&c.rect);
        c.element = std::move(el);
        out.push_back(std::move(c));
    }
    return true;
}

bool CreateUia(ComPtr<IUIAutomation>& uia) {
    return SUCCEEDED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) && uia;
}

// The controls the model is shown, one per line ("Button: New chat"), duplicates dropped. The position in this
// list is the control's number: [1], [2]... The same function feeds the listing and the click-by-number lookup,
// so a number always means the control that was shown next to it.
struct Labeled {
    size_t index = 0;        // into the control vector
    std::wstring line;       // "Button: New chat"
};

std::vector<Labeled> LabelControls(const std::vector<Control>& controls, size_t maxItems) {
    std::vector<Labeled> out;
    std::set<std::wstring> seen;
    for (size_t i = 0; i < controls.size() && out.size() < maxItems; ++i) {
        const auto& c = controls[i];
        std::wstring label = c.name.empty() ? L"(unnamed)" : c.name;
        std::wstring line = std::wstring(TypeLabel(c.type)) + L": " + label;
        if (!seen.insert(line).second) continue;
        out.push_back({ i, std::move(line) });
    }
    return out;
}

// "7", "#7" or "[7]" -> 7; anything else (a control name) -> 0.
int ParseControlNumber(const std::wstring& text) {
    std::wstring t = Util::TrimW(text);
    if (!t.empty() && t.front() == L'#') t.erase(0, 1);
    if (t.size() >= 2 && t.front() == L'[' && t.back() == L']') t = t.substr(1, t.size() - 2);
    t = Util::TrimW(t);
    if (t.empty() || t.size() > 4) return 0;
    for (wchar_t c : t) if (c < L'0' || c > L'9') return 0;
    return _wtoi(t.c_str());
}

// Best control for a name: exact > starts-with > contains. -1 when nothing fits.
int BestByName(const std::vector<Control>& controls, const std::wstring& wantedLower) {
    int bestIdx = -1, bestRank = 0;
    for (size_t i = 0; i < controls.size(); ++i) {
        std::wstring n = Util::ToLowerW(controls[i].name);
        int rank = 0;
        if (n == wantedLower) rank = 3;
        else if (!n.empty() && n.rfind(wantedLower, 0) == 0) rank = 2;
        else if (!n.empty() && n.find(wantedLower) != std::wstring::npos) rank = 1;
        else if (!n.empty() && wantedLower.find(n) != std::wstring::npos && n.size() >= 4) rank = 1;
        if (rank > bestRank) { bestRank = rank; bestIdx = static_cast<int>(i); }
    }
    return bestIdx;
}

void SendKeyEvent(WORD vk, bool up) {
    INPUT in = {};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    bool extended = vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END ||
                    vk == VK_PRIOR || vk == VK_NEXT || vk == VK_INSERT || vk == VK_DELETE || vk == VK_DIVIDE;
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    SendInput(1, &in, sizeof(in));
}

} // namespace

bool BringToForeground(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);

    HWND fg = GetForegroundWindow();
    DWORD curThread = GetCurrentThreadId();
    DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD targetThread = GetWindowThreadProcessId(hwnd, nullptr);
    if (fgThread && fgThread != curThread) AttachThreadInput(curThread, fgThread, TRUE);
    if (targetThread && targetThread != curThread) AttachThreadInput(curThread, targetThread, TRUE);

    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);

    if (fgThread && fgThread != curThread) AttachThreadInput(curThread, fgThread, FALSE);
    if (targetThread && targetThread != curThread) AttachThreadInput(curThread, targetThread, FALSE);

    for (int i = 0; i < 20; ++i) {
        HWND now = GetForegroundWindow();
        if (now == hwnd) return true;
        DWORD pidNow = 0, pidWanted = 0;
        GetWindowThreadProcessId(now, &pidNow);
        GetWindowThreadProcessId(hwnd, &pidWanted);
        if (now && pidNow == pidWanted) return true; // a child/popup of the same app
        Sleep(50);
    }
    return false;
}

bool CurrentForeignWindow(Target& out) {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return false;
    out.hwnd = fg;
    out.pid = pid;
    int len = GetWindowTextLengthW(fg);
    out.title.assign(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(fg, out.title.data(), len + 1);
    out.title.resize(static_cast<size_t>(std::max(len, 0)));
    return true;
}

HWND AppWindowInFront(const std::wstring& name, HWND fg) {
    if (!fg || !IsWindow(fg)) return nullptr;
    const std::wstring wanted = Util::ToLowerW(Util::TrimW(name));
    if (wanted.empty()) return nullptr;
    HWND root = GetAncestor(fg, GA_ROOTOWNER);
    if (!root) root = fg;
    if (IsIconic(root)) return nullptr;
    const auto windows = EnumAppWindows();
    const WindowInfo* w = BestWindowFor(windows, wanted);
    if (!w) return nullptr;
    if (w->hwnd == root || w->hwnd == fg) return root;
    const std::wstring exe = AppOfWindow(root);
    if (!exe.empty() && exe != L"applicationframehost" && exe == w->exeStem) return root;
    return nullptr;
}

bool FocusApp(const std::wstring& name, Target& out, std::wstring& error) {
    const std::wstring wanted = Util::ToLowerW(Util::TrimW(name));
    if (wanted.empty()) {
        error = L"No app name given.";
        return false;
    }

    HWND hit = nullptr;
    auto refresh = [&]() {
        auto windows = EnumAppWindows();
        if (const WindowInfo* w = BestWindowFor(windows, wanted)) {
            hit = w->hwnd;
            out.pid = w->pid;
            out.title = w->titleRaw;
        }
    };

    refresh();
    bool launched = false;
    if (!hit) {
        auto apps = AppScanner::Instance().SearchApps(name, 1);
        if (apps.empty() && !AppScanner::Instance().HasScanned()) {
            // A process that never listed the installed apps (Wincast's MCP server, the eval): list them once now
            AppScanner::Instance().StartScanAsync();
            AppScanner::Instance().WaitForInitialScan();
            apps = AppScanner::Instance().SearchApps(name, 1);
        }
        if (apps.empty()) {
            error = L"Couldn't find an app called “" + name + L"”.";
            return false;
        }
        const DWORD previousForegroundPid = [] { DWORD p = 0; GetWindowThreadProcessId(GetForegroundWindow(), &p); return p; }();
        if (!AppScanner::Instance().ExecuteItem(apps[0], ActionType::Open)) {
            error = L"Couldn't start " + apps[0].title + L".";
            return false;
        }
        launched = true;

        // Wait for its window; match by the app's real title too (it may differ from what was asked for)
        const std::wstring titleLower = apps[0].titleLower.empty() ? Util::ToLowerW(apps[0].title) : apps[0].titleLower;
        for (int i = 0; i < 50 && !hit; ++i) {
            Sleep(200);
            refresh();
            if (!hit) {
                auto windows = EnumAppWindows();
                if (const WindowInfo* w = BestWindowFor(windows, titleLower)) {
                    hit = w->hwnd; out.pid = w->pid; out.title = w->titleRaw;
                }
            }
            if (!hit) {
                // Last resort: a new foreign window took the foreground
                HWND fg = GetForegroundWindow();
                DWORD pid = 0;
                GetWindowThreadProcessId(fg, &pid);
                if (fg && pid != GetCurrentProcessId() && pid != previousForegroundPid && IsWindowVisible(fg) && i > 4) {
                    hit = fg; out.pid = pid;
                }
            }
        }
    }

    if (!hit) {
        error = L"“" + name + L"” didn't show a window in time.";
        return false;
    }

    out.hwnd = hit;
    if (!BringToForeground(hit)) {
        error = L"Couldn't bring “" + name + L"” to the front.";
        return false;
    }
    Sleep(launched ? 1200 : 300); // let a fresh window finish loading
    return true;
}

std::vector<RECT> ClickableRects(HWND hwnd, int maxItems, int timeoutMs) {
    std::vector<RECT> out;
    ComPtr<IUIAutomation> uia;
    if (!hwnd || !CreateUia(uia)) return out;
    // big apps (browsers) can have huge trees: let UI Automation give up instead of hanging the hop
    ComPtr<IUIAutomation2> uia2;
    if (SUCCEEDED(uia->QueryInterface(IID_PPV_ARGS(&uia2))) && uia2) {
        uia2->put_TransactionTimeout(static_cast<DWORD>(std::max(50, timeoutMs)));
        uia2->put_ConnectionTimeout(static_cast<DWORD>(std::max(100, timeoutMs * 2)));
    }
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return out;
    VARIANT vFalse; vFalse.vt = VT_BOOL; vFalse.boolVal = VARIANT_FALSE;
    VARIANT vTrue;  vTrue.vt = VT_BOOL;  vTrue.boolVal = VARIANT_TRUE;
    ComPtr<IUIAutomationCondition> notOffscreen, enabled, both;
    uia->CreatePropertyCondition(UIA_IsOffscreenPropertyId, vFalse, &notOffscreen);
    uia->CreatePropertyCondition(UIA_IsEnabledPropertyId, vTrue, &enabled);
    if (!notOffscreen || !enabled || FAILED(uia->CreateAndCondition(notOffscreen.p, enabled.p, &both))) return out;
    ComPtr<IUIAutomationCacheRequest> cache;
    if (FAILED(uia->CreateCacheRequest(&cache)) || !cache) return out;
    cache->AddProperty(UIA_ControlTypePropertyId);
    cache->AddProperty(UIA_BoundingRectanglePropertyId);
    cache->put_TreeScope(TreeScope_Element);
    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, both.p, cache.p, &found)) || !found) return out;
    int count = 0;
    found->get_Length(&count);
    RECT win = {};
    GetWindowRect(hwnd, &win);
    for (int i = 0; i < count && static_cast<int>(out.size()) < maxItems; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(found->GetElement(i, &el)) || !el) continue;
        CONTROLTYPEID type = 0;
        el->get_CachedControlType(&type);
        if (!IsInteresting(type)) continue;
        RECT r = {};
        if (FAILED(el->get_CachedBoundingRectangle(&r))) continue;
        if (r.right - r.left < 6 || r.bottom - r.top < 6) continue;
        // only what is inside the window (scrolled-away rows report positions outside it)
        RECT clip;
        if (!IntersectRect(&clip, &r, &win)) continue;
        out.push_back(clip);
    }
    return out;
}

namespace {
std::wstring MenuText(HMENU menu, UINT pos) {
    MENUITEMINFOW mi{ sizeof(mi) };
    mi.fMask = MIIM_STRING;
    mi.dwTypeData = nullptr;
    if (!GetMenuItemInfoW(menu, pos, TRUE, &mi) || mi.cch == 0 || mi.cch > 512) return {};
    std::wstring text(mi.cch + 1, L'\0');
    mi.dwTypeData = text.data();
    mi.cch = static_cast<UINT>(text.size());
    if (!GetMenuItemInfoW(menu, pos, TRUE, &mi)) return {};
    text.resize(wcslen(text.c_str()));
    return text;
}

std::wstring StripMnemonic(const std::wstring& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'&') { if (i + 1 < s.size() && s[i + 1] == L'&') { out += L'&'; ++i; } continue; }
        out += s[i];
    }
    while (!out.empty() && (out.back() == L'.' || out.back() == L' ' || out.back() == 0x2026)) out.pop_back();   // "Open..."
    return out;
}

void WalkMenu(HMENU menu, const std::wstring& group, int depth, std::vector<MenuShortcut>& out, size_t max) {
    const int count = GetMenuItemCount(menu);
    for (int i = 0; i < count && out.size() < max; ++i) {
        const std::wstring text = MenuText(menu, static_cast<UINT>(i));
        if (text.empty()) continue;
        const size_t tab = text.find(L'\t');
        const std::wstring name = StripMnemonic(tab == std::wstring::npos ? text : text.substr(0, tab));
        if (HMENU sub = GetSubMenu(menu, i)) {
            if (depth < 4) WalkMenu(sub, group.empty() ? name : group, depth + 1, out, max);
            continue;
        }
        if (tab != std::wstring::npos && !name.empty()) out.push_back({ group, name, text.substr(tab + 1) });
    }
}
} // namespace

std::vector<MenuShortcut> MenuShortcuts(HWND hwnd, size_t max) {
    std::vector<MenuShortcut> out;
    if (!hwnd) return out;
    HWND top = GetAncestor(hwnd, GA_ROOT);
    HMENU bar = GetMenu(top ? top : hwnd);
    if (bar && IsMenu(bar)) WalkMenu(bar, L"", 0, out, max);
    return out;
}

std::vector<std::pair<std::wstring, std::wstring>> HarvestShortcuts(HWND hwnd, int maxScan) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    for (const auto& m : MenuShortcuts(hwnd, 200)) out.emplace_back(m.name, m.accel);   // the whole classic menu, closed submenus too
    ComPtr<IUIAutomation> uia;
    if (!hwnd || !CreateUia(uia)) return out;
    ComPtr<IUIAutomation2> uia2;
    if (SUCCEEDED(uia->QueryInterface(IID_PPV_ARGS(&uia2))) && uia2) uia2->put_TransactionTimeout(2000);
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return out;
    ComPtr<IUIAutomationCondition> all;
    if (FAILED(uia->CreateTrueCondition(&all)) || !all) return out;
    ComPtr<IUIAutomationCacheRequest> cache;
    if (FAILED(uia->CreateCacheRequest(&cache)) || !cache) return out;
    cache->AddProperty(UIA_NamePropertyId);
    cache->AddProperty(UIA_AcceleratorKeyPropertyId);
    cache->AddProperty(UIA_HelpTextPropertyId);
    cache->put_TreeScope(TreeScope_Element);
    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, all.p, cache.p, &found)) || !found) return out;
    int count = 0;
    found->get_Length(&count);
    auto read = [](BSTR b) { std::wstring s = b ? std::wstring(b, SysStringLen(b)) : std::wstring(); SysFreeString(b); return s; };
    for (int i = 0; i < count && i < maxScan; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(found->GetElement(i, &el)) || !el) continue;
        BSTR bn = nullptr, ba = nullptr, bh = nullptr;
        el->get_CachedName(&bn);
        el->get_CachedAcceleratorKey(&ba);
        el->get_CachedHelpText(&bh);
        const std::wstring name = read(bn), accel = read(ba), help = read(bh);
        if (!accel.empty()) out.emplace_back(name, accel);
        else if (help.find(L'+') != std::wstring::npos) out.emplace_back(name.empty() ? help : name, help);
        else if (name.find(L'+') != std::wstring::npos) out.emplace_back(name, name);
        if (out.size() >= 400) break;
    }
    return out;
}

std::wstring InspectControls(HWND hwnd, int maxItems, int* countOut) {
    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!CreateUia(uia)) return {};

    std::vector<Control> controls;
    if (!CollectControls(uia.p, hwnd, controls, 1500)) return {};

    std::wstring out;
    const auto labeled = LabelControls(controls, static_cast<size_t>(std::max(1, maxItems)));
    int number = 0;
    for (const auto& l : labeled) out += L"[" + std::to_wstring(++number) + L"] " + l.line + L"\n";
    if (countOut) *countOut = number;
    return out;
}

bool WaitForControl(HWND hwnd, const std::wstring& name, int timeoutMs, std::wstring& message) {
    const std::wstring wanted = Util::ToLowerW(Util::TrimW(name));
    if (wanted.empty()) {
        message = L"No control name given.";
        return false;
    }
    timeoutMs = std::clamp(timeoutMs, 300, 8000);

    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!CreateUia(uia)) {
        message = L"UI Automation isn't available.";
        return false;
    }

    const int number = ParseControlNumber(name);
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        std::vector<Control> controls;
        if (hwnd && IsWindow(hwnd) && CollectControls(uia.p, hwnd, controls, 1500)) {
            if (number > 0) {
                if (static_cast<size_t>(number) <= LabelControls(controls, 200).size()) {
                    message = L"Control " + std::to_wstring(number) + L" is there";
                    return true;
                }
            } else if (BestByName(controls, wanted) >= 0) {
                message = L"“" + Util::TrimW(name) + L"” is there";
                return true;
            }
        }
        if (GetTickCount64() - start >= static_cast<ULONGLONG>(timeoutMs)) break;
        Sleep(250);
    }
    message = L"“" + Util::TrimW(name) + L"” didn't appear";
    return false;
}

std::vector<Mark> CollectMarks(HWND hwnd, int maxItems) {
    std::vector<Mark> out;
    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!hwnd || !CreateUia(uia)) return out;
    std::vector<Control> controls;
    if (!CollectControls(uia.p, hwnd, controls, 1500)) return out;   // the same scan as InspectControls: the same numbers
    int number = 0;
    for (const auto& l : LabelControls(controls, static_cast<size_t>(std::max(1, maxItems)))) {
        Mark m;
        m.number = ++number;
        m.rect = controls[l.index].rect;
        m.line = l.line;
        out.push_back(std::move(m));
    }
    return out;
}

FocusState FocusedControl() {
    FocusState s;
    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!CreateUia(uia)) return s;
    ComPtr<IUIAutomationElement> el;
    if (FAILED(uia->GetFocusedElement(&el)) || !el) return s;
    // Wincast's own window holding the focus tells nothing about the app
    int pid = 0;
    if (SUCCEEDED(el->get_CurrentProcessId(&pid)) && static_cast<DWORD>(pid) == GetCurrentProcessId()) return s;
    CONTROLTYPEID type = 0;
    el->get_CurrentControlType(&type);
    BSTR name = nullptr;
    el->get_CurrentName(&name);
    s.name = name ? Util::TrimW(std::wstring(name, SysStringLen(name))) : std::wstring();
    if (name) SysFreeString(name);
    if (s.name.size() > 80) s.name.resize(80);
    for (auto& c : s.name) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
    switch (type) {   // the kinds the checks tell apart; the rest are named like the inspect list
        case UIA_PaneControlTypeId: s.type = L"Pane"; break;
        case UIA_GroupControlTypeId: s.type = L"Group"; break;
        case UIA_CustomControlTypeId: s.type = L"Custom"; break;
        case UIA_WindowControlTypeId: s.type = L"Window"; break;
        case UIA_ImageControlTypeId: s.type = L"Image"; break;
        case UIA_TextControlTypeId: s.type = L"Text"; break;
        case UIA_HeaderItemControlTypeId: s.type = L"Header"; break;
        case UIA_SliderControlTypeId: s.type = L"Slider"; break;
        case UIA_ListControlTypeId: s.type = L"List"; break;
        default: s.type = TypeLabel(type); break;
    }
    s.known = true;
    BOOL password = FALSE;
    el->get_CurrentIsPassword(&password);
    s.password = password != FALSE;
    bool readOnly = true;
    ComPtr<IUnknown> pattern;
    if (SUCCEEDED(el->GetCurrentPattern(UIA_ValuePatternId, &pattern)) && pattern) {
        ComPtr<IUIAutomationValuePattern> value;
        if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&value))) && value) {
            BOOL ro = TRUE;
            if (SUCCEEDED(value->get_CurrentIsReadOnly(&ro))) readOnly = ro != FALSE;
            BSTR v = nullptr;
            if (!s.password && SUCCEEDED(value->get_CurrentValue(&v))) {
                s.hasValue = true;
                s.value = v ? std::wstring(v, SysStringLen(v)) : std::wstring();
            }
            if (v) SysFreeString(v);
        }
    }
    if (!s.hasValue && !s.password && (type == UIA_DocumentControlTypeId || type == UIA_EditControlTypeId)) {
        pattern.reset();   // a text area without a value: its text through the Text pattern (the first few thousand characters)
        if (SUCCEEDED(el->GetCurrentPattern(UIA_TextPatternId, &pattern)) && pattern) {
            ComPtr<IUIAutomationTextPattern> text;
            ComPtr<IUIAutomationTextRange> range;
            if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&text))) && text && SUCCEEDED(text->get_DocumentRange(&range)) && range) {
                BSTR t = nullptr;
                if (SUCCEEDED(range->GetText(4000, &t))) {
                    s.hasValue = true;
                    s.value = t ? std::wstring(t, SysStringLen(t)) : std::wstring();
                }
                if (t) SysFreeString(t);
            }
        }
    }
    if (s.value.size() > 4000) s.value = s.value.substr(s.value.size() - 4000);
    s.editable = type == UIA_EditControlTypeId || type == UIA_DocumentControlTypeId || (type == UIA_ComboBoxControlTypeId && !readOnly) ||
                 (s.hasValue && !readOnly);
    return s;
}

bool WaitForOpenedWindow(HWND before, const std::wstring& beforeTitle, int timeoutMs, Target& out) {
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        HWND fg = GetForegroundWindow();
        DWORD pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &pid);
        if (fg && pid != GetCurrentProcessId() && !IsShellOverlay(fg)) {
            wchar_t title[256] = {};
            GetWindowTextW(fg, title, ARRAYSIZE(title));
            if (fg != before || beforeTitle != title) {
                Sleep(300);   // let the page or app settle its title and first paint
                HWND now = GetForegroundWindow();
                return TargetFromWindow(now && now != fg && IsWindow(now) ? now : fg, out);
            }
        }
        if (GetTickCount64() - start >= static_cast<ULONGLONG>(std::max(0, timeoutMs))) return false;
        Sleep(150);
    }
}

bool ClickControl(HWND hwnd, const std::wstring& name, std::wstring& message, const std::wstring& expected) {
    const std::wstring wanted = Util::ToLowerW(Util::TrimW(name));
    if (wanted.empty()) {
        message = L"No control name given.";
        return false;
    }

    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!CreateUia(uia)) {
        message = L"UI Automation isn't available.";
        return false;
    }

    std::vector<Control> controls;
    if (!CollectControls(uia.p, hwnd, controls, 2500) || controls.empty()) {
        message = L"Couldn't read the app's controls.";
        return false;
    }

    // A number from the inspect_app list picks that control; anything else is a name: exact > starts-with > contains
    int bestIdx = -1;
    if (const int number = ParseControlNumber(name); number > 0) {
        const auto labeled = LabelControls(controls, 200);
        if (static_cast<size_t>(number) > labeled.size()) {
            message = L"There is no control number " + std::to_wstring(number) + L".";
            return false;
        }
        bestIdx = static_cast<int>(labeled[static_cast<size_t>(number) - 1].index);
        // The app changed since the model looked: the control it saw under that number, wherever it is now
        if (!expected.empty() && labeled[static_cast<size_t>(number) - 1].line != expected) {
            bestIdx = -1;
            for (const auto& l : labeled) if (l.line == expected) { bestIdx = static_cast<int>(l.index); break; }
            if (bestIdx < 0) {
                message = L"The app changed since you looked: “" + expected + L"” isn't there now (number " + std::to_wstring(number) +
                          L" is “" + labeled[static_cast<size_t>(number) - 1].line + L"”). Look again before clicking.";
                return false;
            }
        }
    } else {
        bestIdx = BestByName(controls, wanted);
    }
    if (bestIdx < 0) {
        message = L"No control called “" + name + L"”.";
        return false;
    }

    Control& c = controls[static_cast<size_t>(bestIdx)];
    IUIAutomationElement* el = c.element.p;
    const std::wstring shown = c.name.empty() ? std::wstring(TypeLabel(c.type)) : c.name;

    if (c.type == UIA_EditControlTypeId || c.type == UIA_DocumentControlTypeId || c.type == UIA_ComboBoxControlTypeId) {
        if (SUCCEEDED(el->SetFocus())) {
            message = L"Focused “" + shown + L"”";
            return true;
        }
    }

    ComPtr<IUnknown> pattern;
    if (SUCCEEDED(el->GetCurrentPattern(UIA_InvokePatternId, &pattern)) && pattern) {
        ComPtr<IUIAutomationInvokePattern> invoke;
        if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&invoke))) && invoke && SUCCEEDED(invoke->Invoke())) {
            message = L"Clicked “" + shown + L"”";
            return true;
        }
    }
    pattern.reset();
    if (SUCCEEDED(el->GetCurrentPattern(UIA_SelectionItemPatternId, &pattern)) && pattern) {
        ComPtr<IUIAutomationSelectionItemPattern> sel;
        if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&sel))) && sel && SUCCEEDED(sel->Select())) {
            message = L"Selected “" + shown + L"”";
            return true;
        }
    }
    pattern.reset();
    if (SUCCEEDED(el->GetCurrentPattern(UIA_TogglePatternId, &pattern)) && pattern) {
        ComPtr<IUIAutomationTogglePattern> toggle;
        if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&toggle))) && toggle && SUCCEEDED(toggle->Toggle())) {
            message = L"Toggled “" + shown + L"”";
            return true;
        }
    }
    pattern.reset();
    if (SUCCEEDED(el->GetCurrentPattern(UIA_ExpandCollapsePatternId, &pattern)) && pattern) {
        ComPtr<IUIAutomationExpandCollapsePattern> expand;
        if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&expand))) && expand && SUCCEEDED(expand->Expand())) {
            message = L"Opened “" + shown + L"”";
            return true;
        }
    }

    // Fallback: a real mouse click in the middle of the control
    POINT pt = {};
    BOOL gotPoint = FALSE;
    if (SUCCEEDED(el->GetClickablePoint(&pt, &gotPoint)) && gotPoint) {
        POINT old = {};
        GetCursorPos(&old);
        SetCursorPos(pt.x, pt.y);
        INPUT in[2] = {};
        in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        in[1].type = INPUT_MOUSE; in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(2, in, sizeof(INPUT));
        Sleep(60);
        SetCursorPos(old.x, old.y);
        message = L"Clicked “" + shown + L"”";
        return true;
    }

    message = L"“" + shown + L"” can't be clicked.";
    return false;
}

namespace {

INPUT MouseInput(DWORD flags, LONG dx = 0, LONG dy = 0, DWORD data = 0) {
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.mouseData = data;
    return in;
}

// Absolute move in SendInput's 0-65535 virtual-desktop units (real move events: drag targets need them)
INPUT MoveTo(POINT pt) {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = std::max(2, GetSystemMetrics(SM_CXVIRTUALSCREEN)), vh = std::max(2, GetSystemMetrics(SM_CYVIRTUALSCREEN));
    const LONG dx = static_cast<LONG>((static_cast<double>(pt.x - vx) * 65535.0) / (vw - 1) + 0.5);
    const LONG dy = static_cast<LONG>((static_cast<double>(pt.y - vy) * 65535.0) / (vh - 1) + 0.5);
    return MouseInput(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, dx, dy);
}

bool OnScreen(POINT pt) {
    return MonitorFromPoint(pt, MONITOR_DEFAULTTONULL) != nullptr;
}

} // namespace

bool ClickAt(POINT pt, const std::wstring& buttonIn, bool doubleClick, std::wstring& error) {
    if (!OnScreen(pt)) { error = L"That point is off the screen."; return false; }
    const std::wstring button = Util::ToLowerW(buttonIn);
    DWORD down = MOUSEEVENTF_LEFTDOWN, up = MOUSEEVENTF_LEFTUP;
    if (button == L"right") { down = MOUSEEVENTF_RIGHTDOWN; up = MOUSEEVENTF_RIGHTUP; }
    else if (button == L"middle") { down = MOUSEEVENTF_MIDDLEDOWN; up = MOUSEEVENTF_MIDDLEUP; }
    SetCursorPos(pt.x, pt.y);
    INPUT seq[5] = { MoveTo(pt), MouseInput(down), MouseInput(up), MouseInput(down), MouseInput(up) };
    const UINT count = doubleClick ? 5 : 3;
    if (SendInput(count, seq, sizeof(INPUT)) != count) { error = L"Windows blocked the click (an app running as administrator may be in front)."; return false; }
    Sleep(80);
    return true;
}

bool ScrollAt(POINT pt, int notches, bool horizontal, std::wstring& error) {
    if (!OnScreen(pt)) { error = L"That point is off the screen."; return false; }
    notches = std::clamp(notches, -50, 50);
    if (notches == 0) return true;
    SetCursorPos(pt.x, pt.y);
    INPUT seq[2] = { MoveTo(pt), MouseInput(horizontal ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL, 0, 0,
                                             static_cast<DWORD>((horizontal ? notches : -notches) * WHEEL_DELTA)) };
    if (SendInput(2, seq, sizeof(INPUT)) != 2) { error = L"Windows blocked the scroll."; return false; }
    Sleep(120);
    return true;
}

bool DragBetween(POINT from, POINT to, std::wstring& error) {
    if (!OnScreen(from) || !OnScreen(to)) { error = L"That point is off the screen."; return false; }
    SetCursorPos(from.x, from.y);
    INPUT start[2] = { MoveTo(from), MouseInput(MOUSEEVENTF_LEFTDOWN) };
    if (SendInput(2, start, sizeof(INPUT)) != 2) { error = L"Windows blocked the drag."; return false; }
    Sleep(60);
    constexpr int kSteps = 12;
    for (int i = 1; i <= kSteps; ++i) {
        POINT p = { from.x + (to.x - from.x) * i / kSteps, from.y + (to.y - from.y) * i / kSteps };
        INPUT move = MoveTo(p);
        SendInput(1, &move, sizeof(INPUT));
        Sleep(16);
    }
    INPUT end[2] = { MoveTo(to), MouseInput(MOUSEEVENTF_LEFTUP) };
    SendInput(2, end, sizeof(INPUT));
    Sleep(100);
    return true;
}

std::wstring ElementLabelAt(POINT pt) {
    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!CreateUia(uia)) return {};
    ComPtr<IUIAutomationElement> el;
    if (FAILED(uia->ElementFromPoint(pt, &el)) || !el) return {};
    BSTR name = nullptr;
    CONTROLTYPEID type = 0;
    el->get_CurrentName(&name);
    el->get_CurrentControlType(&type);
    std::wstring label = name ? std::wstring(name, SysStringLen(name)) : std::wstring();
    if (name) SysFreeString(name);
    if (label.size() > 120) label = label.substr(0, 120);
    if (label.empty()) return {};
    return std::wstring(TypeLabel(type)) + L": " + label;
}

HWND RootWindowAt(POINT pt) {
    HWND w = WindowFromPoint(pt);
    if (!w) return nullptr;
    HWND root = GetAncestor(w, GA_ROOT);
    return root ? root : w;
}

bool TypeText(std::wstring_view text, std::wstring& error) {
    if (text.empty()) {
        error = L"Nothing to type.";
        return false;
    }
    if (text.size() > 2000) text = text.substr(0, 2000);

    std::vector<INPUT> batch;
    auto flush = [&]() {
        if (!batch.empty()) {
            SendInput(static_cast<UINT>(batch.size()), batch.data(), sizeof(INPUT));
            batch.clear();
            Sleep(12);
        }
    };

    for (wchar_t ch : text) {
        if (ch == L'\r') continue;
        INPUT down = {}, up = {};
        down.type = up.type = INPUT_KEYBOARD;
        if (ch == L'\n') {
            down.ki.wVk = up.ki.wVk = VK_RETURN;
        } else {
            down.ki.wScan = up.ki.wScan = ch;
            down.ki.dwFlags = KEYEVENTF_UNICODE;
            up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        }
        up.ki.dwFlags |= KEYEVENTF_KEYUP;
        batch.push_back(down);
        batch.push_back(up);
        if (batch.size() >= 40) flush();
    }
    flush();
    return true;
}

bool PressKeys(std::wstring_view keys, std::wstring& error) {
    std::wstring all(keys);
    for (auto& c : all) if (c == L',') c = L' ';

    std::vector<std::pair<UINT, UINT>> chords;
    for (const auto& token : Util::SplitW(all, L' ')) {
        std::wstring t = Util::TrimW(token);
        if (t.empty()) continue;
        UINT mods = 0, vk = 0;
        if (!Hotkey::ParseChord(t, mods, vk)) {
            error = L"Unknown key “" + t + L"”.";
            return false;
        }
        if (mods & Hotkey::kModWin) {
            error = L"Windows-key shortcuts aren't allowed.";
            return false;
        }
        if ((mods & Hotkey::kModAlt) && vk == VK_F4) {
            error = L"Alt+F4 isn't allowed.";
            return false;
        }
        chords.emplace_back(mods, vk);
        if (chords.size() > 12) break;
    }
    if (chords.empty()) {
        error = L"No keys given.";
        return false;
    }

    for (auto [mods, vk] : chords) {
        if (mods & Hotkey::kModCtrl) SendKeyEvent(VK_CONTROL, false);
        if (mods & Hotkey::kModAlt) SendKeyEvent(VK_MENU, false);
        if (mods & Hotkey::kModShift) SendKeyEvent(VK_SHIFT, false);
        SendKeyEvent(static_cast<WORD>(vk), false);
        SendKeyEvent(static_cast<WORD>(vk), true);
        if (mods & Hotkey::kModShift) SendKeyEvent(VK_SHIFT, true);
        if (mods & Hotkey::kModAlt) SendKeyEvent(VK_MENU, true);
        if (mods & Hotkey::kModCtrl) SendKeyEvent(VK_CONTROL, true);
        Sleep(120);
    }
    return true;
}

bool IsAllowedUriScheme(std::wstring_view uri) {
    size_t colon = uri.find(L':');
    if (colon == std::wstring_view::npos || colon == 0 || uri.size() > 2000) return false;
    for (wchar_t c : uri) {
        if (c < 32) return false;
    }
    std::wstring scheme = Util::ToLowerW(uri.substr(0, colon));
    static const std::set<std::wstring> allowed = {
        L"whatsapp", L"spotify", L"mailto", L"tel", L"sms", L"tg", L"telegram", L"slack", L"discord", L"zoommtg", L"zoomus",
        L"msteams", L"ms-settings", L"ms-clock", L"ms-photos", L"ms-screenclip", L"ms-windows-store", L"outlookmail",
        L"outlookcal", L"microsoft-edge", L"steam", L"vscode", L"notion", L"obsidian", L"onenote", L"bingmaps",
        L"ms-people", L"mswindowsmusic", L"ms-actioncenter", L"calculator", L"ms-calculator", L"xbox", L"ms-whiteboard",
        L"https", L"http"
    };
    return allowed.count(scheme) > 0;
}

bool OpenUri(std::wstring_view uri, std::wstring& error) {
    if (!IsAllowedUriScheme(uri)) {
        error = L"That kind of link isn't allowed.";
        return false;
    }
    std::wstring u(uri);
    HINSTANCE r = ShellExecuteW(nullptr, L"open", u.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) {
        error = L"Windows couldn't open that link (is the app installed?).";
        return false;
    }
    return true;
}

// ---- For the AI's tools ----------------------------------------------------------------------------------

std::vector<WindowEntry> ListWindows() {
    std::vector<WindowEntry> out;
    for (const auto& w : EnumAppWindows()) {
        WindowEntry e;
        e.hwnd = w.hwnd;
        e.pid = w.pid;
        e.title = w.titleRaw;
        e.app = w.exeStem == L"applicationframehost" ? Util::ToLowerW(w.titleRaw) : w.exeStem; // Store apps live in a host process
        out.push_back(std::move(e));
    }
    return out;
}

bool WindowForApp(const std::wstring& name, Target& out) {
    const std::wstring wanted = Util::ToLowerW(Util::TrimW(name));
    if (wanted.empty()) return false;
    auto windows = EnumAppWindows();
    const WindowInfo* w = BestWindowFor(windows, wanted);
    if (!w) return false;
    out.hwnd = w->hwnd;
    out.pid = w->pid;
    out.title = w->titleRaw;
    return true;
}

bool TargetFromWindow(HWND hwnd, Target& out) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    out.hwnd = hwnd;
    GetWindowThreadProcessId(hwnd, &out.pid);
    int len = GetWindowTextLengthW(hwnd);
    out.title.assign(static_cast<size_t>(std::max(len, 0)) + 1, L'\0');
    GetWindowTextW(hwnd, out.title.data(), len + 1);
    out.title.resize(static_cast<size_t>(std::max(len, 0)));
    return true;
}

std::wstring AppOfWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid ? ExeStemOf(pid) : std::wstring();
}

std::wstring BrowserAddress(HWND hwnd) {
    static const std::set<std::wstring> browsers = { L"chrome", L"msedge", L"firefox", L"brave", L"opera", L"vivaldi", L"arc", L"zen" };
    if (!browsers.count(AppOfWindow(hwnd))) return {};

    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!CreateUia(uia)) return {};
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return {};

    VARIANT vEdit; vEdit.vt = VT_I4; vEdit.lVal = UIA_EditControlTypeId;
    ComPtr<IUIAutomationCondition> isEdit;
    if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vEdit, &isEdit)) || !isEdit) return {};
    ComPtr<IUIAutomationElementArray> edits;
    if (FAILED(root->FindAll(TreeScope_Descendants, isEdit.p, &edits)) || !edits) return {};

    int count = 0;
    edits->get_Length(&count);
    for (int i = 0; i < count && i < 40; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(edits->GetElement(i, &el)) || !el) continue;
        BSTR bname = nullptr;
        el->get_CurrentName(&bname);
        std::wstring name = bname ? Util::ToLowerW(std::wstring(bname, SysStringLen(bname))) : std::wstring();
        SysFreeString(bname);
        // Chrome / Edge: "Address and search bar"; Firefox: "Search with Google or enter address"
        if (name.find(L"address") == std::wstring::npos && name.find(L"url") == std::wstring::npos) continue;
        VARIANT v; VariantInit(&v);
        if (SUCCEEDED(el->GetCurrentPropertyValue(UIA_ValueValuePropertyId, &v)) && v.vt == VT_BSTR && v.bstrVal) {
            std::wstring value(v.bstrVal, SysStringLen(v.bstrVal));
            VariantClear(&v);
            return Util::TrimW(value);
        }
        VariantClear(&v);
    }
    return {};
}

bool IsSessionLocked() {
    // The lock screen app (or the sign-in screen) in front, or input going to another desktop (Winlogon, a UAC prompt)
    if (HWND fg = GetForegroundWindow()) {
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        const std::wstring app = ExeStemOf(pid);
        if (app == L"lockapp" || app == L"logonui") return true;
    }
    HDESK input = OpenInputDesktop(0, FALSE, GENERIC_READ);
    if (!input) return true;
    wchar_t name[64] = {};
    DWORD needed = 0;
    const bool ok = GetUserObjectInformationW(input, UOI_NAME, name, sizeof(name), &needed) != FALSE;
    CloseDesktop(input);
    return ok && _wcsicmp(name, L"Default") != 0;
}

bool IsProtectedWindow(HWND hwnd, std::wstring* why) {
    auto say = [&](const wchar_t* reason) { if (why) *why = reason; return true; };
    if (!hwnd || !IsWindow(hwnd)) return false;
    HWND top = GetAncestor(hwnd, GA_ROOT);
    if (!top) top = hwnd;

    DWORD pid = 0;
    GetWindowThreadProcessId(top, &pid);
    if (pid == GetCurrentProcessId()) return say(L"Wincast itself");
    if (TextAccess::IsTerminalWindow(top)) return say(L"a terminal, where typed text can run commands");

    static const std::set<std::wstring> terminals = {
        L"cmd", L"powershell", L"pwsh", L"windowsterminal", L"wt", L"conhost", L"openconsole", L"wsl", L"wslhost", L"bash", L"mintty",
    };
    static const std::set<std::wstring> adminTools = {
        L"regedit", L"taskmgr", L"mmc", L"diskpart", L"msconfig", L"consent", L"systemreset", L"rstrui", L"gpedit", L"secpol",
        L"compmgmt", L"diskmgmt",
    };
    // The lock and sign-in screens and Windows' password prompts: typing there is a sign-in attempt with the user's account
    static const std::set<std::wstring> signIn = { L"lockapp", L"logonui", L"credentialuibroker", L"winlogon" };
    const std::wstring app = ExeStemOf(pid);
    if (signIn.count(app)) return say(L"the lock screen or a Windows sign-in prompt");
    if (terminals.count(app)) return say(L"a terminal, where typed text can run commands");
    if (adminTools.count(app)) return say(L"a system tool that can change or erase important settings and disks");

    wchar_t cls[64] = {};
    GetClassNameW(top, cls, 63);
    if (wcscmp(cls, L"#32770") == 0) {            // standard dialog: the Run box can start any command
        wchar_t title[64] = {};
        GetWindowTextW(top, title, 63);
        if (_wcsicmp(title, L"Run") == 0) return say(L"the Run box, which starts commands");
    }
    return false;
}

bool IsFileManagerWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    HWND top = GetAncestor(hwnd, GA_ROOT);
    if (!top) top = hwnd;
    wchar_t cls[64] = {};
    GetClassNameW(top, cls, 63);
    if (wcscmp(cls, L"CabinetWClass") == 0 || wcscmp(cls, L"ExploreWClass") == 0 || wcscmp(cls, L"Progman") == 0 ||
        wcscmp(cls, L"WorkerW") == 0) {
        return true;
    }
    if (IsShellOverlay(top)) return false;   // Alt+Tab, Start, the taskbar: explorer.exe, but not a folder
    return AppOfWindow(top) == L"explorer";
}

bool IsShellOverlay(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    HWND top = GetAncestor(hwnd, GA_ROOT);
    if (!top) top = hwnd;
    wchar_t cls[96] = {};
    GetClassNameW(top, cls, 95);
    static const wchar_t* overlays[] = { L"XamlExplorerHostIslandWindow",   // Windows 11 Alt+Tab ("Task Switching"), Task View
                                         L"MultitaskingViewFrame", L"TaskSwitcherWnd", L"ForegroundStaging",
                                         L"Windows.UI.Core.CoreWindow",     // Start, Search, Action center, notifications
                                         L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"NotifyIconOverflowWindow",
                                         L"TopLevelWindowForOverflowXamlIsland", L"#32768" /* a context menu */ };
    for (const wchar_t* o : overlays) if (wcscmp(cls, o) == 0) return true;
    wchar_t title[64] = {};
    GetWindowTextW(top, title, 63);
    return wcscmp(title, L"Task Switching") == 0 || wcscmp(title, L"Task View") == 0;
}

HWND SkipShellOverlay(HWND hwnd, HWND self) {
    if (!hwnd || !IsShellOverlay(hwnd)) return hwnd;
    // The window the user was actually in: the first ordinary window below the overlay (top-level z-order)
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == self || !IsWindowVisible(w) || IsIconic(w) || IsShellOverlay(w) || GetWindow(w, GW_OWNER)) continue;
        if (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) continue;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) continue;
        wchar_t cls[32] = {};
        GetClassNameW(w, cls, 31);
        if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) continue;
        if (GetWindowTextLengthW(w) == 0) continue;
        return w;
    }
    return nullptr;
}

} // namespace Wincast::Engine::Automation
