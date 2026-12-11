#include "engine/Automation.h"
#include "engine/AppScanner.h"
#include "engine/ScreenCapture.h"
#include "engine/StepCheck.h"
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
#include <mutex>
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

// Background steps: while a UI Automation action runs, no window may come to the front through SetForegroundWindow.
// Classic Win32 controls are driven by providers that run inside Wincast, and their click brings the control's window
// forward first (with Wincast's right to the foreground, when Wincast is in front). The user's own clicks and Alt still
// switch windows meanwhile; when Wincast has no right to the foreground, nothing could take it anyway and this does nothing.
struct ForegroundLock {
    bool locked = false;
    explicit ForegroundLock(bool on) { locked = on && LockSetForegroundWindow(LSFW_LOCK) != FALSE; }
    ~ForegroundLock() { if (locked) LockSetForegroundWindow(LSFW_UNLOCK); }
    ForegroundLock(const ForegroundLock&) = delete;
    ForegroundLock& operator=(const ForegroundLock&) = delete;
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

bool IsRowType(CONTROLTYPEID type) {
    return type == UIA_ListItemControlTypeId || type == UIA_TreeItemControlTypeId || type == UIA_DataItemControlTypeId;
}

struct Control {
    std::wstring name;       // as listed: its own name and, for a row, the texts inside it its name doesn't say ("Mom · See you at 6")
    std::wstring rawName;    // the name as the app gives it (for finding the control again by an exact query)
    CONTROLTYPEID type = 0;
    ComPtr<IUIAutomationElement> element;
    RECT rect{};             // on screen (physical pixels); empty when it has no box
    std::wstring automationId;
    std::vector<std::wstring> inner;   // a row's own texts (its nearest Text elements)
};

constexpr CONTROLTYPEID kInterestingTypes[] = {
    UIA_ButtonControlTypeId, UIA_CheckBoxControlTypeId, UIA_ComboBoxControlTypeId, UIA_EditControlTypeId, UIA_HyperlinkControlTypeId,
    UIA_ListItemControlTypeId, UIA_MenuItemControlTypeId, UIA_RadioButtonControlTypeId, UIA_TabItemControlTypeId, UIA_SplitButtonControlTypeId,
    UIA_TreeItemControlTypeId, UIA_DocumentControlTypeId, UIA_DataItemControlTypeId,
};

ComPtr<IUIAutomationCondition> AnyType(IUIAutomation* uia, const CONTROLTYPEID* types, size_t count) {
    std::vector<IUIAutomationCondition*> parts;
    std::vector<ComPtr<IUIAutomationCondition>> keep;
    for (size_t i = 0; i < count; ++i) {
        VARIANT v;
        v.vt = VT_I4;
        v.lVal = types[i];
        ComPtr<IUIAutomationCondition> c;
        if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, v, &c)) || !c) return {};
        parts.push_back(c.p);
        keep.push_back(std::move(c));
    }
    ComPtr<IUIAutomationCondition> any;
    if (FAILED(uia->CreateOrConditionFromNativeArray(parts.data(), static_cast<int>(parts.size()), &any)) || !any) return {};
    return any;
}

// "Any of the kinds the list shows", as one condition: UI Automation checks it inside the app, so only those elements are
// sent back instead of every pane, text and image of a web page (WhatsApp hit the 4 s limit reading all of them)
ComPtr<IUIAutomationCondition> InterestingTypes(IUIAutomation* uia) { return AnyType(uia, kInterestingTypes, std::size(kInterestingTypes)); }

ComPtr<IUIAutomationCondition> BoolCondition(IUIAutomation* uia, PROPERTYID id, bool value) {
    VARIANT v;
    v.vt = VT_BOOL;
    v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    ComPtr<IUIAutomationCondition> c;
    uia->CreatePropertyCondition(id, v, &c);
    return c;
}

ComPtr<IUIAutomationCondition> AllOf(IUIAutomation* uia, std::initializer_list<IUIAutomationCondition*> parts) {
    std::vector<IUIAutomationCondition*> v;
    for (auto* p : parts) {
        if (!p) return {};
        v.push_back(p);
    }
    ComPtr<IUIAutomationCondition> all;
    if (FAILED(uia->CreateAndConditionFromNativeArray(v.data(), static_cast<int>(v.size()), &all)) || !all) return {};
    return all;
}

std::wstring CachedString(IUIAutomationElement* el, PROPERTYID id) {
    std::wstring out;
    if (id == UIA_NamePropertyId) {
        BSTR b = nullptr;
        if (SUCCEEDED(el->get_CachedName(&b)) && b) out.assign(b, SysStringLen(b));
        SysFreeString(b);
    } else if (id == UIA_AutomationIdPropertyId) {
        BSTR b = nullptr;
        if (SUCCEEDED(el->get_CachedAutomationId(&b)) && b) out.assign(b, SysStringLen(b));
        SysFreeString(b);
    }
    return out;
}

// A name on one line, cut to `max` characters
std::wstring OneLine(const std::wstring& raw, size_t max) {
    std::wstring s = Util::TrimW(raw);
    for (auto& c : s) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
    if (s.size() > max) s.resize(max);
    return Util::TrimW(s);
}

// A control's name as the list shows it: its own (70 characters, as always) and, for a row, the texts inside it that its
// own name doesn't already say, joined by " · " ("Mom · See you at 6 · 10:42"; at most three, 110 characters in all)
std::wstring ListedName(const std::wstring& own, const std::vector<std::wstring>& inner) {
    std::wstring out = OneLine(own, 70);
    const std::wstring ownSays = NormalName(own);
    int added = 0;
    for (const auto& t : inner) {
        const std::wstring text = OneLine(t, 60);
        const std::wstring n = NormalName(text);
        if (n.empty() || ownSays.find(n) != std::wstring::npos || NormalName(out).find(n) != std::wstring::npos) continue;
        out += (out.empty() ? L"" : L" · ") + text;
        if (++added >= 3) break;
    }
    if (out.size() > 110) out = Util::TrimW(out.substr(0, 110));
    return out;
}

// Rows (list, tree and grid items) with the texts inside them: chat apps, file lists and settings pages often name a row
// only by the texts it holds. One query for every row; each comes with its nearest Text elements (the cache's tree
// filter passes over the panes and groups between, and stops at the controls the list shows, so a button or link inside
// a row keeps its text to itself). `scrolledAway`: the rows out of view instead of those on screen.
std::vector<Control> ReadRows(IUIAutomation* uia, IUIAutomationElement* root, bool scrolledAway, int maxRows) {
    std::vector<Control> rows;
    constexpr CONTROLTYPEID kRows[] = { UIA_ListItemControlTypeId, UIA_TreeItemControlTypeId, UIA_DataItemControlTypeId };
    ComPtr<IUIAutomationCondition> rowKinds = AnyType(uia, kRows, std::size(kRows));
    ComPtr<IUIAutomationCondition> offscreen = BoolCondition(uia, UIA_IsOffscreenPropertyId, scrolledAway);
    ComPtr<IUIAutomationCondition> enabled = BoolCondition(uia, UIA_IsEnabledPropertyId, true);
    ComPtr<IUIAutomationCondition> which = AllOf(uia, { rowKinds.p, offscreen.p, enabled.p });
    constexpr CONTROLTYPEID kText[] = { UIA_TextControlTypeId };
    ComPtr<IUIAutomationCondition> texts = AnyType(uia, kText, 1);
    ComPtr<IUIAutomationCondition> kinds = InterestingTypes(uia);
    ComPtr<IUIAutomationCondition> filter;
    if (!which || !texts || !kinds || FAILED(uia->CreateOrCondition(texts.p, kinds.p, &filter)) || !filter) return rows;
    ComPtr<IUIAutomationCacheRequest> cache;
    if (FAILED(uia->CreateCacheRequest(&cache)) || !cache) return rows;
    cache->AddProperty(UIA_NamePropertyId);
    cache->AddProperty(UIA_ControlTypePropertyId);
    cache->AddProperty(UIA_BoundingRectanglePropertyId);
    cache->AddProperty(UIA_AutomationIdPropertyId);
    cache->put_TreeScope(static_cast<TreeScope>(TreeScope_Element | TreeScope_Children));
    cache->put_TreeFilter(filter.p);
    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, which.p, cache.p, &found)) || !found) return rows;
    int count = 0;
    found->get_Length(&count);
    for (int i = 0; i < count && i < maxRows; ++i) {
        Control c;
        if (FAILED(found->GetElement(i, &c.element)) || !c.element) continue;
        c.element->get_CachedControlType(&c.type);
        c.rawName = CachedString(c.element.p, UIA_NamePropertyId);
        c.automationId = CachedString(c.element.p, UIA_AutomationIdPropertyId);
        c.element->get_CachedBoundingRectangle(&c.rect);
        ComPtr<IUIAutomationElementArray> kids;
        if (SUCCEEDED(c.element->GetCachedChildren(&kids)) && kids) {
            int n = 0;
            kids->get_Length(&n);
            for (int k = 0; k < n && c.inner.size() < 8; ++k) {
                ComPtr<IUIAutomationElement> kid;
                CONTROLTYPEID kt = 0;
                if (FAILED(kids->GetElement(k, &kid)) || !kid || FAILED(kid->get_CachedControlType(&kt)) || kt != UIA_TextControlTypeId) continue;
                std::wstring t = OneLine(CachedString(kid.p, UIA_NamePropertyId), 200);
                if (!t.empty()) c.inner.push_back(std::move(t));
            }
        }
        c.name = ListedName(c.rawName, c.inner);
        if (c.name.empty()) continue;   // nothing to call it by
        rows.push_back(std::move(c));
    }
    return rows;
}

bool CollectControls(IUIAutomation* uia, HWND hwnd, std::vector<Control>& out, int maxScan) {
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return false;

    ComPtr<IUIAutomationCondition> notOffscreen = BoolCondition(uia, UIA_IsOffscreenPropertyId, false);
    ComPtr<IUIAutomationCondition> enabled = BoolCondition(uia, UIA_IsEnabledPropertyId, true);
    ComPtr<IUIAutomationCondition> both;
    if (!notOffscreen || !enabled || FAILED(uia->CreateAndCondition(notOffscreen.p, enabled.p, &both))) return false;
    if (ComPtr<IUIAutomationCondition> kinds = InterestingTypes(uia)) {   // without it (it can't fail in practice) every element comes back
        ComPtr<IUIAutomationCondition> narrowed;
        if (SUCCEEDED(uia->CreateAndCondition(both.p, kinds.p, &narrowed)) && narrowed) both = std::move(narrowed);
    }

    ComPtr<IUIAutomationCacheRequest> cache;
    if (FAILED(uia->CreateCacheRequest(&cache)) || !cache) return false;
    cache->AddProperty(UIA_NamePropertyId);
    cache->AddProperty(UIA_ControlTypePropertyId);
    cache->AddProperty(UIA_BoundingRectanglePropertyId);
    cache->AddProperty(UIA_AutomationIdPropertyId);
    cache->put_TreeScope(TreeScope_Element);

    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, both.p, cache.p, &found)) || !found) return false;

    int count = 0;
    found->get_Length(&count);
    int unnamedKept = 0;
    bool rows = false;
    for (int i = 0; i < count && i < maxScan; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(found->GetElement(i, &el)) || !el) continue;

        CONTROLTYPEID type = 0;
        el->get_CachedControlType(&type);
        if (!IsInteresting(type)) continue;

        const std::wstring raw = CachedString(el.p, UIA_NamePropertyId);
        std::wstring name = OneLine(raw, 70);
        if (name.empty()) {
            // Unnamed text boxes / text areas are still useful targets to focus and type into; an unnamed row may be
            // named by the texts inside it (below)
            if ((type == UIA_EditControlTypeId || type == UIA_DocumentControlTypeId) && unnamedKept < 3) ++unnamedKept;
            else if (!IsRowType(type)) continue;
        }
        rows = rows || IsRowType(type);

        Control c;
        c.name = std::move(name);
        c.rawName = raw;
        c.type = type;
        c.automationId = CachedString(el.p, UIA_AutomationIdPropertyId);
        el->get_CachedBoundingRectangle(&c.rect);
        c.element = std::move(el);
        out.push_back(std::move(c));
    }
    if (rows) {
        // The texts inside the rows, matched to them by kind, name and place (both reads list them in the same order)
        std::vector<Control> withTexts = ReadRows(uia, root.p, false, 400);
        size_t from = 0;
        for (auto& c : out) {
            if (!IsRowType(c.type)) continue;
            for (size_t k = from; k < withTexts.size(); ++k) {
                const Control& r = withTexts[k];
                if (r.type == c.type && r.rawName == c.rawName && EqualRect(&r.rect, &c.rect)) {
                    c.inner = r.inner;
                    c.name = ListedName(c.rawName, c.inner);
                    from = k + 1;
                    break;
                }
            }
        }
        // A row with neither a name nor a text inside it can't be named: left out, as before
        out.erase(std::remove_if(out.begin(), out.end(), [](const Control& c) { return IsRowType(c.type) && c.name.empty(); }), out.end());
    }
    return true;
}

bool CreateUia(ComPtr<IUIAutomation>& uia) {
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) return false;
    // A hung app answers no query: give up after a few seconds instead of UI Automation's 20 (callers may lower it)
    ComPtr<IUIAutomation2> uia2;
    if (SUCCEEDED(uia->QueryInterface(IID_PPV_ARGS(&uia2))) && uia2) {
        uia2->put_TransactionTimeout(4000);
        uia2->put_ConnectionTimeout(2000);
    }
    return true;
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

bool IsBoxType(CONTROLTYPEID type) {
    return type == UIA_EditControlTypeId || type == UIA_DocumentControlTypeId || type == UIA_ComboBoxControlTypeId;
}

// The last numbered list read from a window, kept as plain data (no COM objects: the next step runs on another thread).
// A click whose app still looks the same takes its control from here and finds it again with one exact query.
struct ListedControl {
    std::wstring line;       // "Button: Send"
    std::wstring rawName;
    CONTROLTYPEID type = 0;
    RECT rect{};
    std::wstring automationId;
    std::vector<std::wstring> inner;   // a row's texts
};
std::mutex g_listMutex;
HWND g_listWindow = nullptr;
std::vector<ListedControl> g_list;
// The last list the model was shown for a window (inspect_app, the marks on a screenshot). g_list is also refreshed by
// the clicks' own reads; this one stays what the model saw, to find a control it named by number again after the app
// changed (a new message moved the chat it meant).
HWND g_shownWindow = nullptr;
std::vector<ListedControl> g_shown;

void RememberList(HWND hwnd, const std::vector<Control>& controls, const std::vector<Labeled>& labeled, bool shownToModel = false) {
    std::vector<ListedControl> list;
    list.reserve(labeled.size());
    for (const auto& l : labeled) {
        const Control& c = controls[l.index];
        list.push_back({ l.line, c.rawName, c.type, c.rect, c.automationId, c.inner });
    }
    std::lock_guard lock(g_listMutex);
    if (shownToModel) {
        g_shownWindow = hwnd;
        g_shown = list;
    }
    g_listWindow = hwnd;
    g_list = std::move(list);
}

// The listed control, found again: same name and kind, on screen, enabled, in the same place. Null when it can't be
// told apart that way (no name, moved, gone): the caller reads the app again.
ComPtr<IUIAutomationElement> FindListed(IUIAutomation* uia, HWND hwnd, const ListedControl& c) {
    if (Util::TrimW(c.rawName).empty()) return {};
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return {};
    VARIANT vName;
    vName.vt = VT_BSTR;
    vName.bstrVal = SysAllocString(c.rawName.c_str());
    VARIANT vType;
    vType.vt = VT_I4;
    vType.lVal = c.type;
    VARIANT vFalse; vFalse.vt = VT_BOOL; vFalse.boolVal = VARIANT_FALSE;
    VARIANT vTrue;  vTrue.vt = VT_BOOL;  vTrue.boolVal = VARIANT_TRUE;
    ComPtr<IUIAutomationCondition> byName, byType, onScreen, enabled;
    uia->CreatePropertyCondition(UIA_NamePropertyId, vName, &byName);
    VariantClear(&vName);
    uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vType, &byType);
    uia->CreatePropertyCondition(UIA_IsOffscreenPropertyId, vFalse, &onScreen);
    uia->CreatePropertyCondition(UIA_IsEnabledPropertyId, vTrue, &enabled);
    if (!byName || !byType || !onScreen || !enabled) return {};
    IUIAutomationCondition* parts[] = { byName.p, byType.p, onScreen.p, enabled.p };
    ComPtr<IUIAutomationCondition> all;
    if (FAILED(uia->CreateAndConditionFromNativeArray(parts, 4, &all)) || !all) return {};
    ComPtr<IUIAutomationCacheRequest> cache;
    if (FAILED(uia->CreateCacheRequest(&cache)) || !cache) return {};
    cache->AddProperty(UIA_BoundingRectanglePropertyId);
    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, all.p, cache.p, &found)) || !found) return {};
    int count = 0;
    found->get_Length(&count);
    for (int i = 0; i < count && i < 50; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(found->GetElement(i, &el)) || !el) continue;
        RECT r{};
        el->get_CachedBoundingRectangle(&r);
        if (std::abs(r.left - c.rect.left) <= 2 && std::abs(r.top - c.rect.top) <= 2 && std::abs(r.right - c.rect.right) <= 2 &&
            std::abs(r.bottom - c.rect.bottom) <= 2)
            return el;
    }
    return {};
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

namespace {
// The app StartAppEarly started (its title, lower case) and when: FocusApp waits for its window instead of starting it again
std::mutex g_earlyMutex;
std::wstring g_earlyTitle;
ULONGLONG g_earlyAt = 0;

// Whether `titleLower` was started early in the last 15 s; the record is used up either way
bool TakeEarlyStart(const std::wstring& titleLower) {
    std::lock_guard lock(g_earlyMutex);
    const bool hit = !g_earlyTitle.empty() && g_earlyTitle == titleLower && GetTickCount64() - g_earlyAt < 15000;
    g_earlyTitle.clear();
    return hit;
}
} // namespace

std::wstring InstalledAppNamed(const std::wstring& nameIn) {
    const std::wstring name = Util::ToLowerW(Util::TrimW(nameIn));
    if (name.size() < 3 || !AppScanner::Instance().HasScanned()) return {};
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (const auto& a : AppScanner::Instance().SearchApps(name, 5)) {
        const std::wstring t = a.titleLower.empty() ? Util::ToLowerW(a.title) : a.titleLower;
        bool same = t == name;
        for (const wchar_t* maker : { L"google ", L"microsoft ", L"mozilla " }) same = same || t == maker + name;
        if (!same) continue;
        if (_wcsicmp(a.targetPath.c_str(), self) == 0) return {};   // Wincast itself is already running
        return a.title;
    }
    return {};
}

void StartAppEarly(const std::wstring& appTitle) {
    const std::wstring wanted = Util::ToLowerW(Util::TrimW(appTitle));
    if (wanted.empty()) return;
    {
        const auto windows = EnumAppWindows();
        if (const WindowInfo* w = BestWindowFor(windows, wanted)) {
            // Running: one read of its controls, kept nowhere (the step reads them itself once the app is in front), so
            // that read finds the app's accessibility tree already built
            ComScope com;
            ClickableRects(w->hwnd, 400, 2000);
            return;
        }
    }
    const auto apps = AppScanner::Instance().SearchApps(appTitle, 1);
    if (apps.empty() || (apps[0].titleLower.empty() ? Util::ToLowerW(apps[0].title) : apps[0].titleLower) != wanted) return;
    {
        std::lock_guard lock(g_earlyMutex);   // before starting it: an open_app step that comes first waits for this start
        g_earlyTitle = wanted;
        g_earlyAt = GetTickCount64();
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);   // what ShellExecute wants
    const bool started = AppScanner::Instance().ExecuteItem(apps[0], ActionType::Open);
    if (SUCCEEDED(com)) CoUninitialize();
    if (!started) {
        std::lock_guard lock(g_earlyMutex);
        if (g_earlyTitle == wanted) g_earlyTitle.clear();
    }
}

bool FocusApp(const std::wstring& name, Target& out, std::wstring& error, bool background) {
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
        const std::wstring titleLower = apps[0].titleLower.empty() ? Util::ToLowerW(apps[0].title) : apps[0].titleLower;
        // Started while the model was thinking (StartAppEarly): wait for that start, don't start a second copy
        if (!TakeEarlyStart(titleLower) && !AppScanner::Instance().ExecuteItem(apps[0], ActionType::Open)) {
            error = L"Couldn't start " + apps[0].title + L".";
            return false;
        }
        launched = true;

        // Wait for its window; match by the app's real title too (it may differ from what was asked for)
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
    if (background) {
        // Left where it is (behind the user's own windows), only shown again when minimised: steps act on it from there
        ShowBehind(hit);
        if (launched) ScreenCapture::WaitUntilSettled(hit, 300, 1200, false);
        return true;
    }
    if (!BringToForeground(hit)) {
        error = L"Couldn't bring “" + name + L"” to the front.";
        return false;
    }
    // Ready for the next step once it is in front and its picture has settled, not after a fixed pause: at most the 1.2 s
    // (just started) or 0.3 s (already open) that used to be waited every time (speed plan, item 12)
    ScreenCapture::WaitUntilSettled(hit, launched ? 300 : 100, launched ? 1200 : 300);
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
    if (ComPtr<IUIAutomationCondition> kinds = InterestingTypes(uia.p)) {   // checked inside the app: far fewer elements come back
        ComPtr<IUIAutomationCondition> narrowed;
        if (SUCCEEDED(uia->CreateAndCondition(both.p, kinds.p, &narrowed)) && narrowed) both = std::move(narrowed);
    }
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

std::wstring ExePathOfWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE process = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    if (!process) return {};
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD len = ARRAYSIZE(buf);
    std::wstring path;
    if (QueryFullProcessImageNameW(process, 0, buf, &len)) path.assign(buf, len);
    CloseHandle(process);
    return path;
}

std::vector<HarvestedKey> HarvestShortcuts(HWND hwnd, int maxScan) {
    std::vector<HarvestedKey> out;
    ComPtr<IUIAutomation> uia;
    if (!hwnd || !CreateUia(uia)) return out;
    ComPtr<IUIAutomation2> uia2;
    if (SUCCEEDED(uia->QueryInterface(IID_PPV_ARGS(&uia2))) && uia2) uia2->put_TransactionTimeout(2000);
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return out;
    // only controls that run a command: text, lists and panes are skipped (their names are content, not commands)
    static const CONTROLTYPEID kTypes[] = { UIA_MenuItemControlTypeId, UIA_ButtonControlTypeId, UIA_SplitButtonControlTypeId,
                                            UIA_CheckBoxControlTypeId, UIA_RadioButtonControlTypeId, UIA_TabItemControlTypeId,
                                            UIA_HyperlinkControlTypeId };
    ComPtr<IUIAutomationCondition> conds[ARRAYSIZE(kTypes)];
    IUIAutomationCondition* raw[ARRAYSIZE(kTypes)] = {};
    for (size_t i = 0; i < ARRAYSIZE(kTypes); ++i) {
        VARIANT v; v.vt = VT_I4; v.lVal = kTypes[i];
        if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, v, &conds[i])) || !conds[i]) return out;
        raw[i] = conds[i].p;
    }
    ComPtr<IUIAutomationCondition> any;
    if (FAILED(uia->CreateOrConditionFromNativeArray(raw, static_cast<int>(ARRAYSIZE(kTypes)), &any)) || !any) return out;
    ComPtr<IUIAutomationCacheRequest> cache;
    if (FAILED(uia->CreateCacheRequest(&cache)) || !cache) return out;
    cache->AddProperty(UIA_NamePropertyId);
    cache->AddProperty(UIA_AcceleratorKeyPropertyId);
    cache->AddProperty(UIA_HelpTextPropertyId);
    cache->put_TreeScope(TreeScope_Element);
    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, any.p, cache.p, &found)) || !found) return out;
    int count = 0;
    found->get_Length(&count);
    auto read = [](BSTR b) { std::wstring s = b ? std::wstring(b, SysStringLen(b)) : std::wstring(); SysFreeString(b); return s; };
    // "Bold (Ctrl+B)", "Refresh (F5)": text that may carry a key (AppKnowledge decides)
    auto mentionsKey = [](const std::wstring& s) {
        if (s.find(L'+') != std::wstring::npos) return true;
        for (size_t i = 0; i + 1 < s.size(); ++i) if ((s[i] == L'F' || s[i] == L'f') && iswdigit(s[i + 1]) && (i == 0 || !iswalnum(s[i - 1]))) return true;
        return false;
    };
    for (int i = 0; i < count && i < maxScan; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(found->GetElement(i, &el)) || !el) continue;
        BSTR bn = nullptr, ba = nullptr, bh = nullptr;
        el->get_CachedName(&bn);
        el->get_CachedAcceleratorKey(&ba);
        el->get_CachedHelpText(&bh);
        const std::wstring name = read(bn), accel = read(ba), help = read(bh);
        if (!accel.empty()) out.push_back({ name, accel, true });
        else if (mentionsKey(help)) out.push_back({ name.empty() ? help : name, help, false });
        else if (mentionsKey(name)) out.push_back({ name, name, false });
        if (out.size() >= 600) break;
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
    RememberList(hwnd, controls, LabelControls(controls, 200), true);   // what the model is shown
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
    RememberList(hwnd, controls, LabelControls(controls, 200), true);   // what the model is shown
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

namespace {
// A control's kind, name and text, as the step checks compare them (the focused one, or a box a background step fills)
FocusState StateOf(IUIAutomationElement* el) {
    FocusState s;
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
    el->get_CurrentBoundingRectangle(&s.rect);
    return s;
}
} // namespace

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
    return StateOf(el.p);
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
                ScreenCapture::WaitUntilSettled(fg, 100, 300);   // its first paint (at most the 0.3 s once waited every time)
                HWND now = GetForegroundWindow();
                return TargetFromWindow(now && now != fg && IsWindow(now) ? now : fg, out);
            }
        }
        if (GetTickCount64() - start >= static_cast<ULONGLONG>(std::max(0, timeoutMs))) return false;
        Sleep(150);
    }
}

std::wstring NormalName(const std::wstring& s) {
    std::wstring t;
    bool space = false;
    for (wchar_t c : Util::ToLowerW(s)) {
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0xA0) {
            space = !t.empty();
            continue;
        }
        if (space) t += L' ';
        space = false;
        t += c;
    }
    auto quote = [](wchar_t c) { return c == L'"' || c == L'\'' || c == 0x201C || c == 0x201D || c == 0x2018 || c == 0x2019; };
    // "Email:", "Phone *", a name cut off with "…", quotes the model put around it
    while (!t.empty() && (t.back() == L':' || t.back() == L'*' || t.back() == 0x2026 || t.back() == L' ' || quote(t.back()))) t.pop_back();
    size_t lead = 0;
    while (lead < t.size() && (quote(t[lead]) || t[lead] == L' ')) ++lead;
    return t.substr(lead);
}

std::wstring KeyOf(const std::wstring& ownName, const std::vector<std::wstring>& inner) {
    const std::wstring own = Util::TrimW(ownName);
    if (own.empty()) return inner.empty() ? std::wstring() : Util::TrimW(inner[0]);
    if (!inner.empty()) {
        // An app's own name that runs its texts together ("Carol typing… 10:42"): the first of them is the name
        const std::wstring first = NormalName(inner[0]), all = NormalName(own);
        if (!first.empty() && all.size() > first.size() && all.rfind(first, 0) == 0 && !iswalnum(all[first.size()])) return Util::TrimW(inner[0]);
    }
    // "Dana, typing…, 10:28" (a label made of parts)
    if (const size_t comma = own.find(L", "); comma != std::wstring::npos && comma > 0) return Util::TrimW(own.substr(0, comma));
    return own;
}

NameEntry EntryFromLine(const std::wstring& line) {
    NameEntry e;
    const size_t sep = line.find(L": ");
    if (sep == std::wstring::npos) return e;
    e.kind = line.substr(0, sep);
    e.label = line.substr(sep + 2);
    if (e.label.empty() || e.label == L"(unnamed)") return e;
    for (size_t start = 0;;) {
        const size_t at = e.label.find(L" · ", start);
        e.texts.push_back(e.label.substr(start, at == std::wstring::npos ? std::wstring::npos : at - start));
        if (at == std::wstring::npos) break;
        start = at + 3;
    }
    e.key = KeyOf(e.texts[0], {});
    return e;
}

int NameRank(const NameEntry& e, const std::wstring& w) {
    if (w.empty() || e.texts.empty()) return 0;
    const std::wstring name = NormalName(e.texts[0]);
    if (name.empty() || name == L"(unnamed)") return 0;
    const std::wstring key = NormalName(e.key), label = NormalName(e.label);
    auto wordStart = [](const std::wstring& s, const std::wstring& part) {
        for (size_t p = s.find(part); p != std::wstring::npos; p = s.find(part, p + 1))
            if (p == 0 || !iswalnum(s[p - 1])) return true;
        return false;
    };
    if (name == w || key == w || label == w) return 9;
    if (name.rfind(w, 0) == 0 || label.rfind(w, 0) == 0) return 8;
    int other = 0;   // the best fit among its other texts
    for (size_t i = 1; i < e.texts.size(); ++i) {
        const std::wstring t = NormalName(e.texts[i]);
        if (t.empty()) continue;
        other = std::max(other, t == w ? 7 : t.rfind(w, 0) == 0 ? 5 : t.find(w) != std::wstring::npos ? 3 : 0);
    }
    if (other == 7) return 7;
    if (wordStart(name, w)) return 6;
    if (other == 5) return 5;
    if (name.find(w) != std::wstring::npos) return 4;
    if (other == 3) return 3;
    // Its name among the words given ("the Chats tab"), as whole words: "Item 6" isn't in "Item 61"
    if (name.size() < 4) return 0;
    for (size_t p = w.find(name); p != std::wstring::npos; p = w.find(name, p + 1)) {
        const size_t end = p + name.size();
        if ((p == 0 || !iswalnum(w[p - 1])) && (end == w.size() || !iswalnum(w[end]))) return 1;
    }
    return 0;
}

NameMatch MatchNames(const std::vector<NameEntry>& entries, const std::wstring& wantedIn) {
    NameMatch m;
    std::wstring wanted = NormalName(wantedIn);
    if (wanted.empty()) return m;
    // "Button: Send" (a line copied from the list) names the kind too
    std::wstring kind;
    if (const size_t colon = wanted.find(L": "); colon != std::wstring::npos) {
        const std::wstring k = wanted.substr(0, colon);
        for (const auto& e : entries) {
            if (!e.texts.empty() && Util::ToLowerW(e.kind) == k) { kind = k; break; }
        }
        if (!kind.empty()) wanted = NormalName(wanted.substr(colon + 2));
        if (wanted.empty()) return m;
    }
    std::vector<int> best;
    std::set<std::wstring> seen;
    for (size_t i = 0; i < entries.size(); ++i) {
        const NameEntry& e = entries[i];
        if (e.texts.empty() || (!kind.empty() && Util::ToLowerW(e.kind) != kind)) continue;
        const int rank = NameRank(e, wanted);
        if (rank == 0 || rank < m.rank) continue;
        if (rank > m.rank) {
            m.rank = rank;
            best.clear();
            seen.clear();
        }
        if (seen.insert(Util::ToLowerW(e.kind + L": " + e.label)).second) best.push_back(static_cast<int>(i));
    }
    if (best.size() == 1) m.index = best[0];
    else if (best.size() > 1) m.candidates = std::move(best);
    return m;
}

NameMatch MatchControlName(const std::vector<std::wstring>& lines, const std::wstring& wanted) {
    std::vector<NameEntry> entries;
    entries.reserve(lines.size());
    for (const auto& l : lines) entries.push_back(EntryFromLine(l));
    return MatchNames(entries, wanted);
}

IdentityMatch MatchIdentity(const std::vector<SeenControl>& seen, size_t seenIndex, const std::vector<SeenControl>& live) {
    IdentityMatch r;
    if (seenIndex >= seen.size()) return r;
    const SeenControl& s = seen[seenIndex];
    for (size_t i = 0; i < live.size(); ++i) {
        if (live[i].line == s.line) {
            r.index = static_cast<int>(i);
            r.how = L"the same line";
            return r;
        }
    }
    const std::wstring key = NormalName(s.entry.key);
    if (key.empty() || key == L"(unnamed)") return r;
    auto sameKey = [&](const SeenControl& c) { return c.entry.kind == s.entry.kind && NormalName(c.entry.key) == key; };
    std::set<std::wstring> liveLines, otherSeen;
    for (const auto& c : live) liveLines.insert(c.line);
    for (size_t j = 0; j < seen.size(); ++j) if (j != seenIndex) otherSeen.insert(seen[j].line);
    // The seen controls with this name that aren't there as they were: the one wanted is among them
    size_t unaccounted = 0;
    for (const auto& c : seen) if (sameKey(c) && !liveLines.count(c.line)) ++unaccounted;
    // The controls there now with this name, less those that are exactly another control the model saw (they are those)
    std::vector<int> left;
    for (size_t i = 0; i < live.size(); ++i) if (sameKey(live[i]) && !otherSeen.count(live[i].line)) left.push_back(static_cast<int>(i));
    if (left.empty()) return r;   // gone
    auto others = [&](const NameEntry& e) {
        std::set<std::wstring> o;
        for (size_t k = 1; k < e.texts.size(); ++k) {
            std::wstring n = NormalName(e.texts[k]);
            if (!n.empty() && n != key) o.insert(std::move(n));
        }
        return o;
    };
    const std::set<std::wstring> mine = others(s.entry);
    auto shared = [&](int i) {
        int n = 0;
        for (const auto& t : others(live[static_cast<size_t>(i)].entry)) n += static_cast<int>(mine.count(t));
        return n;
    };
    // One seen and one there now: the same one. With only the one seen control (the rest of the list unknown) it must
    // also still share one of its other texts, when it had any.
    if (left.size() == 1 && unaccounted == 1 && (seen.size() > 1 || mine.empty() || shared(left[0]) > 0)) {
        r.index = left[0];
        r.how = L"its name";
        return r;
    }
    // Several could be it: the one sharing the most of its other texts, or the only one with its id
    int best = -1, bestShared = 0;
    bool tie = false;
    for (int i : left) {
        const int n = shared(i);
        if (n > bestShared) {
            bestShared = n;
            best = i;
            tie = false;
        } else if (n == bestShared && n > 0) {
            tie = true;
        }
    }
    if (best >= 0 && !tie) {
        r.index = best;
        r.how = L"its name and texts";
        return r;
    }
    if (!s.automationId.empty()) {
        int byId = -1, n = 0;
        for (int i : left) {
            if (live[static_cast<size_t>(i)].automationId == s.automationId) {
                byId = i;
                ++n;
            }
        }
        if (n == 1) {
            r.index = byId;
            r.how = L"its id";
            return r;
        }
    }
    r.candidates = std::move(left);
    return r;
}

int ScaleForDpi(int px96, unsigned dpi) { return MulDiv(px96, dpi ? static_cast<int>(dpi) : 96, 96); }

RECT VisiblePart(const RECT& element, const std::vector<RECT>& clips) {
    RECT r = element;
    for (const RECT& c : clips) {
        if (c.right <= c.left || c.bottom <= c.top) continue;
        RECT x{};
        if (!IntersectRect(&x, &r, &c)) return RECT{};
        r = x;
    }
    return r;
}

std::vector<POINT> AimPoints(const RECT& v, unsigned dpi, int minSide, int inset) {
    std::vector<POINT> out;
    const int w = v.right - v.left, h = v.bottom - v.top;
    const int least = ScaleForDpi(minSide, dpi);
    if (w <= 0 || h <= 0 || w < least || h < least) return out;
    const int in = std::min(ScaleForDpi(inset, dpi), (std::min(w, h) - 1) / 2);
    const RECT inner = { v.left + in, v.top + in, v.right - in, v.bottom - in };
    const int iw = inner.right - inner.left, ih = inner.bottom - inner.top;
    auto at = [&](int nx, int dx, int ny, int dy) {
        return POINT{ inner.left + static_cast<LONG>(MulDiv(iw, nx, dx)), inner.top + static_cast<LONG>(MulDiv(ih, ny, dy)) };
    };
    for (const POINT p : { at(1, 2, 1, 2), at(1, 6, 1, 2), at(5, 6, 1, 2), at(1, 2, 1, 4), at(1, 2, 3, 4) }) {
        if (std::none_of(out.begin(), out.end(), [&](const POINT& q) { return q.x == p.x && q.y == p.y; })) out.push_back(p);
    }
    return out;
}

bool ClickControl(HWND hwnd, const std::wstring& name, std::wstring& message, const std::wstring& expected) {
    return ClickControlWith(hwnd, name, message, expected, ClickOptions{}) == ClickResult::Done;
}

namespace {
struct FoundControl {
    ComPtr<IUIAutomationElement> el;
    CONTROLTYPEID type = 0;
    std::wstring line, shown;   // "Button: Send", "Send"
    std::wstring note;          // how it was found when that took more than the plain way ("the list had changed…")
};

// A control as name matching and finding-again see it
NameEntry EntryOf(CONTROLTYPEID type, const std::wstring& listedName, const std::wstring& raw, const std::vector<std::wstring>& inner) {
    NameEntry e;
    e.kind = TypeLabel(type);
    e.label = listedName.empty() ? std::wstring(L"(unnamed)") : listedName;
    if (listedName.empty()) return e;   // no texts: never matched by a name
    const std::wstring own = OneLine(raw, 200);
    if (!own.empty()) e.texts.push_back(own);
    for (const auto& t : inner) if (own.empty() || NormalName(t) != NormalName(own)) e.texts.push_back(t);
    if (e.texts.empty()) e.texts.push_back(listedName);
    e.key = KeyOf(raw, inner);
    return e;
}
std::wstring NameOfLine(const std::wstring& line) {
    const size_t sep = line.find(L": ");
    return sep == std::wstring::npos ? line : line.substr(sep + 2);
}
SeenControl SeenOf(const ListedControl& c) { return { EntryOf(c.type, NameOfLine(c.line), c.rawName, c.inner), c.line, c.automationId }; }
SeenControl SeenOf(const Control& c, const std::wstring& line) { return { EntryOf(c.type, c.name, c.rawName, c.inner), line, c.automationId }; }

// The list the model was shown, for finding a control it named by number again; seen[seenIndex] is that control. When
// the list in memory is another one (read since for another window), only what its line says.
std::vector<SeenControl> ShownBefore(HWND hwnd, int number, const std::wstring& expected, size_t& seenIndex) {
    std::vector<ListedControl> shown;
    {
        std::lock_guard lock(g_listMutex);
        if (g_shownWindow == hwnd) shown = g_shown;
    }
    std::vector<SeenControl> seen;
    for (const auto& c : shown) seen.push_back(SeenOf(c));
    if (number >= 1 && static_cast<size_t>(number) <= seen.size() && seen[static_cast<size_t>(number) - 1].line == expected) {
        seenIndex = static_cast<size_t>(number) - 1;
        return seen;
    }
    for (size_t i = 0; i < seen.size(); ++i) {
        if (seen[i].line == expected) {
            seenIndex = i;
            return seen;
        }
    }
    SeenControl only;
    only.line = expected;
    only.entry = EntryFromLine(expected);
    seenIndex = 0;
    return { only };
}

// Brings a control that is scrolled out of view into view (UI Automation's ScrollItem pattern, as the app scrolls itself).
// True once it shows.
bool ScrollIntoViewIfCan(IUIAutomationElement* el) {
    ComPtr<IUnknown> pattern;
    ComPtr<IUIAutomationScrollItemPattern> scroll;
    if (FAILED(el->GetCurrentPattern(UIA_ScrollItemPatternId, &pattern)) || !pattern || FAILED(pattern->QueryInterface(IID_PPV_ARGS(&scroll))) || !scroll ||
        FAILED(scroll->ScrollIntoView()))
        return false;
    for (int i = 0; i < 8; ++i) {
        BOOL off = TRUE;
        if (SUCCEEDED(el->get_CurrentIsOffscreen(&off)) && !off) return true;
        Sleep(40);
    }
    return false;
}

// The control a click (or a background typing step) means: by number, name or whole line, from the list just read or
// the app's controls (a name that isn't there yet is waited for), checked against the options (boxes only, the
// caller's allow). Done = found, in `f`; otherwise nothing was done and `message` says why.
ClickResult FindControl(IUIAutomation* uia, HWND hwnd, const std::wstring& name, std::wstring& message, const std::wstring& expected,
                        const ClickOptions& options, FoundControl& f) {
    const int number = ParseControlNumber(name);
    // Several controls fit the name: say which, so the next try names one (a click is never a guess)
    auto several = [&](const std::vector<std::wstring>& lines, const std::vector<int>& which) {
        message = L"“" + Util::TrimW(name) + L"” fits several controls:";
        for (size_t i = 0; i < which.size() && i < 6; ++i) message += (i ? L"," : L"") + std::wstring(L" “") + lines[static_cast<size_t>(which[i])] + L"”";
        message += L". Name the one you mean by its whole line (e.g. “" + lines[static_cast<size_t>(which[0])] + L"”) or its number.";
        return ClickResult::Failed;
    };

    ComPtr<IUIAutomationElement> el;
    CONTROLTYPEID type = 0;
    std::wstring line, raw, key, note;
    int chosenNo = 0;
    bool away = false;   // a row scrolled out of view: brought into view before anything is done to it

    // 1. The list just read, while the app still looks the same: one small query instead of reading every control again
    if (options.reuseList) {
        std::vector<ListedControl> list;
        {
            std::lock_guard lock(g_listMutex);
            if (g_listWindow == hwnd) list = g_list;
        }
        int idx = -1;
        if (!list.empty() && number > 0) {
            if (static_cast<size_t>(number) <= list.size()) idx = number - 1;
            if (!expected.empty() && (idx < 0 || list[static_cast<size_t>(idx)].line != expected)) {
                idx = -1;
                for (size_t i = 0; i < list.size(); ++i) if (list[i].line == expected) { idx = static_cast<int>(i); break; }
            }
        } else if (!list.empty()) {
            std::vector<std::wstring> lines;
            std::vector<NameEntry> entries;
            for (const auto& c : list) {
                const bool fits = !options.boxesOnly || IsBoxType(c.type);
                lines.push_back(fits ? c.line : std::wstring());
                entries.push_back(fits ? SeenOf(c).entry : NameEntry{});
            }
            const NameMatch match = MatchNames(entries, name);
            if (!match.candidates.empty() && match.rank == 9) return several(lines, match.candidates);
            // A row that fits only partly may have a better fit scrolled out of view: read the app (below)
            if (match.index >= 0 && (match.rank == 9 || !IsRowType(list[static_cast<size_t>(match.index)].type))) idx = match.index;
        }
        if (idx >= 0) {
            const ListedControl& c = list[static_cast<size_t>(idx)];
            el = FindListed(uia, hwnd, c);
            if (el) {
                type = c.type;
                line = c.line;
                raw = c.rawName;
                key = KeyOf(c.rawName, c.inner);
                chosenNo = idx + 1;
            }
        }
    }

    // 2. Read the app's controls; a name that isn't there yet is waited for (up to options.waitMs)
    if (!el) {
        ComPtr<IUIAutomationElement> root;
        if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) {
            message = L"Couldn't read the app's controls.";
            return ClickResult::Failed;
        }
        const ULONGLONG start = GetTickCount64();
        for (int round = 0;; ++round) {
            const bool lastRound = GetTickCount64() - start >= static_cast<ULONGLONG>(std::max(0, options.waitMs));
            std::vector<Control> controls;
            if (!CollectControls(uia, hwnd, controls, 2500)) {
                message = L"Couldn't read the app's controls.";
                return ClickResult::Failed;
            }
            const auto labeled = LabelControls(controls, 200);
            RememberList(hwnd, controls, labeled);
            int bestIdx = -1;
            if (number > 0) {
                const size_t n = static_cast<size_t>(number);
                if (expected.empty() || (n <= labeled.size() && labeled[n - 1].line == expected)) {
                    if (n > labeled.size()) {
                        message = L"There is no control number " + std::to_wstring(number) + L" now. Look again before clicking.";
                        return ClickResult::Failed;
                    }
                    bestIdx = static_cast<int>(labeled[n - 1].index);
                } else {
                    // The app changed since the model looked: the control it saw under that number, wherever it is now
                    for (size_t p = 0; p < labeled.size(); ++p) {
                        if (labeled[p].line != expected) continue;
                        bestIdx = static_cast<int>(labeled[p].index);
                        note = L"the list had changed since you looked: it is number " + std::to_wstring(p + 1) + L" now";
                        break;
                    }
                    if (bestIdx < 0) {
                        // Changed itself too (a chat's last message, its time): found again by what it is, when only one
                        // control can be it
                        size_t seenIndex = 0;
                        const std::vector<SeenControl> seen = ShownBefore(hwnd, number, expected, seenIndex);
                        std::vector<SeenControl> live;
                        live.reserve(labeled.size());
                        for (const auto& l : labeled) live.push_back(SeenOf(controls[l.index], l.line));
                        const IdentityMatch same = MatchIdentity(seen, seenIndex, live);
                        if (same.index >= 0) {
                            bestIdx = static_cast<int>(labeled[static_cast<size_t>(same.index)].index);
                            note = L"the list had changed since you looked: “" + NameOfLine(expected) + L"” is “" +
                                   NameOfLine(labeled[static_cast<size_t>(same.index)].line) + L"” now, number " + std::to_wstring(same.index + 1) +
                                   L" (found again by " + same.how + L")";
                        } else if (!same.candidates.empty()) {
                            message = L"The app changed since you looked: “" + expected + L"” isn't there as it was, and it can't be told which "
                                      L"control it is now (";
                            for (size_t i = 0; i < same.candidates.size() && i < 6; ++i)
                                message += (i ? L", " : L"") + std::wstring(L"“") + labeled[static_cast<size_t>(same.candidates[i])].line + L"”";
                            message += L"). Look again before clicking.";
                            return ClickResult::Failed;
                        } else if (n > labeled.size()) {
                            message = L"There is no control number " + std::to_wstring(number) + L" now. Look again before clicking.";
                            return ClickResult::Failed;
                        } else {
                            message = L"The app changed since you looked: “" + expected + L"” isn't there now (number " + std::to_wstring(number) +
                                      L" is “" + labeled[n - 1].line + L"”). Look again before clicking.";
                            return ClickResult::Failed;
                        }
                    }
                }
            } else {
                std::vector<std::wstring> lines;
                std::vector<NameEntry> entries;
                for (const auto& l : labeled) {
                    const Control& c = controls[l.index];
                    const bool fits = !options.boxesOnly || IsBoxType(c.type);
                    lines.push_back(fits ? l.line : std::wstring());
                    entries.push_back(fits ? EntryOf(c.type, c.name, c.rawName, c.inner) : NameEntry{});
                }
                const NameMatch match = MatchNames(entries, name);
                // Rows scrolled out of view (a long chat list, a settings page): the whole name there beats part of one
                // on screen, and the same fit in both places is several. Looked at first and once the wait is over.
                // (only against rows on screen, or nothing: a row out of view never takes a click meant for a button)
                bool rowsToo = !options.boxesOnly && match.rank == 0;
                for (int i : match.index >= 0 ? std::vector<int>{ match.index } : match.candidates)
                    rowsToo = rowsToo || (!options.boxesOnly && IsRowType(controls[labeled[static_cast<size_t>(i)].index].type));
                if (rowsToo && match.rank < 9 && (round == 0 || lastRound)) {
                    std::vector<Control> hidden = ReadRows(uia, root.p, true, 400);
                    std::vector<NameEntry> hiddenEntries;
                    for (const auto& c : hidden) hiddenEntries.push_back(EntryOf(c.type, c.name, c.rawName, c.inner));
                    const NameMatch out = MatchNames(hiddenEntries, name);
                    auto lineOf = [&](const Control& c) { return std::wstring(TypeLabel(c.type)) + L": " + c.name + L" (out of view)"; };
                    if (out.rank > match.rank) {
                        if (!out.candidates.empty()) {
                            std::vector<std::wstring> hiddenLines;
                            for (const auto& c : hidden) hiddenLines.push_back(lineOf(c));
                            return several(hiddenLines, out.candidates);
                        }
                        Control& c = hidden[static_cast<size_t>(out.index)];
                        type = c.type;
                        line = std::wstring(TypeLabel(c.type)) + L": " + c.name;
                        raw = c.rawName;
                        key = KeyOf(c.rawName, c.inner);
                        el = std::move(c.element);
                        away = true;
                        break;
                    }
                    if (out.rank > 0 && out.rank == match.rank) {
                        std::vector<std::wstring> both = lines;
                        std::vector<int> which = match.index >= 0 ? std::vector<int>{ match.index } : match.candidates;
                        for (int i : out.index >= 0 ? std::vector<int>{ out.index } : out.candidates) {
                            which.push_back(static_cast<int>(both.size()));
                            both.push_back(lineOf(hidden[static_cast<size_t>(i)]));
                        }
                        return several(both, which);
                    }
                }
                if (!match.candidates.empty()) return several(lines, match.candidates);
                if (match.index >= 0) bestIdx = static_cast<int>(labeled[static_cast<size_t>(match.index)].index);
            }
            if (bestIdx >= 0) {
                for (size_t p = 0; p < labeled.size(); ++p) {
                    if (static_cast<int>(labeled[p].index) == bestIdx) { chosenNo = static_cast<int>(p) + 1; break; }
                }
                Control& c = controls[static_cast<size_t>(bestIdx)];
                type = c.type;
                line = std::wstring(TypeLabel(c.type)) + L": " + (c.name.empty() ? std::wstring(L"(unnamed)") : c.name);
                raw = c.rawName;
                key = KeyOf(c.rawName, c.inner);
                el = std::move(c.element);
                break;
            }
            if (lastRound) {
                // Not there: what is, so the next try can name it without looking first
                message = (options.boxesOnly ? L"No text box called “" : L"No control called “") + Util::TrimW(name) + L"”" +
                          (options.waitMs > 0 ? L" (waited " + std::to_wstring((options.waitMs + 500) / 1000) + L" s)" : std::wstring()) + L".";
                std::wstring some;
                size_t listed = 0;
                for (const auto& l : labeled) {
                    if (l.line.find(L"(unnamed)") != std::wstring::npos) continue;
                    if (listed++ >= 12) break;
                    some += (some.empty() ? L"" : L"; ") + l.line;
                }
                if (!some.empty()) message += L" Controls there now: " + some + L".";
                return ClickResult::Failed;
            }
            Sleep(200);
        }
    }
    if (!el) {
        message = L"No control called “" + Util::TrimW(name) + L"”.";
        return ClickResult::Failed;
    }
    if (options.boxesOnly && !IsBoxType(type)) {
        message = L"“" + line + L"” isn't a text box. Name the box to type into (a Text box, Text area or Dropdown), or click_control first.";
        return ClickResult::Failed;
    }
    // Approvals judge the control by its own name, as before rows showed their texts (a chat's last message is the
    // other person's words, not what the click does)
    const std::wstring judged = IsRowType(type) && !key.empty() ? std::wstring(TypeLabel(type)) + L": " + OneLine(raw.empty() ? key : raw, 70) : line;
    if (options.allow && !options.allow(judged)) {
        message = judged;
        return ClickResult::NotAllowed;
    }
    {
        // A row is told by its own name, not the texts after it ("Clicked “Mom”")
        const size_t sep = judged.find(L": ");
        f.shown = sep == std::wstring::npos ? judged : judged.substr(sep + 2);
        if (f.shown == L"(unnamed)") f.shown = TypeLabel(type);
    }
    if (away) {
        if (!ScrollIntoViewIfCan(el.p)) {
            message = L"“" + f.shown + L"” is out of view and the app doesn't scroll to it. Scroll to it first, then click it.";
            return ClickResult::Failed;
        }
        note = L"it was out of view: scrolled to it first";
    } else {
        // Still the same control at the moment of acting (the list may change between reading it and the click): there,
        // of the same kind, and still called by the same name
        CONTROLTYPEID now = 0;
        BSTR current = nullptr;
        const bool there = SUCCEEDED(el->get_CurrentControlType(&now)) && SUCCEEDED(el->get_CurrentName(&current));
        const std::wstring currentName = current ? std::wstring(current, SysStringLen(current)) : std::wstring();
        SysFreeString(current);
        const std::wstring k = NormalName(key);
        if (!there || now != type || (!raw.empty() && currentName != raw && (k.empty() || NormalName(currentName).rfind(k, 0) != 0))) {
            message = L"“" + f.shown + L"” changed just as Wincast was about to click it. Look again before clicking.";
            return ClickResult::Failed;
        }
    }
    if (options.chosen) *options.chosen = line;
    if (options.chosenNumber) *options.chosenNumber = chosenNo;
    f.el = std::move(el);
    f.type = type;
    f.line = line;
    f.note = note;
    return ClickResult::Done;
}

// What a click on a row or tab can change, to tell whether the app reacted to it
struct Reaction {
    int selected = -1;              // its selection state (-1: it has none)
    bool gone = false;              // the control went away (the page moved on)
    std::vector<uint8_t> look;      // the window's tiny grey picture
    std::vector<uint8_t> own;       // the control's own part of the screen (only when the app is in front)
    std::wstring title;
    int windows = 0;                // visible top-level windows (a row that opens something in another window)
};

int VisibleTopWindows() {
    int count = 0;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) ++*reinterpret_cast<int*>(lp);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&count));
    return count;
}

Reaction ReactionOf(IUIAutomationElement* el, HWND root, bool background) {
    Reaction r;
    CONTROLTYPEID type = 0;
    r.gone = FAILED(el->get_CurrentControlType(&type));
    ComPtr<IUnknown> pattern;
    ComPtr<IUIAutomationSelectionItemPattern> sel;
    if (!r.gone && SUCCEEDED(el->GetCurrentPattern(UIA_SelectionItemPatternId, &pattern)) && pattern &&
        SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&sel))) && sel) {
        BOOL on = FALSE;
        if (SUCCEEDED(sel->get_CurrentIsSelected(&on))) r.selected = on ? 1 : 0;
    }
    r.look = ScreenCapture::WindowLook(root);
    RECT box{};
    if (!background && !r.gone && SUCCEEDED(el->get_CurrentBoundingRectangle(&box)) && !IsRectEmpty(&box) && !ScreenCapture::WincastCovers(box))
        r.own = ScreenCapture::ScreenThumb(box);
    wchar_t title[256] = {};
    GetWindowTextW(root, title, ARRAYSIZE(title));
    r.title = title;
    r.windows = VisibleTopWindows();
    return r;
}

// Whether the app reacted since `before`: the row became selected, the control went away, the window's title changed, a
// window opened, or the picture changed. A window that just came to the front still repaints a little (its frame, a
// focus mark: 1% of it in the bench), so on the screen it is a change over most of the control (a highlight), or a large part of the
// window; a window behind the others is drawn by itself and doesn't do that. Watched for up to `waitMs`.
bool Reacted(IUIAutomationElement* el, HWND root, const Reaction& before, int waitMs, bool background) {
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        Sleep(70);
        const Reaction now = ReactionOf(el, root, background);
        const bool looks = background ? StepCheck::ChangedShare(before.look, now.look) > 0.004
                                      : StepCheck::ChangedShare(before.own, now.own) > 0.15 || StepCheck::ChangedShare(before.look, now.look) > 0.03;
        if (now.gone || (before.selected == 0 && now.selected == 1) || now.title != before.title || now.windows > before.windows || looks) return true;
        if (GetTickCount64() - start >= static_cast<ULONGLONG>(waitMs)) return false;
    }
}

// `target` is the element at a point, or one of the elements it sits in
bool IsWithin(IUIAutomation* uia, IUIAutomationTreeWalker* walker, ComPtr<IUIAutomationElement> at, IUIAutomationElement* target) {
    for (int depth = 0; at && depth < 12; ++depth) {
        BOOL same = FALSE;
        if (SUCCEEDED(uia->CompareElements(at.p, target, &same)) && same) return true;
        ComPtr<IUIAutomationElement> up;
        if (!walker || FAILED(walker->GetParentElement(at.p, &up))) return false;
        at = std::move(up);
    }
    return false;
}

// Where a real mouse click on a control lands: in the part of it that shows (its box cut by the window, the screen and
// the lists and pages around it: a row half scrolled past the bottom of its list shows only its top), at a spot where
// the control itself is under the mouse and no other window covers it. False with the reason when there is none.
bool AimAt(IUIAutomation* uia, IUIAutomationElement* el, HWND hwnd, POINT& pt, std::wstring& why) {
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (!root) root = hwnd;
    ComPtr<IUIAutomationTreeWalker> walker;
    uia->get_ControlViewWalker(&walker);
    for (int attempt = 0; attempt < 2; ++attempt) {
        RECT box{};
        if (FAILED(el->get_CurrentBoundingRectangle(&box)) || IsRectEmpty(&box)) {
            why = L"it has no place on the screen";
            return false;
        }
        std::vector<RECT> clips;
        RECT window{};
        if (GetWindowRect(root, &window)) clips.push_back(window);
        const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        clips.push_back({ vx, vy, vx + GetSystemMetrics(SM_CXVIRTUALSCREEN), vy + GetSystemMetrics(SM_CYVIRTUALSCREEN) });
        std::vector<ComPtr<IUIAutomationElement>> holders;   // the nearest elements it sits in (its list, the list's pane)
        if (walker) {
            ComPtr<IUIAutomationElement> up;
            walker->GetParentElement(el, &up);
            for (int depth = 0; up && depth < 30; ++depth) {
                RECT r{};
                if (SUCCEEDED(up->get_CurrentBoundingRectangle(&r)) && !IsRectEmpty(&r)) clips.push_back(r);
                UIA_HWND native = nullptr;
                const bool atWindow = SUCCEEDED(up->get_CurrentNativeWindowHandle(&native)) && static_cast<HWND>(native) == root;
                ComPtr<IUIAutomationElement> next;
                const bool more = !atWindow && SUCCEEDED(walker->GetParentElement(up.p, &next));
                if (holders.size() < 2 && !atWindow) holders.push_back(std::move(up));
                if (!more) break;
                up = std::move(next);
            }
        }
        const RECT visible = VisiblePart(box, clips);
        const std::vector<POINT> points = AimPoints(visible, GetDpiForWindow(root));
        if (points.empty()) {
            if (attempt == 0 && ScrollIntoViewIfCan(el)) {
                Sleep(120);
                continue;
            }
            why = IsRectEmpty(&visible) ? L"it is out of view" : L"too little of it shows to click it safely";
            return false;
        }
        why = L"something else is over it";
        int coarse = -1;   // a point where the list it sits in answers instead of it (an app that hit-tests only its lists)
        for (size_t i = 0; i < points.size(); ++i) {
            const POINT p = points[i];
            HWND under = WindowFromPoint(p);
            if (!under || GetAncestor(under, GA_ROOT) != root) {
                why = L"another window covers it";
                continue;
            }
            ComPtr<IUIAutomationElement> at;
            if (FAILED(uia->ElementFromPoint(p, &at)) || !at) continue;
            for (const auto& h : holders) {
                BOOL same = FALSE;
                if (coarse < 0 && SUCCEEDED(uia->CompareElements(at.p, h.p, &same)) && same) coarse = static_cast<int>(i);
            }
            if (IsWithin(uia, walker.p, std::move(at), el)) {
                pt = p;
                return true;
            }
        }
        if (coarse >= 0) {
            pt = points[static_cast<size_t>(coarse)];
            return true;
        }
        return false;
    }
    return false;
}
} // namespace

ClickResult ClickControlWith(HWND hwnd, const std::wstring& name, std::wstring& message, const std::wstring& expected, const ClickOptions& options) {
    const std::wstring wanted = Util::ToLowerW(Util::TrimW(name));
    if (wanted.empty()) {
        message = L"No control name given.";
        return ClickResult::Failed;
    }

    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!CreateUia(uia)) {
        message = L"UI Automation isn't available.";
        return ClickResult::Failed;
    }

    FoundControl found;
    if (const ClickResult r = FindControl(uia.p, hwnd, name, message, expected, options, found); r != ClickResult::Done) return r;
    IUIAutomationElement* elp = found.el.p;
    const CONTROLTYPEID type = found.type;
    const std::wstring& shown = found.shown;
    const std::wstring how = found.note.empty() ? std::wstring() : L" (" + found.note + L")";
    const ForegroundLock keepBehind(options.background);
    if (type == UIA_EditControlTypeId || type == UIA_DocumentControlTypeId || type == UIA_ComboBoxControlTypeId) {
        // In the background a box is only chosen: focusing it would bring the app forward, and the typing step fills it
        // by its value instead
        if (options.background) {
            message = L"Chose “" + shown + L"”" + how;
            return ClickResult::Done;
        }
        if (SUCCEEDED(elp->SetFocus())) {
            message = L"Focused “" + shown + L"”" + how;
            return ClickResult::Done;
        }
    }

    // Rows and tabs: an app may answer "done" to UI Automation and do nothing (a web list that only listens to clicks, a
    // list whose Invoke is empty), so each try is checked, and the next way tried when nothing reacted. Choosing a row
    // twice does no harm. A button, link or menu item is pressed once: pressing it again could send twice, and the
    // step's own check says whether it worked.
    const bool checked = IsRowType(type) || type == UIA_TabItemControlTypeId;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (!root) root = hwnd;
    const Reaction before = checked ? ReactionOf(elp, root, options.background) : Reaction{};
    bool triedPatterns = false;
    auto done = [&](const wchar_t* verb) {
        message = std::wstring(verb) + L" “" + shown + L"”" + how;
        return ClickResult::Done;
    };
    // A row that was already the chosen one shows nothing new when chosen again: that is still done
    auto worked = [&]() { return !checked || before.selected == 1 || Reacted(elp, root, before, 450, options.background); };

    ComPtr<IUnknown> pattern;
    if (SUCCEEDED(elp->GetCurrentPattern(UIA_InvokePatternId, &pattern)) && pattern) {
        ComPtr<IUIAutomationInvokePattern> invoke;
        if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&invoke))) && invoke && SUCCEEDED(invoke->Invoke())) {
            triedPatterns = true;
            if (worked()) return done(L"Clicked");
        }
    }
    pattern.reset();
    if (SUCCEEDED(elp->GetCurrentPattern(UIA_SelectionItemPatternId, &pattern)) && pattern) {
        ComPtr<IUIAutomationSelectionItemPattern> sel;
        if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&sel))) && sel && SUCCEEDED(sel->Select())) {
            triedPatterns = true;
            if (worked()) return done(L"Selected");
        }
    }
    if (!checked || !triedPatterns) {   // (a tree item that only opens and closes)
        pattern.reset();
        if (SUCCEEDED(elp->GetCurrentPattern(UIA_TogglePatternId, &pattern)) && pattern) {
            ComPtr<IUIAutomationTogglePattern> toggle;
            if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&toggle))) && toggle && SUCCEEDED(toggle->Toggle())) return done(L"Toggled");
        }
        pattern.reset();
        if (SUCCEEDED(elp->GetCurrentPattern(UIA_ExpandCollapsePatternId, &pattern)) && pattern) {
            ComPtr<IUIAutomationExpandCollapsePattern> expand;
            if (SUCCEEDED(pattern->QueryInterface(IID_PPV_ARGS(&expand))) && expand && SUCCEEDED(expand->Expand())) return done(L"Opened");
        }
    }

    // A real mouse click on the part of the control that shows (not in the background: it needs the app in front)
    const std::wstring unanswered = triedPatterns ? L" (the app didn't react when Wincast chose it through UI Automation)" : L"";
    if (options.background) {
        message = L"“" + shown + L"” only takes a real mouse click" + unanswered;
        return ClickResult::NeedsScreen;
    }
    POINT pt = {};
    std::wstring why;
    if (!AimAt(uia.p, elp, hwnd, pt, why)) {
        message = L"Didn't click “" + shown + L"”: " + why + L"." + unanswered;
        return ClickResult::Failed;
    }
    POINT old = {};
    GetCursorPos(&old);
    SetCursorPos(pt.x, pt.y);
    INPUT in[2] = {};
    in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    in[1].type = INPUT_MOUSE; in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, in, sizeof(INPUT));
    Sleep(60);
    SetCursorPos(old.x, old.y);
    message = L"Clicked “" + shown + L"”" + (triedPatterns ? std::wstring(L" with the mouse") : std::wstring()) + how;
    return ClickResult::Done;
}

ClickResult SetBoxText(HWND hwnd, const std::wstring& box, const std::wstring& text, const std::wstring& expected, const ClickOptions& optionsIn,
                       std::wstring& message, FocusState& before, FocusState& after) {
    before = {};
    after = {};
    if (Util::TrimW(box).empty()) {
        message = L"No text box given.";
        return ClickResult::Failed;
    }
    ComScope com;
    ComPtr<IUIAutomation> uia;
    if (!CreateUia(uia)) {
        message = L"UI Automation isn't available.";
        return ClickResult::Failed;
    }
    ClickOptions options = optionsIn;
    options.boxesOnly = true;
    FoundControl found;
    if (const ClickResult r = FindControl(uia.p, hwnd, box, message, expected, options, found); r != ClickResult::Done) return r;
    ComPtr<IUIAutomationValuePattern> value;
    {
        ComPtr<IUnknown> pattern;
        if (SUCCEEDED(found.el->GetCurrentPattern(UIA_ValuePatternId, &pattern)) && pattern) pattern->QueryInterface(IID_PPV_ARGS(&value));
    }
    BOOL readOnly = TRUE, password = FALSE;
    found.el->get_CurrentIsPassword(&password);
    if (!value || FAILED(value->get_CurrentIsReadOnly(&readOnly)) || readOnly || password) {
        message = L"“" + found.shown + L"” takes text only from the keyboard";
        return ClickResult::NeedsScreen;
    }
    before = StateOf(found.el.p);
    // What it holds plus the text, as typing at its end leaves it (read from the box itself, not cut short)
    std::wstring current;
    {
        BSTR v = nullptr;
        if (SUCCEEDED(value->get_CurrentValue(&v)) && v) current.assign(v, SysStringLen(v));
        if (v) SysFreeString(v);
    }
    BSTR next = SysAllocString((current + text).c_str());
    HRESULT hr = E_OUTOFMEMORY;
    if (next) {
        const ForegroundLock keepBehind(true);
        hr = value->SetValue(next);
    }
    if (next) SysFreeString(next);
    if (FAILED(hr)) {
        message = L"“" + found.shown + L"” didn't take text that way";
        return ClickResult::NeedsScreen;
    }
    // The box shows the new text at once in most apps, a moment later in some
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        after = StateOf(found.el.p);
        if (after.value != before.value || GetTickCount64() - start >= 600) break;
        Sleep(60);
    }
    message = L"Filled “" + found.shown + L"”" + (found.note.empty() ? std::wstring() : L" (" + found.note + L")");
    return ClickResult::Done;
}

ClickResult ScrollInBackground(HWND hwnd, const POINT* at, bool horizontal, int notches, double& beforePct, double& afterPct, std::wstring& message) {
    beforePct = afterPct = -1;
    ComScope com;
    ComPtr<IUIAutomation> uia;
    ComPtr<IUIAutomationElement> root;
    if (!hwnd || !CreateUia(uia) || FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) {
        message = L"Couldn't read the app's controls.";
        return ClickResult::NeedsScreen;
    }
    VARIANT yes;
    VariantInit(&yes);
    yes.vt = VT_BOOL;
    yes.boolVal = VARIANT_TRUE;
    ComPtr<IUIAutomationCondition> scrolls;
    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(uia->CreatePropertyCondition(UIA_IsScrollPatternAvailablePropertyId, yes, &scrolls)) || !scrolls ||
        FAILED(root->FindAll(TreeScope_Subtree, scrolls.p, &found)) || !found) {
        message = L"Nothing in the window scrolls through UI Automation.";
        return ClickResult::NeedsScreen;
    }
    // The part under the point (the smallest one there), or the largest part when no point was given
    ComPtr<IUIAutomationScrollPattern> best;
    double bestArea = 0;
    int count = 0;
    found->get_Length(&count);
    for (int i = 0; i < count && i < 200; ++i) {
        ComPtr<IUIAutomationElement> el;
        ComPtr<IUIAutomationScrollPattern> sp;
        if (FAILED(found->GetElement(i, &el)) || !el) continue;
        {
            ComPtr<IUnknown> pattern;
            if (FAILED(el->GetCurrentPattern(UIA_ScrollPatternId, &pattern)) || !pattern || FAILED(pattern->QueryInterface(IID_PPV_ARGS(&sp))) || !sp) continue;
        }
        BOOL can = FALSE;
        if (FAILED(horizontal ? sp->get_CurrentHorizontallyScrollable(&can) : sp->get_CurrentVerticallyScrollable(&can)) || !can) continue;
        RECT r{};
        el->get_CurrentBoundingRectangle(&r);
        const double area = static_cast<double>(r.right - r.left) * (r.bottom - r.top);
        if (area <= 0) continue;
        if (at && !PtInRect(&r, *at)) continue;
        if (!best || (at ? area < bestArea : area > bestArea)) {
            best = std::move(sp);
            bestArea = area;
        }
    }
    if (!best) {
        message = L"Nothing there scrolls through UI Automation.";
        return ClickResult::NeedsScreen;
    }
    auto position = [&] {
        double p = -1;
        if (FAILED(horizontal ? best->get_CurrentHorizontalScrollPercent(&p) : best->get_CurrentVerticalScrollPercent(&p))) p = -1;
        return p;
    };
    beforePct = position();
    double view = -1;
    if (FAILED(horizontal ? best->get_CurrentHorizontalViewSize(&view) : best->get_CurrentVerticalViewSize(&view))) view = -1;
    constexpr double kNoScroll = -1;   // UIA_ScrollPatternNoScroll: leave the other direction alone
    const ForegroundLock keepBehind(true);
    bool moved = false;
    if (beforePct >= 0 && view > 0 && view < 100) {
        // A wheel step moves about a tenth of what the part shows: in scroll-position terms, that share of the hidden rest
        const double shown = view / 100.0;
        const double perNotch = std::min(50.0, shown * 0.1 / std::max(1.0 - shown, 0.01) * 100.0);
        const double target = std::clamp(beforePct + notches * perNotch, 0.0, 100.0);
        moved = SUCCEEDED(horizontal ? best->SetScrollPercent(target, kNoScroll) : best->SetScrollPercent(kNoScroll, target));
    }
    if (!moved) {   // no position to go by: a line at a time, three per wheel step
        const ScrollAmount step = notches > 0 ? ScrollAmount_SmallIncrement : ScrollAmount_SmallDecrement;
        for (int i = 0; i < std::abs(notches) * 3; ++i) {
            if (FAILED(horizontal ? best->Scroll(step, ScrollAmount_NoAmount) : best->Scroll(ScrollAmount_NoAmount, step))) break;
            moved = true;
        }
    }
    if (!moved) {
        message = L"That part didn't scroll through UI Automation.";
        return ClickResult::NeedsScreen;
    }
    Sleep(120);
    afterPct = position();
    return ClickResult::Done;
}

std::vector<HWND> ProcessWindows(HWND hwnd) {
    std::vector<HWND> out;
    DWORD pid = 0;
    if (!hwnd || !GetWindowThreadProcessId(hwnd, &pid) || !pid) return out;
    struct State { DWORD pid; std::vector<HWND>* out; } state{ pid, &out };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* st = reinterpret_cast<State*>(lp);
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p != st->pid || !IsWindowVisible(h)) return TRUE;
        BOOL cloaked = FALSE;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) return TRUE;
        wchar_t cls[64] = {};
        GetClassNameW(h, cls, ARRAYSIZE(cls));
        if (_wcsicmp(cls, L"tooltips_class32") == 0) return TRUE;   // a hover tip is no window a step opened
        RECT r{};
        GetWindowRect(h, &r);
        if (r.right - r.left < 40 || r.bottom - r.top < 20) return TRUE;
        st->out->push_back(h);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&state));
    return out;
}

bool StopsDrawingWhenCovered(HWND hwnd) {
    HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    if (!root) return false;
    wchar_t cls[64] = {};
    GetClassNameW(root, cls, ARRAYSIZE(cls));
    return wcsncmp(cls, L"Chrome_WidgetWin", 16) == 0;
}

bool PartlyVisible(HWND hwnd) {
    HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    if (!root || !IsWindowVisible(root) || IsIconic(root)) return false;
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(root, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) GetWindowRect(root, &r);
    const RECT screen = { GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                          GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                          GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
    RECT on{};
    if (!IntersectRect(&on, &r, &screen)) return false;
    // A 9 x 7 grid over the part on screen: any point where this window is the one shown
    for (int y = 0; y < 7; ++y) {
        for (int x = 0; x < 9; ++x) {
            const POINT p = { on.left + (on.right - on.left) * (2 * x + 1) / 18, on.top + (on.bottom - on.top) * (2 * y + 1) / 14 };
            HWND at = WindowFromPoint(p);
            if (at && GetAncestor(at, GA_ROOT) == root) return true;
        }
    }
    return false;
}

bool ShowBehind(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (!root) root = hwnd;
    if (IsIconic(root)) ShowWindow(root, SW_SHOWNOACTIVATE);
    return true;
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

namespace {
// Keys go only to the app they were meant for: the one in front when the typing or key presses began. It is checked
// again before each chunk of typing and each key chord; when another app has come to the front meanwhile (the user
// switched, a notification took the focus), the rest isn't sent. A dialog or window of the same app may come forward:
// keys often open one, and the next keys are meant for it.
struct KeysTarget {
    DWORD pid = 0;
    KeysTarget() {
        if (HWND fg = GetForegroundWindow()) GetWindowThreadProcessId(fg, &pid);
    }
    bool StillInFront() const {
        if (!pid) return true;   // nothing was in front to compare with (as before)
        for (int i = 0; i < 4; ++i) {
            if (HWND fg = GetForegroundWindow()) {
                DWORD now = 0;
                GetWindowThreadProcessId(fg, &now);
                return now == pid;
            }
            Sleep(25);   // no window in front for a moment, while one replaces another
        }
        return false;
    }
};
} // namespace

bool TypeText(std::wstring_view text, std::wstring& error, bool softBreaks) {
    if (text.empty()) {
        error = L"Nothing to type.";
        return false;
    }
    if (text.size() > 2000) text = text.substr(0, 2000);

    const KeysTarget target;
    size_t total = 0, sent = 0, pending = 0;
    for (wchar_t ch : text) if (ch != L'\r') ++total;
    std::vector<INPUT> batch;
    auto flush = [&]() {
        if (batch.empty()) return true;
        if (!target.StillInFront()) {
            error = L"Stopped typing: another app came to the front after " + std::to_wstring(sent) + L" of " + std::to_wstring(total) +
                    L" characters, so the rest wasn't typed.";
            batch.clear();
            return false;
        }
        SendInput(static_cast<UINT>(batch.size()), batch.data(), sizeof(INPUT));
        batch.clear();
        sent += pending;
        pending = 0;
        Sleep(12);
        return true;
    };

    for (wchar_t ch : text) {
        if (ch == L'\r') continue;
        ++pending;
        INPUT down = {}, up = {};
        down.type = up.type = INPUT_KEYBOARD;
        if (ch == L'\n' && softBreaks) {   // Shift+Enter
            INPUT shiftDown = {}, shiftUp = {};
            shiftDown.type = shiftUp.type = INPUT_KEYBOARD;
            shiftDown.ki.wVk = shiftUp.ki.wVk = VK_SHIFT;
            shiftUp.ki.dwFlags = KEYEVENTF_KEYUP;
            down.ki.wVk = up.ki.wVk = VK_RETURN;
            up.ki.dwFlags = KEYEVENTF_KEYUP;
            batch.push_back(shiftDown);
            batch.push_back(down);
            batch.push_back(up);
            batch.push_back(shiftUp);
            if (!flush()) return false;
            continue;
        }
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
        if (batch.size() >= 40 && !flush()) return false;
    }
    return flush();
}

bool PressKeys(std::wstring_view keys, std::wstring& error) {
    std::wstring all(keys);
    for (auto& c : all) if (c == L',') c = L' ';

    std::vector<std::pair<UINT, UINT>> chords;
    std::vector<std::wstring> names;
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
        names.push_back(t);
        if (chords.size() > 12) break;
    }
    if (chords.empty()) {
        error = L"No keys given.";
        return false;
    }

    const KeysTarget target;
    for (size_t i = 0; i < chords.size(); ++i) {
        const auto [mods, vk] = chords[i];
        if (i > 0) Sleep(120);   // the app handles one chord before the next; after the last, the caller watches for the effect
        if (!target.StillInFront()) {
            error = L"Stopped: another app came to the front before “" + names[i] + L"” (" + std::to_wstring(i) + L" of " +
                    std::to_wstring(chords.size()) + L" keys pressed), so the rest wasn't pressed.";
            return false;
        }
        if (mods & Hotkey::kModCtrl) SendKeyEvent(VK_CONTROL, false);
        if (mods & Hotkey::kModAlt) SendKeyEvent(VK_MENU, false);
        if (mods & Hotkey::kModShift) SendKeyEvent(VK_SHIFT, false);
        SendKeyEvent(static_cast<WORD>(vk), false);
        SendKeyEvent(static_cast<WORD>(vk), true);
        if (mods & Hotkey::kModShift) SendKeyEvent(VK_SHIFT, true);
        if (mods & Hotkey::kModAlt) SendKeyEvent(VK_MENU, true);
        if (mods & Hotkey::kModCtrl) SendKeyEvent(VK_CONTROL, true);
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
