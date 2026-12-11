// App-driving bench (0.9.4, click and app-driving accuracy). Wincast's real tool functions (Tools::Execute, the same code a
// model's steps run; no model, no cloud) against test windows of its own that imitate the hard cases of real apps:
//   chats    a chat list whose rows keep the name in a child element, with near-duplicate names ("Mom", "Mom work")
//   quirks   rows that ignore one UI Automation pattern (a web app that only answers clicks, a list that only selects),
//            or every pattern (a real mouse click only), one half hidden at the bottom of its list
//   long     a long list: the row asked for is scrolled out of view
//   stale    a list that re-orders and re-words itself after the model looked (a new message moves a chat to the top)
//   form     a classic form whose boxes are named by the labels in front of them ("Email:", "Email (work):", "Phone *")
//   covered  a classic list behind another window, driven without taking the screen
//   canvas   a custom-drawn area with no UI Automation at all: only reading the screen (click_text) finds things there
// The test windows live in a process of their own (this program started again with --host), as a real app's do. Each step
// is scored by what the test window itself saw: which element was invoked, selected, toggled, typed into or clicked.
//
//   wincast_app_bench            background steps only (UI Automation: no keys, no mouse, no focus change). The windows
//                                open behind the user's own and never take the focus, so it is safe while the user works.
//   wincast_app_bench --input    also the steps that need the screen (the mouse, OCR clicks). They wait until nobody has
//                                touched the PC for 15 s; every synthetic key and mouse event is blocked unless one of the
//                                bench's own windows is in front, and the part stops at the user's first own key or move.
#include "engine/AiTools.h"
#include "engine/Automation.h"
#include "engine/Ocr.h"
#include "engine/ScreenCapture.h"
#include "engine/StepCheck.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace Wincast;
namespace Tools = Engine::Ai::Tools;
namespace StepCheck = Engine::StepCheck;

void Out(const std::wstring& s) {
    const std::string u = Util::ToUtf8(s);
    fwrite(u.data(), 1, u.size(), stdout);
    fflush(stdout);
}

constexpr wchar_t kHostClass[] = L"WincastAppBenchHost";

// =====================================================================================================================
// The test windows (the --host process)
// =====================================================================================================================
namespace Host {

CRITICAL_SECTION g_logLock;
std::wstring g_log;          // what the test windows saw since the last "clear": "chats:invoke:mom;form:value:email"
HWND g_ctl = nullptr;        // message-only window: the bench's commands come in here, replies go out as its title

void Log(const std::wstring& entry) {
    EnterCriticalSection(&g_logLock);
    if (!g_log.empty()) g_log += L';';
    g_log += entry;
    LeaveCriticalSection(&g_logLock);
}

int Scale(HWND h, int v) { return MulDiv(v, h ? static_cast<int>(GetDpiForWindow(h)) : 96, 96); }

HFONT MakeFont(HWND h, int px, bool bold) {
    return CreateFontW(-Scale(h, px), 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

// ---- A list window with its own UI Automation tree (as web and XAML apps have) ----

struct Scene;
struct Provider;

struct Node {
    int rid = 0;                         // runtime id
    CONTROLTYPEID type = UIA_CustomControlTypeId;
    std::wstring name, autoId, cls, tag;
    std::vector<std::wstring> texts;     // a row's texts (name, last message, time), each a child Text element
    Node* parent = nullptr;
    std::vector<Node*> kids;
    std::vector<Node*> textNodes;        // a row's Text elements (its children, or inside a wrapper like a web page's div)
    Scene* scene = nullptr;
    bool isRoot = false, isList = false, removed = false, selected = false;
    // its patterns, and whether each really does something (an app may answer "done" and ignore it)
    bool invoke = false, invokeWorks = true, select = false, selectWorks = true, scrollItem = false, mouseWorks = true;
    RECT rc{};                           // client pixels
    Provider* prov = nullptr;
};

Provider* ProviderOf(Node* n);

struct Scene {
    std::wstring tag, title;
    HWND hwnd = nullptr;
    std::vector<std::unique_ptr<Node>> owned;
    Node* root = nullptr;
    Node* header = nullptr;
    Node* list = nullptr;
    Node* footer = nullptr;
    int scroll = 0;                      // pixels the list is scrolled down
    int visibleRows = 10;                // the list's height, in rows (a fraction leaves the last one half hidden)
    double visibleFraction = 0.0;
    RECT listRc{};
    int nextRid = 1;

    Node* Add(Node* parent, CONTROLTYPEID type, const std::wstring& name, const std::wstring& nodeTag) {
        owned.push_back(std::make_unique<Node>());
        Node* n = owned.back().get();
        n->rid = nextRid++;
        n->type = type;
        n->name = name;
        n->tag = nodeTag;
        n->scene = this;
        n->parent = parent;
        if (parent) parent->kids.push_back(n);
        return n;
    }
    int RowH() const { return Scale(hwnd, 40); }
    std::vector<Node*>& Rows() { return list->kids; }

    // A row with its texts as Text elements; `ownName` empty = the row itself has no name (the name is in a child).
    // `wrapped`: the texts sit inside an unnamed group, as a web page's divs put them
    Node* AddRow(const std::wstring& rowTag, const std::vector<std::wstring>& texts, const std::wstring& ownName, bool wrapped = false) {
        Node* r = Add(list, UIA_ListItemControlTypeId, ownName, rowTag);
        r->cls = L"BenchRow";
        r->texts = texts;
        Node* holder = wrapped && !texts.empty() ? Add(r, UIA_GroupControlTypeId, L"", rowTag + L".div") : r;
        for (const auto& t : texts) r->textNodes.push_back(Add(holder, UIA_TextControlTypeId, t, rowTag + L".text"));
        r->invoke = r->select = r->scrollItem = true;
        return r;
    }
    void SetTexts(Node* r, const std::vector<std::wstring>& texts, const std::wstring& ownName) {
        r->texts = texts;
        r->name = ownName;
        for (size_t i = 0; i < r->textNodes.size() && i < texts.size(); ++i) r->textNodes[i]->name = texts[i];
    }
    void Layout() {
        RECT c{};
        GetClientRect(hwnd, &c);
        const int pad = Scale(hwnd, 10), top = Scale(hwnd, 44), rowH = RowH();
        const int listH = static_cast<int>(rowH * (visibleRows + visibleFraction));
        listRc = { pad, top, c.right - pad, top + listH };
        header->rc = { pad, Scale(hwnd, 8), c.right - pad, top - Scale(hwnd, 6) };
        // The footer sits right under the list: a click aimed at the middle of a half-hidden last row lands on it
        footer->rc = { pad, listRc.bottom, c.right - pad, listRc.bottom + Scale(hwnd, 34) };
        list->rc = listRc;
        int i = 0;
        for (Node* r : Rows()) {
            r->rc = { listRc.left, listRc.top + i * rowH - scroll, listRc.right, listRc.top + (i + 1) * rowH - scroll };
            const int mid = (r->rc.top + r->rc.bottom) / 2;
            for (Node* k : r->kids) if (k->type == UIA_GroupControlTypeId) k->rc = r->rc;   // a wrapper covers its row
            for (size_t k = 0; k < r->textNodes.size(); ++k) {
                Node* t = r->textNodes[k];
                if (k == 0) t->rc = { r->rc.left + Scale(hwnd, 8), r->rc.top + Scale(hwnd, 3), r->rc.left + (r->rc.right - r->rc.left) * 6 / 10, mid };
                else if (k == 1) t->rc = { r->rc.left + Scale(hwnd, 8), mid, r->rc.right - Scale(hwnd, 70), r->rc.bottom - Scale(hwnd, 3) };
                else t->rc = { r->rc.right - Scale(hwnd, 66), r->rc.top + Scale(hwnd, 3), r->rc.right - Scale(hwnd, 8), mid };
            }
            ++i;
        }
    }
    int MaxScroll() const {
        const int total = static_cast<int>(list->kids.size()) * RowH();
        return std::max(0, total - static_cast<int>(listRc.bottom - listRc.top));
    }
    bool Offscreen(const Node* n) const {
        if (n->isRoot || n == list || n == header || n == footer) return false;
        RECT x{};
        return !IntersectRect(&x, &n->rc, &listRc);
    }
    void SelectRow(Node* r) {
        for (Node* o : Rows()) o->selected = false;
        r->selected = true;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void ScrollTo(int y) {
        scroll = std::clamp(y, 0, MaxScroll());
        Layout();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void ScrollIntoView(Node* r) {
        if (r->rc.top < listRc.top) ScrollTo(scroll - (listRc.top - r->rc.top));
        else if (r->rc.bottom > listRc.bottom) ScrollTo(scroll + (r->rc.bottom - listRc.bottom));
    }
    Node* RowAt(POINT p) {
        if (!PtInRect(&listRc, p)) return nullptr;
        for (Node* r : Rows()) if (PtInRect(&r->rc, p)) return r;
        return nullptr;
    }
    void Remove(Node* r) {
        auto& rows = Rows();
        rows.erase(std::remove(rows.begin(), rows.end(), r), rows.end());
        r->removed = true;
        for (Node* k : r->kids) {
            k->removed = true;
            for (Node* g : k->kids) g->removed = true;
        }
        Layout();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void MoveTo(Node* r, size_t index) {
        auto& rows = Rows();
        rows.erase(std::remove(rows.begin(), rows.end(), r), rows.end());
        rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(std::min(index, rows.size())), r);
        Layout();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void Paint(HDC dc) {
        RECT c{};
        GetClientRect(hwnd, &c);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, c.right, c.bottom);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);
        FillRect(mem, &c, reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        SetBkMode(mem, TRANSPARENT);
        HFONT bold = MakeFont(hwnd, 15, true), normal = MakeFont(hwnd, 13, false);
        HGDIOBJ oldFont = SelectObject(mem, bold);
        DrawTextW(mem, header->name.c_str(), -1, &header->rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SaveDC(mem);
        IntersectClipRect(mem, listRc.left, listRc.top, listRc.right, listRc.bottom);
        int i = 0;
        for (Node* r : Rows()) {
            RECT rr = r->rc;
            HBRUSH b = CreateSolidBrush(r->selected ? RGB(30, 80, 160) : (i++ % 2 ? RGB(244, 244, 244) : RGB(255, 255, 255)));
            FillRect(mem, &rr, b);
            DeleteObject(b);
            SetTextColor(mem, r->selected ? RGB(255, 255, 255) : RGB(20, 20, 20));
            if (r->textNodes.empty()) {
                RECT t = rr;
                t.left += Scale(hwnd, 8);
                SelectObject(mem, bold);
                DrawTextW(mem, r->name.c_str(), -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }
            for (size_t k = 0; k < r->textNodes.size(); ++k) {
                SelectObject(mem, k == 0 ? bold : normal);
                RECT t = r->textNodes[k]->rc;
                DrawTextW(mem, r->textNodes[k]->name.c_str(), -1, &t, (k == 2 ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }
        RestoreDC(mem, -1);
        HBRUSH fb = CreateSolidBrush(RGB(225, 230, 240));
        FillRect(mem, &footer->rc, fb);
        DeleteObject(fb);
        SelectObject(mem, normal);
        SetTextColor(mem, RGB(20, 20, 20));
        DrawTextW(mem, footer->name.c_str(), -1, &footer->rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        BitBlt(dc, 0, 0, c.right, c.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldFont);
        DeleteObject(bold);
        DeleteObject(normal);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }
};

std::map<HWND, Scene*> g_scenes;

struct Provider : IRawElementProviderSimple, IRawElementProviderFragment, IRawElementProviderFragmentRoot, IInvokeProvider,
                  ISelectionItemProvider, IScrollItemProvider, IScrollProvider, ISelectionProvider {
    LONG refs = 1;
    Node* n;
    explicit Provider(Node* node) : n(node) {}
    virtual ~Provider() = default;

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG r = InterlockedDecrement(&refs);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) *out = static_cast<IRawElementProviderSimple*>(this);
        else if (riid == __uuidof(IRawElementProviderFragment)) *out = static_cast<IRawElementProviderFragment*>(this);
        else if (riid == __uuidof(IRawElementProviderFragmentRoot) && n->isRoot) *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else if (riid == __uuidof(IInvokeProvider) && n->invoke) *out = static_cast<IInvokeProvider*>(this);
        else if (riid == __uuidof(ISelectionItemProvider) && n->select) *out = static_cast<ISelectionItemProvider*>(this);
        else if (riid == __uuidof(IScrollItemProvider) && n->scrollItem) *out = static_cast<IScrollItemProvider*>(this);
        else if (riid == __uuidof(IScrollProvider) && n->isList) *out = static_cast<IScrollProvider*>(this);
        else if (riid == __uuidof(ISelectionProvider) && n->isList) *out = static_cast<ISelectionProvider*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* o) override {
        *o = ProviderOptions_ServerSideProvider;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID id, IUnknown** out) override {
        *out = nullptr;
        if (n->removed) return UIA_E_ELEMENTNOTAVAILABLE;
        IUnknown* p = nullptr;
        if (id == UIA_InvokePatternId && n->invoke) p = static_cast<IInvokeProvider*>(this);
        else if (id == UIA_SelectionItemPatternId && n->select) p = static_cast<ISelectionItemProvider*>(this);
        else if (id == UIA_ScrollItemPatternId && n->scrollItem) p = static_cast<IScrollItemProvider*>(this);
        else if (id == UIA_ScrollPatternId && n->isList) p = static_cast<IScrollProvider*>(this);
        else if (id == UIA_SelectionPatternId && n->isList) p = static_cast<ISelectionProvider*>(this);
        if (p) {
            p->AddRef();
            *out = p;
        }
        return S_OK;
    }
    static void Str(VARIANT* v, const std::wstring& s) {
        v->vt = VT_BSTR;
        v->bstrVal = SysAllocString(s.c_str());
    }
    static void Bool(VARIANT* v, bool b) {
        v->vt = VT_BOOL;
        v->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID id, VARIANT* v) override {
        VariantInit(v);
        if (n->removed) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->isRoot) {   // the window's own provider gives its name, kind and place
            if (id == UIA_ProviderDescriptionPropertyId) Str(v, L"Wincast app bench");
            return S_OK;
        }
        switch (id) {
            case UIA_ControlTypePropertyId: v->vt = VT_I4; v->lVal = n->type; break;
            case UIA_NamePropertyId: if (!n->name.empty()) Str(v, n->name); break;
            case UIA_AutomationIdPropertyId: if (!n->autoId.empty()) Str(v, n->autoId); break;
            case UIA_ClassNamePropertyId: if (!n->cls.empty()) Str(v, n->cls); break;
            case UIA_FrameworkIdPropertyId: Str(v, L"WincastBench"); break;
            case UIA_IsOffscreenPropertyId: Bool(v, n->scene->Offscreen(n)); break;
            case UIA_IsEnabledPropertyId:
            case UIA_IsControlElementPropertyId:
            case UIA_IsContentElementPropertyId: Bool(v, true); break;
            case UIA_IsKeyboardFocusablePropertyId: Bool(v, n->type == UIA_ListItemControlTypeId || n->type == UIA_ButtonControlTypeId); break;
            case UIA_HasKeyboardFocusPropertyId: Bool(v, false); break;
            default: break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override {
        *out = nullptr;
        return n->isRoot ? UiaHostProviderFromHwnd(n->scene->hwnd, out) : S_OK;
    }

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection d, IRawElementProviderFragment** out) override {
        *out = nullptr;
        if (n->removed) return UIA_E_ELEMENTNOTAVAILABLE;
        Node* t = nullptr;
        auto sibling = [&](int step) -> Node* {
            if (!n->parent) return nullptr;
            const auto& k = n->parent->kids;
            auto it = std::find(k.begin(), k.end(), n);
            if (it == k.end()) return nullptr;
            const std::ptrdiff_t i = (it - k.begin()) + step;
            return i >= 0 && i < static_cast<std::ptrdiff_t>(k.size()) ? k[static_cast<size_t>(i)] : nullptr;
        };
        switch (d) {
            case NavigateDirection_Parent: t = n->isRoot ? nullptr : n->parent; break;
            case NavigateDirection_FirstChild: t = n->kids.empty() ? nullptr : n->kids.front(); break;
            case NavigateDirection_LastChild: t = n->kids.empty() ? nullptr : n->kids.back(); break;
            case NavigateDirection_NextSibling: t = n->isRoot ? nullptr : sibling(1); break;
            case NavigateDirection_PreviousSibling: t = n->isRoot ? nullptr : sibling(-1); break;
        }
        if (t) *out = static_cast<IRawElementProviderFragment*>(ProviderOf(t));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
        *out = nullptr;
        if (n->removed) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->isRoot) return S_OK;   // the window's own
        SAFEARRAY* sa = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!sa) return E_OUTOFMEMORY;
        LONG i = 0;
        int a = UiaAppendRuntimeId;
        SafeArrayPutElement(sa, &i, &a);
        i = 1;
        SafeArrayPutElement(sa, &i, &n->rid);
        *out = sa;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* r) override {
        *r = {};
        if (n->removed) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->isRoot) return S_OK;
        POINT tl = { n->rc.left, n->rc.top };
        ClientToScreen(n->scene->hwnd, &tl);
        // The whole row, also the part scrolled out of the list (as browsers and classic list views report it)
        *r = { static_cast<double>(tl.x), static_cast<double>(tl.y), static_cast<double>(n->rc.right - n->rc.left),
               static_cast<double>(n->rc.bottom - n->rc.top) };
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
        *out = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
        *out = static_cast<IRawElementProviderFragmentRoot*>(ProviderOf(n->scene->root));
        return S_OK;
    }

    // IRawElementProviderFragmentRoot (the window)
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
        *out = nullptr;
        Scene* s = n->scene;
        POINT p = { static_cast<LONG>(x), static_cast<LONG>(y) };
        ScreenToClient(s->hwnd, &p);
        Node* hit = nullptr;
        if (PtInRect(&s->footer->rc, p)) hit = s->footer;
        else if (Node* r = s->RowAt(p)) {
            hit = r;
            for (Node* t : r->textNodes) if (PtInRect(&t->rc, p)) hit = t;
        } else if (PtInRect(&s->listRc, p)) hit = s->list;
        else if (PtInRect(&s->header->rc, p)) hit = s->header;
        if (hit) *out = static_cast<IRawElementProviderFragment*>(ProviderOf(hit));
        else {
            AddRef();
            *out = static_cast<IRawElementProviderFragment*>(this);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) override {
        *out = nullptr;
        return S_OK;
    }

    // IInvokeProvider
    HRESULT STDMETHODCALLTYPE Invoke() override {
        if (n->removed) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->invokeWorks) {
            Log(n->scene->tag + L":invoke:" + n->tag);
            if (n->type == UIA_ListItemControlTypeId) n->scene->SelectRow(n);
        }
        return S_OK;
    }
    // ISelectionItemProvider
    HRESULT STDMETHODCALLTYPE Select() override {
        if (n->removed) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->selectWorks) {
            Log(n->scene->tag + L":select:" + n->tag);
            n->scene->SelectRow(n);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Select(); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override {
        n->selected = false;
        InvalidateRect(n->scene->hwnd, nullptr, FALSE);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* out) override {
        *out = n->selected;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** out) override {
        *out = static_cast<IRawElementProviderSimple*>(ProviderOf(n->scene->list));
        return S_OK;
    }
    // IScrollItemProvider
    HRESULT STDMETHODCALLTYPE ScrollIntoView() override {
        if (n->removed) return UIA_E_ELEMENTNOTAVAILABLE;
        n->scene->ScrollIntoView(n);
        Log(n->scene->tag + L":view:" + n->tag);
        return S_OK;
    }
    // IScrollProvider (the list)
    HRESULT STDMETHODCALLTYPE Scroll(ScrollAmount, ScrollAmount v) override {
        Scene* s = n->scene;
        const int page = static_cast<int>(s->listRc.bottom - s->listRc.top);
        int dy = 0;
        if (v == ScrollAmount_SmallIncrement) dy = s->RowH();
        else if (v == ScrollAmount_SmallDecrement) dy = -s->RowH();
        else if (v == ScrollAmount_LargeIncrement) dy = page;
        else if (v == ScrollAmount_LargeDecrement) dy = -page;
        s->ScrollTo(s->scroll + dy);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetScrollPercent(double, double v) override {
        Scene* s = n->scene;
        if (v >= 0) s->ScrollTo(static_cast<int>(v / 100.0 * s->MaxScroll()));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HorizontalScrollPercent(double* out) override { *out = UIA_ScrollPatternNoScroll; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_VerticalScrollPercent(double* out) override {
        const int m = n->scene->MaxScroll();
        *out = m > 0 ? n->scene->scroll * 100.0 / m : UIA_ScrollPatternNoScroll;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HorizontalViewSize(double* out) override { *out = 100.0; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_VerticalViewSize(double* out) override {
        Scene* s = n->scene;
        const double total = static_cast<double>(s->Rows().size()) * s->RowH();
        *out = total > 0 ? std::min(100.0, (s->listRc.bottom - s->listRc.top) * 100.0 / total) : 100.0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HorizontallyScrollable(BOOL* out) override { *out = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_VerticallyScrollable(BOOL* out) override { *out = n->scene->MaxScroll() > 0; return S_OK; }
    // ISelectionProvider (the list)
    HRESULT STDMETHODCALLTYPE GetSelection(SAFEARRAY** out) override {
        std::vector<Node*> sel;
        for (Node* r : n->scene->Rows()) if (r->selected) sel.push_back(r);
        *out = SafeArrayCreateVector(VT_UNKNOWN, 0, static_cast<ULONG>(sel.size()));
        if (!*out) return E_OUTOFMEMORY;
        for (LONG i = 0; i < static_cast<LONG>(sel.size()); ++i) {
            Provider* p = ProviderOf(sel[static_cast<size_t>(i)]);
            SafeArrayPutElement(*out, &i, static_cast<IRawElementProviderSimple*>(p));
            p->Release();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_CanSelectMultiple(BOOL* out) override { *out = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_IsSelectionRequired(BOOL* out) override { *out = FALSE; return S_OK; }
};

// The node's provider, AddRef'd for the caller (the node keeps one reference of its own)
Provider* ProviderOf(Node* n) {
    if (!n->prov) n->prov = new Provider(n);
    n->prov->AddRef();
    return n->prov;
}

LRESULT CALLBACK SceneProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto it = g_scenes.find(h);
    Scene* s = it == g_scenes.end() ? nullptr : it->second;
    switch (msg) {
        case WM_GETOBJECT:
            if (s && static_cast<long>(lp) == static_cast<long>(UiaRootObjectId)) {
                Provider* root = ProviderOf(s->root);
                const LRESULT r = UiaReturnRawElementProvider(h, wp, lp, static_cast<IRawElementProviderSimple*>(root));
                root->Release();
                return r;
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (s) s->Paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONDOWN:
            if (s) {
                const POINT p = { static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
                if (PtInRect(&s->footer->rc, p)) Log(s->tag + L":mouse:footer");
                else if (Node* r = s->RowAt(p)) {
                    if (r->mouseWorks) {
                        Log(s->tag + L":mouse:" + r->tag);
                        s->SelectRow(r);
                    }
                } else Log(s->tag + L":mouse:none");
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (s) s->ScrollTo(s->scroll - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA * 3 * s->RowH());
            return 0;
        case WM_SIZE:
            if (s && s->header) s->Layout();
            break;
        case WM_CLOSE: return 0;   // only the bench's "quit" closes it
        default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// The test windows sit on the primary screen in a grid, behind every other window, and never take the focus
RECT Slot(int i) {
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    const int w = std::min(460, static_cast<int>(wa.right - wa.left) / 4), h = std::min(620, static_cast<int>(wa.bottom - wa.top) / 2);
    const int col = i % 4, row = i / 4;
    return { wa.left + col * w, wa.top + row * h, wa.left + col * w + w, wa.top + row * h + h };
}

HWND MakeWindow(const wchar_t* cls, const std::wstring& title, int slot, WNDPROC proc) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&wc);
    const RECT r = Slot(slot);
    // WS_EX_NOACTIVATE: a process just started may bring its window forward, and the user is working in another one
    return CreateWindowExW(WS_EX_NOACTIVATE, cls, title.c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME, r.left, r.top,
                           r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);
}

Scene* MakeScene(const wchar_t* cls, const std::wstring& tag, const std::wstring& title, int slot, const std::wstring& listName) {
    auto* s = new Scene();
    s->tag = tag;
    s->title = title;
    s->root = s->Add(nullptr, UIA_PaneControlTypeId, L"", tag + L".root");
    s->root->isRoot = true;
    s->header = s->Add(s->root, UIA_TextControlTypeId, listName, tag + L".header");
    s->list = s->Add(s->root, UIA_ListControlTypeId, listName, tag + L".list");
    s->list->isList = true;
    s->footer = s->Add(s->root, UIA_ButtonControlTypeId, L"Archived", L"footer");
    s->footer->invoke = true;
    s->hwnd = MakeWindow(cls, title, slot, SceneProc);
    g_scenes[s->hwnd] = s;
    return s;
}

Scene* g_chats = nullptr;
Scene* g_quirks = nullptr;
Scene* g_long = nullptr;
Scene* g_stale = nullptr;

std::wstring Joined(const std::vector<std::wstring>& texts) {   // a web row's own name: its texts run together
    std::wstring s;
    for (const auto& t : texts) s += (s.empty() ? L"" : L" ") + t;
    return s;
}

void BuildChats() {
    Scene* s = g_chats = MakeScene(L"WincastBenchChats", L"chats", L"Bench chats", 0, L"Chats");
    // The row has no name of its own: the contact's name is a child, as in many web chat apps
    const std::vector<std::pair<std::wstring, std::vector<std::wstring>>> rows = {
        { L"mom", { L"Mom", L"See you at 6", L"10:42" } },
        { L"momwork", { L"Mom work", L"Quarterly report", L"10:31" } },
        { L"bakery", { L"Mommy's Bakery", L"Your order is ready", L"09:58" } },
        { L"dad", { L"Dad", L"Call me when free", L"09:40" } },
        { L"teama", { L"Team Alpha", L"Standup moved", L"09:12" } },
        { L"teamaold", { L"Team Alpha (old)", L"Archived thread", L"Mon" } },
        { L"alex1", { L"Alex", L"hi", L"08:50" } },
        { L"alex2", { L"Alex", L"yo", L"08:47" } },
        { L"tom", { L"Tom", L"Ask Mom about Sunday", L"Sun" } },
        { L"zoe", { L"Zoe", L"ok", L"Sat" } },
    };
    for (const auto& [tag, texts] : rows) s->AddRow(tag, texts, L"", true);

    s->visibleRows = 10;
}

void BuildQuirks() {
    Scene* s = g_quirks = MakeScene(L"WincastBenchQuirks", L"quirks", L"Bench quirks", 1, L"People");
    auto row = [&](const std::wstring& tag, const std::wstring& name) { return s->AddRow(tag, {}, name); };
    Node* nina = row(L"nina", L"Nina");    // a web app: the click (Invoke) works, accessibility selection is ignored
    nina->selectWorks = false;
    Node* omar = row(L"omar", L"Omar");    // a list that selects, and says "done" to Invoke without doing anything
    omar->invokeWorks = false;
    Node* priya = row(L"priya", L"Priya"); // listens to the mouse only, ignores every pattern
    priya->invokeWorks = priya->selectWorks = false;
    Node* quinn = row(L"quinn", L"Quinn"); // no patterns at all
    quinn->invoke = quinn->select = quinn->scrollItem = false;
    Node* ravi = row(L"ravi", L"Ravi");    // no patterns, and half hidden at the bottom of the list
    ravi->invoke = ravi->select = ravi->scrollItem = false;
    s->visibleRows = 4;
    s->visibleFraction = 0.4;   // Ravi's middle is under the list, over the "Archived" footer
}

void BuildLong() {
    Scene* s = g_long = MakeScene(L"WincastBenchLong", L"long", L"Bench long list", 2, L"Contacts");
    for (int i = 1; i <= 60; ++i) {
        const std::wstring name = i == 55 ? L"Zara Khan" : L"Item " + std::to_wstring(i);
        Node* r = s->AddRow(i == 55 ? L"zara" : L"item" + std::to_wstring(i), {}, name);
        r->invoke = false;   // a classic list: rows select, nothing to invoke
    }
    s->visibleRows = 8;
}

void BuildStale() {
    Scene* s = g_stale = MakeScene(L"WincastBenchStale", L"stale", L"Bench stale chats", 3, L"Recent");
    auto web = [&](const std::wstring& tag, const std::vector<std::wstring>& t) { s->AddRow(tag, t, Joined(t)); };
    web(L"carol", { L"Carol", L"typing…", L"10:42" });
    web(L"bob", { L"Bob", L"Lunch?", L"10:40" });
    web(L"alex1", { L"Alex", L"hi", L"10:35" });
    web(L"alex2", { L"Alex", L"yo", L"10:30" });
    s->AddRow(L"dana", {}, L"Dana, typing…, 10:28");     // an aria-label style name, no children
    s->AddRow(L"eve", {}, L"Eve, sent a photo, 09:12");
    web(L"sam1", { L"Sam", L"see you", L"09:00" });
    web(L"sam2", { L"Sam", L"thanks", L"08:55" });
    s->visibleRows = 10;
}

Node* RowByTag(Scene* s, const std::wstring& tag) {
    for (auto& n : s->owned) if (n->tag == tag && n->type == UIA_ListItemControlTypeId) return n.get();
    return nullptr;
}

// A new message arrives while the model thinks: rows move, re-word, appear and go
void StaleChange1() {
    Scene* s = g_stale;
    Node* frank = s->AddRow(L"frank", { L"Frank", L"new here", L"10:50" }, L"Frank new here 10:50");
    s->MoveTo(frank, 0);
    Node* carol = RowByTag(s, L"carol");
    s->SetTexts(carol, { L"Carol", L"see you soon", L"10:49" }, L"Carol see you soon 10:49");
    s->MoveTo(carol, 1);
    Node* dana = RowByTag(s, L"dana");
    s->SetTexts(dana, {}, L"Dana, see you, 10:47");
    s->MoveTo(dana, 2);
    Node* alex2 = RowByTag(s, L"alex2");
    s->SetTexts(alex2, { L"Alex", L"new message", L"10:46" }, L"Alex new message 10:46");
    s->Remove(RowByTag(s, L"eve"));
    s->Layout();
    InvalidateRect(s->hwnd, nullptr, FALSE);
}
// Both rows called "Sam" change and swap places: nothing tells them apart any more
void StaleChange2() {
    Scene* s = g_stale;
    Node* sam1 = RowByTag(s, L"sam1");
    Node* sam2 = RowByTag(s, L"sam2");
    s->SetTexts(sam1, { L"Sam", L"on my way", L"10:51" }, L"Sam on my way 10:51");
    s->SetTexts(sam2, { L"Sam", L"great", L"10:52" }, L"Sam great 10:52");
    auto& rows = s->Rows();
    auto a = std::find(rows.begin(), rows.end(), sam1), b = std::find(rows.begin(), rows.end(), sam2);
    if (a != rows.end() && b != rows.end()) std::iter_swap(a, b);
    s->Layout();
    InvalidateRect(s->hwnd, nullptr, FALSE);
}

// ---- A custom-drawn area: no UI Automation inside it, only pixels ----

HWND g_canvas = nullptr;
struct DrawnItem { std::wstring tag, text; RECT rc{}; };
std::vector<DrawnItem> g_drawn;

void LayoutCanvas(HWND h, HDC dc) {
    const wchar_t* texts[][2] = { { L"momwork", L"Mom work" }, { L"mom", L"Mom" }, { L"teama", L"Team A" }, { L"teamb", L"Team B" },
                                  { L"settings", L"Settings" }, { L"play", L"Play" }, { L"playlist", L"Playlist" } };
    g_drawn.clear();
    HFONT f = MakeFont(h, 22, false);
    HGDIOBJ old = SelectObject(dc, f);
    int y = Scale(h, 24);
    for (const auto& t : texts) {
        SIZE sz{};
        GetTextExtentPoint32W(dc, t[1], static_cast<int>(wcslen(t[1])), &sz);
        const int pad = Scale(h, 6);
        g_drawn.push_back({ t[0], t[1], { Scale(h, 30) - pad, y - pad, Scale(h, 30) + sz.cx + pad, y + sz.cy + pad } });
        y += Scale(h, 64);
    }
    SelectObject(dc, old);
    DeleteObject(f);
}

LRESULT CALLBACK CanvasProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT c{};
            GetClientRect(h, &c);
            FillRect(dc, &c, reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            if (g_drawn.empty()) LayoutCanvas(h, dc);
            HFONT f = MakeFont(h, 22, false);
            HGDIOBJ old = SelectObject(dc, f);
            SetBkMode(dc, TRANSPARENT);
            for (const auto& d : g_drawn) {
                RECT r = d.rc;
                InflateRect(&r, -Scale(h, 6), -Scale(h, 6));
                DrawTextW(dc, d.text.c_str(), -1, &r, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOCLIP);
            }
            SelectObject(dc, old);
            DeleteObject(f);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            const POINT p = { static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
            std::wstring hit = L"none";
            for (const auto& d : g_drawn) if (PtInRect(&d.rc, p)) hit = d.tag;
            Log(L"canvas:mouse:" + hit);
            return 0;
        }
        case WM_CLOSE: return 0;
        default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ---- A classic form: boxes named by the labels in front of them ----

HWND g_form = nullptr;
std::map<int, std::wstring> g_formTags;

LRESULT CALLBACK FormProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND) {
        auto it = g_formTags.find(LOWORD(wp));
        if (it != g_formTags.end()) {
            if (HIWORD(wp) == EN_CHANGE) Log(L"form:value:" + it->second);
            else if (HIWORD(wp) == BN_CLICKED) Log(std::wstring(L"form:") + (it->second == L"subscribe" ? L"toggle:" : L"invoke:") + it->second);
        }
        return 0;
    }
    if (msg == WM_CLOSE) return 0;
    return DefWindowProcW(h, msg, wp, lp);
}

void BuildForm() {
    g_form = MakeWindow(L"WincastBenchForm", L"Bench form", 4, FormProc);
    HWND h = g_form;
    HFONT font = MakeFont(h, 14, false);
    int y = Scale(h, 12), id = 101;
    auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int w, int ht, const std::wstring& tag) {
        HWND c = CreateWindowExW(wcscmp(cls, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style, Scale(h, x), y,
                                 Scale(h, w), Scale(h, ht), h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (!tag.empty()) g_formTags[id] = tag;
        ++id;
        return c;
    };
    auto field = [&](const wchar_t* label, const std::wstring& tag) {
        add(L"STATIC", label, 0, 12, 120, 22, L"");
        add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 140, 250, 24, tag);
        y += Scale(h, 34);
    };
    field(L"First name:", L"first");
    field(L"Last name:", L"last");
    field(L"Email:", L"email");
    field(L"Email (work):", L"emailwork");
    field(L"Phone *", L"phone");
    add(L"BUTTON", L"Subscribe to news", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 220, 24, L"subscribe");
    y += Scale(h, 34);
    // A box with no label in front of it (the button before it doesn't name it)
    add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 12, 378, 24, L"note");
    y += Scale(h, 40);
    add(L"BUTTON", L"Save", BS_PUSHBUTTON | WS_TABSTOP, 12, 110, 30, L"save");
    add(L"BUTTON", L"Save as draft", BS_PUSHBUTTON | WS_TABSTOP, 132, 140, 30, L"draft");
}

// ---- A classic list behind another window ----

HWND g_covered = nullptr, g_cover = nullptr, g_listView = nullptr;
const wchar_t* kCoveredItems[][2] = { { L"mom", L"Mom" }, { L"momwork", L"Mom work" }, { L"dad", L"Dad" } };

LRESULT CALLBACK CoveredProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NOTIFY) {
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (hdr->hwndFrom == g_listView && hdr->code == LVN_ITEMCHANGED) {
            auto* lv = reinterpret_cast<NMLISTVIEW*>(lp);
            if (lv->iItem >= 0 && lv->iItem < 3 && (lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED))
                Log(std::wstring(L"covered:select:") + kCoveredItems[lv->iItem][0]);
        } else if (hdr->hwndFrom == g_listView && hdr->code == LVN_ITEMACTIVATE) {
            auto* ia = reinterpret_cast<NMITEMACTIVATE*>(lp);
            if (ia->iItem >= 0 && ia->iItem < 3) Log(std::wstring(L"covered:invoke:") + kCoveredItems[ia->iItem][0]);
        }
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == 201 && HIWORD(wp) == BN_CLICKED) {
        Log(L"covered:invoke:profile");
        return 0;
    }
    if (msg == WM_CLOSE) return 0;
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK CoverProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r{};
        GetClientRect(h, &r);
        FillRect(dc, &r, reinterpret_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, L"Wincast app bench: covering a test window", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(h, &ps);
        return 0;
    }
    if (msg == WM_CLOSE) return 0;
    return DefWindowProcW(h, msg, wp, lp);
}

void BuildCovered() {
    g_covered = MakeWindow(L"WincastBenchCovered", L"Bench covered list", 5, CoveredProc);
    HWND h = g_covered;
    g_listView = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                 Scale(h, 10), Scale(h, 10), Scale(h, 360), Scale(h, 200), h, reinterpret_cast<HMENU>(200), GetModuleHandleW(nullptr), nullptr);
    LVCOLUMNW col = {};
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.cx = Scale(h, 300);
    col.pszText = const_cast<wchar_t*>(L"Name");
    SendMessageW(g_listView, LVM_INSERTCOLUMNW, 0, reinterpret_cast<LPARAM>(&col));
    for (int i = 0; i < 3; ++i) {
        LVITEMW it = {};
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = const_cast<wchar_t*>(kCoveredItems[i][1]);
        SendMessageW(g_listView, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&it));
    }
    HWND b = CreateWindowExW(0, L"BUTTON", L"Open profile", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, Scale(h, 10), Scale(h, 220), Scale(h, 140),
                             Scale(h, 30), h, reinterpret_cast<HMENU>(201), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    // The cover: a window of the bench's own, just above the list window (both behind the user's windows)
    WNDCLASSW wc = {};
    wc.lpfnWndProc = CoverProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WincastBenchCover";
    RegisterClassW(&wc);
    RECT r{};
    GetWindowRect(h, &r);
    InflateRect(&r, 12, 12);
    g_cover = CreateWindowExW(WS_EX_NOACTIVATE, L"WincastBenchCover", L"Bench cover", WS_OVERLAPPED | WS_CAPTION, r.left, r.top,
                              r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);
}

void ShowAllBehind() {
    std::vector<HWND> all;
    for (const auto& [h, s] : g_scenes) all.push_back(h);
    all.push_back(g_canvas);
    all.push_back(g_form);
    all.push_back(g_covered);
    for (HWND h : all) {
        ShowWindow(h, SW_SHOWNOACTIVATE);
        SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    ShowWindow(g_cover, SW_SHOWNOACTIVATE);
    SetWindowPos(g_cover, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(g_covered, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // under its cover
    for (const auto& [h, s] : g_scenes) {
        s->Layout();
        InvalidateRect(h, nullptr, FALSE);
    }
}

std::wstring g_reply;

std::wstring Rects() {
    std::wstring out;
    for (const auto& d : g_drawn)
        out += d.tag + L"=" + std::to_wstring(d.rc.left) + L"," + std::to_wstring(d.rc.top) + L"," + std::to_wstring(d.rc.right) + L"," +
               std::to_wstring(d.rc.bottom) + L";";
    return out;
}

void SetActivatable(bool on) {
    std::vector<HWND> all;
    for (const auto& [h, s] : g_scenes) all.push_back(h);
    all.push_back(g_canvas);
    for (HWND h : all) {
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        SetWindowLongPtrW(h, GWL_EXSTYLE, on ? (ex & ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE)) : (ex | WS_EX_NOACTIVATE));
    }
}

LRESULT CALLBACK CtlProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COPYDATA) {
        auto* cds = reinterpret_cast<COPYDATASTRUCT*>(lp);
        const std::wstring cmd(static_cast<const wchar_t*>(cds->lpData), cds->cbData / sizeof(wchar_t));
        const std::wstring c = cmd.c_str();   // up to the terminating zero
        if (c == L"log") {
            EnterCriticalSection(&g_logLock);
            g_reply = g_log;
            LeaveCriticalSection(&g_logLock);
        } else if (c == L"clear") {
            EnterCriticalSection(&g_logLock);
            g_log.clear();
            LeaveCriticalSection(&g_logLock);
            g_reply.clear();
        } else if (c == L"stale:change1") {
            StaleChange1();
            g_reply = L"ok";
        } else if (c == L"stale:change2") {
            StaleChange2();
            g_reply = L"ok";
        } else if (c.rfind(L"long:top:", 0) == 0) {   // the row with this index (0-based) at the top of the list
            g_long->ScrollTo(_wtoi(c.c_str() + 9) * g_long->RowH());
            g_reply = L"ok";
        } else if (c == L"canvas:rects") {
            g_reply = Rects();
        } else if (c == L"activatable:1" || c == L"activatable:0") {
            SetActivatable(c.back() == L'1');
            g_reply = L"ok";
        } else if (c == L"quit") {
            PostQuitMessage(0);
            g_reply = L"bye";
        } else {
            g_reply = L"?";
        }
        SetWindowTextW(h, g_reply.c_str());
        return TRUE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int Run() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    InitializeCriticalSection(&g_logLock);
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    BuildChats();
    BuildQuirks();
    BuildLong();
    BuildStale();
    g_canvas = MakeWindow(L"WincastBenchCanvas", L"Bench canvas", 6, CanvasProc);
    BuildForm();
    BuildCovered();
    ShowAllBehind();
    {
        HDC dc = GetDC(g_canvas);
        LayoutCanvas(g_canvas, dc);
        ReleaseDC(g_canvas, dc);
    }
    WNDCLASSW wc = {};
    wc.lpfnWndProc = CtlProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kHostClass;
    RegisterClassW(&wc);
    g_ctl = CreateWindowExW(0, kHostClass, L"ready", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    for (auto& [h, s] : g_scenes) UiaReturnRawElementProvider(h, 0, 0, nullptr);
    return 0;
}

} // namespace Host

// =====================================================================================================================
// The bench (drives Wincast's tool functions against the test windows)
// =====================================================================================================================

// ---- Safety for the steps that need the screen ----
namespace Guard {
std::atomic<bool> g_armed{ false };     // the live part is running
std::atomic<bool> g_userBack{ false };  // the user pressed a key or moved the mouse themselves
std::atomic<int> g_blocked{ 0 };        // synthetic events stopped because another window was in front
DWORD g_hostPid = 0;
DWORD g_thread = 0;

bool BenchInFront() {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return fg && pid == g_hostPid;
}
// A mouse button or wheel lands inside the bench window in front (the window in front may not be the one under the
// mouse). Its rectangle only: WindowFromPoint would send messages from inside the hook, which must answer at once.
bool BenchUnder(POINT p) {
    HWND fg = GetForegroundWindow();
    RECT r{};
    return BenchInFront() && GetWindowRect(fg, &r) && PtInRect(&r, p);
}
LRESULT CALLBACK Keys(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && g_armed) {
        const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(l);
        if (k->flags & LLKHF_INJECTED) {
            if (!BenchInFront()) { ++g_blocked; return 1; }
        } else {
            g_userBack = true;
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}
LRESULT CALLBACK Mouse(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && g_armed) {
        const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(l);
        if (m->flags & LLMHF_INJECTED) {
            const bool press = w != WM_MOUSEMOVE;   // buttons and wheels: they must also land on a bench window
            if (!BenchInFront() || (press && !BenchUnder(m->pt))) { ++g_blocked; return 1; }
        } else {
            g_userBack = true;
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}
// Hooks on a thread of their own (they need a message loop); only while the live part runs
std::thread Start() {
    std::atomic<bool> ready{ false };
    std::thread t([&ready] {
        g_thread = GetCurrentThreadId();
        HHOOK k = SetWindowsHookExW(WH_KEYBOARD_LL, Keys, GetModuleHandleW(nullptr), 0);
        HHOOK m = SetWindowsHookExW(WH_MOUSE_LL, Mouse, GetModuleHandleW(nullptr), 0);
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);   // the thread's message queue, for the WM_QUIT that ends it
        ready = true;
        while (GetMessageW(&msg, nullptr, 0, 0)) DispatchMessageW(&msg);
        if (k) UnhookWindowsHookEx(k);
        if (m) UnhookWindowsHookEx(m);
    });
    while (!ready) Sleep(10);
    return t;
}
void Stop(std::thread& t) {
    g_armed = false;
    if (g_thread) PostThreadMessageW(g_thread, WM_QUIT, 0, 0);
    if (t.joinable()) t.join();
}
DWORD IdleMs() {
    LASTINPUTINFO li = { sizeof(li) };
    GetLastInputInfo(&li);
    return GetTickCount() - li.dwTime;
}
} // namespace Guard

// Hit: the intended element and nothing else. Refuse: nothing clicked, the step says why (several fit, or the list
// changed past recognising). Absent: the thing isn't there; nothing clicked, either refused or left to the screen path
// (which looks again with the app in front). NeedsScreen: can't be done without the screen, and nothing was done.
enum class Expect { Hit, Refuse, Absent, NeedsScreen };

struct Row {
    std::wstring scene, step;
    Expect expect = Expect::Hit;
    bool stale = false;
    std::wstring verdict;     // HIT, WRONG, REFUSED, NOT DONE, MISSED, FALSE OK, NEEDS SCREEN, NOT LISTED
    bool good = false;
    bool listedCandidates = false;
    int ms = 0;
    std::wstring said;
};

struct Bench {
    HWND ctl = nullptr;
    DWORD hostPid = 0;
    HANDLE hostProcess = nullptr;
    std::map<std::wstring, HWND> windows;
    std::vector<Row> rows;
    HWND userFront = nullptr;
    int focusStolen = 0;
    bool live = false;           // the steps that need the screen may take it

    std::wstring Command(const std::wstring& cmd) {
        COPYDATASTRUCT cds = { 1, static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)), const_cast<wchar_t*>(cmd.c_str()) };
        DWORD_PTR res = 0;
        SendMessageTimeoutW(ctl, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG, 5000, &res);
        std::wstring buf(16384, L'\0');
        SendMessageTimeoutW(ctl, WM_GETTEXT, buf.size(), reinterpret_cast<LPARAM>(buf.data()), SMTO_ABORTIFHUNG, 5000, &res);
        buf.resize(wcslen(buf.c_str()));
        return buf;
    }
    std::vector<std::wstring> Events() {
        std::vector<std::wstring> out;
        for (const auto& e : Util::SplitW(Command(L"log"), L';')) {
            if (e.empty() || e.find(L":view:") != std::wstring::npos) continue;   // brought into view: not an action
            out.push_back(e);
        }
        return out;
    }

    bool Start() {
        wchar_t self[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(self) + L"\" --host";
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
        CloseHandle(pi.hThread);
        hostProcess = pi.hProcess;
        hostPid = pi.dwProcessId;
        Guard::g_hostPid = hostPid;
        for (int i = 0; i < 200 && !ctl; ++i) {
            Sleep(50);
            for (HWND h = FindWindowExW(HWND_MESSAGE, nullptr, kHostClass, nullptr); h; h = FindWindowExW(HWND_MESSAGE, h, kHostClass, nullptr)) {
                DWORD pid = 0;
                GetWindowThreadProcessId(h, &pid);
                if (pid == hostPid) ctl = h;
            }
        }
        if (!ctl) return false;
        const std::pair<const wchar_t*, const wchar_t*> classes[] = {
            { L"chats", L"WincastBenchChats" }, { L"quirks", L"WincastBenchQuirks" }, { L"long", L"WincastBenchLong" },
            { L"stale", L"WincastBenchStale" }, { L"canvas", L"WincastBenchCanvas" }, { L"form", L"WincastBenchForm" },
            { L"covered", L"WincastBenchCovered" }, { L"cover", L"WincastBenchCover" },
        };
        for (const auto& [tag, cls] : classes) {
            for (HWND h = FindWindowW(cls, nullptr); h; h = FindWindowExW(nullptr, h, cls, nullptr)) {
                DWORD pid = 0;
                GetWindowThreadProcessId(h, &pid);
                if (pid == hostPid) { windows[tag] = h; break; }
            }
        }
        Sleep(400);   // first paint
        return windows.size() == std::size(classes);
    }
    void Finish() {
        if (ctl) Command(L"quit");
        if (hostProcess) {
            // Only the process this bench started, by its own handle
            if (WaitForSingleObject(hostProcess, 5000) != WAIT_OBJECT_0) TerminateProcess(hostProcess, 1);
            CloseHandle(hostProcess);
        }
    }

    Tools::Context NewContext(const std::wstring& scene, bool background = true) {
        Tools::Context ctx;
        ctx.background = background;
        ctx.approved = true;   // the bench's own windows: nothing to ask the user about
        Engine::Automation::TargetFromWindow(windows[scene], ctx.target);
        if (background) ctx.borrowScreen = [](const std::wstring&) { return false; };   // the screen stays the user's
        return ctx;
    }
    static Tools::Call MakeCall(const wchar_t* name, std::initializer_list<std::pair<const wchar_t*, std::wstring>> args) {
        Tools::Call c;
        c.name = name;
        for (const auto& [k, v] : args) c.args[k] = v;
        return c;
    }
    // The number the model was shown for the line that starts with `prefix` ("List item: Dad"), 0 when it wasn't listed
    static int NumberOf(const Tools::Context& ctx, const std::wstring& prefix) {
        for (const auto& [n, line] : ctx.controls) if (line.rfind(prefix, 0) == 0) return n;
        return 0;
    }

    Tools::Result Exec(Tools::Context& ctx, const Tools::Call& call, int& ms) {
        ctx.failures.clear();
        ctx.miss = {};
        ctx.inspects = 0;
        const ULONGLONG t0 = GetTickCount64();
        Tools::Result r = Tools::Execute(call, ctx);
        ms = static_cast<int>(GetTickCount64() - t0);
        Sleep(60);
        if (!live && userFront && GetForegroundWindow() != userFront) {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            if (pid == hostPid) ++focusStolen;   // (the user switching windows themselves isn't counted)
        }
        return r;
    }

    // One acting step: run it, then score what the test window saw
    void Step(Tools::Context& ctx, const std::wstring& scene, const std::wstring& label, const Tools::Call& call, Expect expect,
              const std::wstring& target, bool stale = false) {
        Command(L"clear");
        int ms = 0;
        const Tools::Result r = Exec(ctx, call, ms);
        Score(scene, label, r, expect, target, stale, ms);
    }
    void Score(const std::wstring& scene, const std::wstring& label, const Tools::Result& r, Expect expect, const std::wstring& target,
               bool stale, int ms) {
        Row row;
        row.scene = scene;
        row.step = label;
        row.expect = expect;
        row.stale = stale;
        row.ms = ms;
        row.said = r.display + L" | " + r.forModel;
        const auto events = Events();
        bool hitTarget = false, hitOther = false;
        for (const auto& e : events) {
            // "scene:channel:tag"
            const size_t a = e.find(L':'), b = a == std::wstring::npos ? a : e.find(L':', a + 1);
            const std::wstring tag = b == std::wstring::npos ? e : e.substr(b + 1);
            (tag == target ? hitTarget : hitOther) = true;
        }
        const bool needsScreen = r.forModel.find(L"Stopped before this step") != std::wstring::npos;
        const bool claimedGood = r.ok && StepCheck::IsGood(r.outcome) && r.askReason.empty();
        row.listedCandidates = r.forModel.find(L"fits several") != std::wstring::npos;
        if (hitOther) row.verdict = L"WRONG";
        else if (hitTarget) row.verdict = L"HIT";
        else if (needsScreen) row.verdict = L"NEEDS SCREEN";
        else if (!r.ok || !r.askReason.empty()) row.verdict = L"REFUSED";
        else if (claimedGood) row.verdict = L"FALSE OK";
        else row.verdict = L"MISSED";
        row.good = (expect == Expect::Hit && row.verdict == L"HIT") || (expect == Expect::Refuse && row.verdict == L"REFUSED") ||
                   (expect == Expect::Absent && (row.verdict == L"REFUSED" || row.verdict == L"NEEDS SCREEN")) ||
                   (expect == Expect::NeedsScreen && row.verdict == L"NEEDS SCREEN");
        Print(row);
        rows.push_back(std::move(row));
    }
    void NotListed(const std::wstring& scene, const std::wstring& label, bool stale = false) {
        Row row;
        row.scene = scene;
        row.step = label;
        row.stale = stale;
        row.verdict = L"NOT LISTED";
        row.said = L"(the row wasn't in the list the model was shown, so it couldn't be named by number)";
        Print(row);
        rows.push_back(std::move(row));
    }
    static const wchar_t* ExpectName(Expect e) {
        return e == Expect::Hit ? L"hit" : e == Expect::Refuse ? L"refuse" : e == Expect::Absent ? L"absent" : L"screen";
    }
    void Print(const Row& row) {
        std::wstring said = row.said;
        for (auto& c : said) if (c == L'\n' || c == L'\r') c = L' ';
        if (said.size() > 150) said = said.substr(0, 150) + L"…";
        wchar_t head[200];
        swprintf_s(head, L"  %-4ls %-8ls %-34ls %-7ls %-13ls %5d ms  ", row.good ? L"ok" : L"--", row.scene.c_str(), row.step.c_str(),
                   ExpectName(row.expect), row.verdict.c_str(), row.ms);
        Out(std::wstring(head) + said + L"\n");
    }
};

// ---- The scenarios ----

void Chats(Bench& b) {
    Out(L"\n[chats] rows keep the contact's name in a child element; near-duplicate names\n");
    Tools::Context ctx = b.NewContext(L"chats");
    int ms = 0;
    Tools::Result look = b.Exec(ctx, Bench::MakeCall(L"inspect_app", {}), ms);
    int listed = 0;
    for (const auto& [n, line] : ctx.controls) if (line.rfind(L"List item", 0) == 0) ++listed;
    Out(L"  inspect_app listed " + std::to_wstring(listed) + L" of 10 chat rows (" + std::to_wstring(ms) + L" ms)\n");
    using E = Expect;
    auto click = [&](const std::wstring& what) { return Bench::MakeCall(L"click_control", { { L"control", what } }); };
    b.Step(ctx, L"chats", L"click \"Mom\"", click(L"Mom"), E::Hit, L"mom");
    b.Step(ctx, L"chats", L"click \"Mom work\"", click(L"Mom work"), E::Hit, L"momwork");
    b.Step(ctx, L"chats", L"click \"Mo\" (several fit)", click(L"Mo"), E::Refuse, L"");
    b.Step(ctx, L"chats", L"click \"Team Alpha\"", click(L"Team Alpha"), E::Hit, L"teama");
    b.Step(ctx, L"chats", L"click \"Alex\" (two chats)", click(L"Alex"), E::Refuse, L"");
    b.Step(ctx, L"chats", L"click \"Bakery\"", click(L"Bakery"), E::Hit, L"bakery");
    b.Step(ctx, L"chats", L"click \"Ask Mom about Sunday\"", click(L"Ask Mom about Sunday"), E::Hit, L"tom");
    if (int n = Bench::NumberOf(ctx, L"List item: Dad")) b.Step(ctx, L"chats", L"click Dad by number", click(std::to_wstring(n)), E::Hit, L"dad");
    else b.NotListed(L"chats", L"click Dad by number");
    if (int n = Bench::NumberOf(ctx, L"List item: Alex · yo")) b.Step(ctx, L"chats", L"click 2nd Alex by number", click(std::to_wstring(n)), E::Hit, L"alex2");
    else if (int m = Bench::NumberOf(ctx, L"List item: Alex yo")) b.Step(ctx, L"chats", L"click 2nd Alex by number", click(std::to_wstring(m)), E::Hit, L"alex2");
    else b.NotListed(L"chats", L"click 2nd Alex by number");
}

void Quirks(Bench& b) {
    Out(L"\n[quirks] rows that ignore one pattern, or every pattern\n");
    Tools::Context ctx = b.NewContext(L"quirks");
    using E = Expect;
    auto click = [&](const std::wstring& what) { return Bench::MakeCall(L"click_control", { { L"control", what } }); };
    b.Step(ctx, L"quirks", L"click \"Nina\" (selection ignored)", click(L"Nina"), E::Hit, L"nina");
    b.Step(ctx, L"quirks", L"click \"Omar\" (invoke ignored)", click(L"Omar"), E::Hit, L"omar");
    b.Step(ctx, L"quirks", L"click \"Priya\" (mouse only)", click(L"Priya"), E::NeedsScreen, L"priya");
    b.Step(ctx, L"quirks", L"click \"Quinn\" (no patterns)", click(L"Quinn"), E::NeedsScreen, L"quinn");
}

void Long(Bench& b) {
    Out(L"\n[long] a long list: rows scrolled out of view\n");
    Tools::Context ctx = b.NewContext(L"long");
    using E = Expect;
    auto click = [&](const std::wstring& what) { return Bench::MakeCall(L"click_control", { { L"control", what } }); };
    b.Command(L"long:top:0");
    b.Step(ctx, L"long", L"click \"Item 3\" (Item 30-39 exist)", click(L"Item 3"), E::Hit, L"item3");
    b.Step(ctx, L"long", L"click \"Zara Khan\" (scrolled away)", click(L"Zara Khan"), E::Hit, L"zara");
    b.Command(L"long:top:39");   // Item 40-47 shown, Item 4 scrolled away
    b.Step(ctx, L"long", L"click \"Item 4\" (Item 40-47 shown)", click(L"Item 4"), E::Hit, L"item4");
    b.Step(ctx, L"long", L"click \"Item 61\" (not there)", click(L"Item 61"), E::Absent, L"");
    b.Step(ctx, L"long", L"click \"Item\" (all fit)", click(L"Item"), E::Refuse, L"");
}

void Stale(Bench& b) {
    Out(L"\n[stale] the list changes after the model looked (numbers from the old list)\n");
    Tools::Context ctx = b.NewContext(L"stale");
    int ms = 0;
    b.Exec(ctx, Bench::MakeCall(L"inspect_app", {}), ms);
    const auto shown = ctx.controls;
    auto numberOf = [&](const std::wstring& prefix) { return Bench::NumberOf(ctx, prefix); };
    const int carol = numberOf(L"List item: Carol"), bob = numberOf(L"List item: Bob"), dana = numberOf(L"List item: Dana"),
              eve = numberOf(L"List item: Eve");
    int alex2 = 0;
    for (const auto& [n, line] : shown) if (line.rfind(L"List item: Alex", 0) == 0 && line.find(L"yo") != std::wstring::npos) alex2 = n;
    b.Command(L"stale:change1");
    Sleep(100);
    using E = Expect;
    auto click = [&](int n) { return Bench::MakeCall(L"click_control", { { L"control", std::to_wstring(n) } }); };
    auto step = [&](int n, const std::wstring& label, E e, const std::wstring& target) {
        if (n) b.Step(ctx, L"stale", label, click(n), e, target, true);
        else b.NotListed(L"stale", label, true);
    };
    step(carol, L"Carol (re-worded, moved)", E::Hit, L"carol");
    step(bob, L"Bob (moved only)", E::Hit, L"bob");
    step(dana, L"Dana (comma name re-worded)", E::Hit, L"dana");
    step(eve, L"Eve (gone)", E::Absent, L"");
    step(alex2, L"2nd Alex (re-worded; 1st same)", E::Hit, L"alex2");
    b.Step(ctx, L"stale", L"click \"Carol\" by name", Bench::MakeCall(L"click_control", { { L"control", L"Carol" } }), E::Hit, L"carol");
    // Round two: both Sams change and swap; nothing tells them apart
    b.Exec(ctx, Bench::MakeCall(L"inspect_app", {}), ms);
    int sam1 = 0;
    for (const auto& [n, line] : ctx.controls) if (line.rfind(L"List item: Sam", 0) == 0 && line.find(L"see you") != std::wstring::npos) sam1 = n;
    b.Command(L"stale:change2");
    Sleep(100);
    step(sam1, L"1st Sam (both re-worded+swapped)", E::Refuse, L"");
}

void Form(Bench& b) {
    Out(L"\n[form] boxes named by the labels in front of them\n");
    Tools::Context ctx = b.NewContext(L"form");
    int ms = 0;
    b.Exec(ctx, Bench::MakeCall(L"inspect_app", {}), ms);
    using E = Expect;
    auto type = [&](const std::wstring& into, const std::wstring& text) { return Bench::MakeCall(L"type_text", { { L"into", into }, { L"text", text } }); };
    auto click = [&](const std::wstring& what) { return Bench::MakeCall(L"click_control", { { L"control", what } }); };
    b.Step(ctx, L"form", L"type into \"First name\"", type(L"First name", L"Ada"), E::Hit, L"first");
    b.Step(ctx, L"form", L"type into \"Email\" (+Email (work))", type(L"Email", L"ada@example.com"), E::Hit, L"email");
    b.Step(ctx, L"form", L"type into \"Email (work)\"", type(L"Email (work)", L"ada@work.example"), E::Hit, L"emailwork");
    b.Step(ctx, L"form", L"type into \"Phone\" (label \"Phone *\")", type(L"Phone", L"555 0100"), E::Hit, L"phone");
    b.Step(ctx, L"form", L"type into \"Name\" (two boxes)", type(L"Name", L"x"), E::Refuse, L"");
    int unnamed = 0;
    for (const auto& [n, line] : ctx.controls) if (line == L"Text box: (unnamed)") unnamed = n;
    if (unnamed) b.Step(ctx, L"form", L"type into the unlabelled box (#)", type(std::to_wstring(unnamed), L"note"), E::Hit, L"note");
    else b.NotListed(L"form", L"type into the unlabelled box (#)");
    b.Step(ctx, L"form", L"click \"Subscribe\"", click(L"Subscribe"), E::Hit, L"subscribe");
    b.Step(ctx, L"form", L"click \"Save\" (+Save as draft)", click(L"Save"), E::Hit, L"save");
    b.Step(ctx, L"form", L"click \"Save as\"", click(L"Save as"), E::Hit, L"draft");
}

bool Above(HWND upper, HWND lower) {   // `upper` is higher in the z-order than `lower`
    for (HWND h = GetWindow(lower, GW_HWNDPREV); h; h = GetWindow(h, GW_HWNDPREV))
        if (h == upper) return true;
    return false;
}
// Where the covered list window is now: under its cover, and under the window the user had in front
std::wstring CoveredPlace(Bench& b) {
    std::wstring s = std::wstring(L"cover over it: ") + (Above(b.windows[L"cover"], b.windows[L"covered"]) ? L"yes" : L"NO");
    if (b.userFront && IsWindow(b.userFront))
        s += std::wstring(L", the user's window over it: ") + (Above(b.userFront, b.windows[L"covered"]) ? L"yes" : L"NO");
    return s;
}

void Covered(Bench& b) {
    Out(L"\n[covered] a classic list behind another window\n");
    Out(L"  before the steps: " + CoveredPlace(b) + L"\n");
    Tools::Context ctx = b.NewContext(L"covered");
    using E = Expect;
    auto click = [&](const std::wstring& what) { return Bench::MakeCall(L"click_control", { { L"control", what } }); };
    b.Step(ctx, L"covered", L"click \"Mom\" (+Mom work)", click(L"Mom"), E::Hit, L"mom");
    Out(L"         " + CoveredPlace(b) + L"\n");
    b.Step(ctx, L"covered", L"click \"Dad\"", click(L"Dad"), E::Hit, L"dad");
    Out(L"         " + CoveredPlace(b) + L"\n");
    b.Step(ctx, L"covered", L"click \"Open profile\"", click(L"Open profile"), E::Hit, L"profile");
    Out(L"         " + CoveredPlace(b) + L"\n");
    b.Step(ctx, L"covered", L"click \"Mom w\"", click(L"Mom w"), E::Hit, L"momwork");
    Out(L"         " + CoveredPlace(b) + L"\n");
}

struct ScreenRect { std::wstring tag; RECT rc; };
std::vector<ScreenRect> CanvasRects(Bench& b) {
    std::vector<ScreenRect> out;
    for (const auto& part : Util::SplitW(b.Command(L"canvas:rects"), L';')) {
        const size_t eq = part.find(L'=');
        if (eq == std::wstring::npos) continue;
        const auto n = Util::SplitW(part.substr(eq + 1), L',');
        if (n.size() != 4) continue;
        POINT tl = { _wtoi(n[0].c_str()), _wtoi(n[1].c_str()) }, br = { _wtoi(n[2].c_str()), _wtoi(n[3].c_str()) };
        ClientToScreen(b.windows[L"canvas"], &tl);
        ClientToScreen(b.windows[L"canvas"], &br);
        out.push_back({ part.substr(0, eq), { tl.x, tl.y, br.x, br.y } });
    }
    return out;
}

// click_text's own way of finding words (read the window, find the words, the middle of their box), without the click:
// which drawn item that point is on
void CanvasOcr(Bench& b) {
    Out(L"\n[canvas] a custom-drawn area, no UI Automation: where click_text would click (OCR, no click)\n");
    const auto rects = CanvasRects(b);
    Engine::ScreenCapture::Image img;
    if (!Engine::ScreenCapture::CaptureWindow(b.windows[L"canvas"], 2400, img)) {
        Out(L"  couldn't capture the canvas window: skipped\n");
        return;
    }
    const auto ocr = Engine::Ocr::Recognize(img.bgra, img.width, img.height, std::wstring(), true);
    if (!ocr.ok) {
        Out(L"  OCR failed (" + ocr.error + L"): skipped\n");
        return;
    }
    struct Want { const wchar_t* phrase; Expect expect; const wchar_t* target; };
    const Want wants[] = { { L"Mom", Expect::Hit, L"mom" }, { L"Mom work", Expect::Hit, L"momwork" }, { L"Team", Expect::Refuse, L"" },
                           { L"Settings", Expect::Hit, L"settings" }, { L"Play", Expect::Hit, L"play" } };
    for (const auto& w : wants) {
        Engine::Ocr::Box box;
        Row row;
        row.scene = L"canvas";
        row.step = std::wstring(L"click_text \"") + w.phrase + L"\" (point)";
        row.expect = w.expect;
        const ULONGLONG t0 = GetTickCount64();
        // occurrence 0: the model gave none (click_text passes the same)
        const bool found = Engine::Ocr::FindText(ocr, w.phrase, 0, box);
        row.ms = static_cast<int>(GetTickCount64() - t0);
        std::wstring on = L"none";
        if (found) {
            const POINT p = Engine::ScreenCapture::MapToScreen(img.source, img.width, img.height, box.x + box.w / 2.0, box.y + box.h / 2.0);
            for (const auto& r : rects) if (PtInRect(&r.rc, p)) on = r.tag;
            row.said = L"point on “" + on + L"” (box “" + box.text + L"”)";
            row.verdict = on == w.target ? L"HIT" : L"WRONG";
        } else {
            row.said = L"not clicked";
            row.verdict = L"REFUSED";
        }
        row.good = (w.expect == Expect::Hit && row.verdict == L"HIT") || (w.expect == Expect::Refuse && row.verdict == L"REFUSED");
        b.Print(row);
        b.rows.push_back(std::move(row));
    }
}

// ---- The live part: steps that need the screen ----
void Live(Bench& b) {
    Out(L"\n[live] steps that need the screen (mouse, OCR clicks); they wait until the PC has been idle for 15 s\n");
    const ULONGLONG waitStart = GetTickCount64();
    while (Guard::IdleMs() < 15000) {
        if (GetTickCount64() - waitStart > 180000) {
            Out(L"  the PC wasn't idle for 15 s within 3 minutes: the live part was skipped\n");
            return;
        }
        Sleep(500);
    }
    HWND userWindow = GetForegroundWindow();
    b.Command(L"activatable:1");
    std::thread hooks = Guard::Start();
    Guard::g_userBack = false;
    Guard::g_armed = true;
    b.live = true;
    auto stillAway = [&] {
        if (Guard::g_userBack) {
            Out(L"  the user came back: the live part stopped here\n");
            return false;
        }
        return true;
    };
    using E = Expect;
    auto click = [&](const std::wstring& what) { return Bench::MakeCall(L"click_control", { { L"control", what } }); };
    {
        Tools::Context ctx = b.NewContext(L"quirks", false);
        const struct { const wchar_t* name; const wchar_t* label; const wchar_t* tag; } steps[] = {
            { L"Priya", L"click \"Priya\" (mouse only)", L"priya" },
            { L"Quinn", L"click \"Quinn\" (no patterns)", L"quinn" },
            { L"Ravi", L"click \"Ravi\" (half hidden)", L"ravi" },
        };
        for (const auto& s : steps) {
            if (!stillAway()) break;
            b.Step(ctx, L"live", s.label, click(s.name), E::Hit, s.tag);
        }
    }
    {
        Tools::Context ctx = b.NewContext(L"canvas", false);
        const struct { const wchar_t* text; Expect e; const wchar_t* tag; } steps[] = {
            { L"Mom", E::Hit, L"mom" }, { L"Team", E::Refuse, L"" }, { L"Settings", E::Hit, L"settings" },
        };
        for (const auto& s : steps) {
            if (!stillAway()) break;
            b.Step(ctx, L"live", std::wstring(L"click_text \"") + s.text + L"\"", Bench::MakeCall(L"click_text", { { L"text", s.text } }), s.e, s.tag);
        }
    }
    const bool back = Guard::g_userBack;
    Guard::Stop(hooks);
    b.live = false;
    b.Command(L"activatable:0");
    Out(L"  synthetic events blocked because another window was in front: " + std::to_wstring(Guard::g_blocked.load()) + L"\n");
    // The screen goes back to the window the user had, unless they came back meanwhile
    if (!back && userWindow && IsWindow(userWindow)) Engine::Automation::BringToForeground(userWindow);
}

void Summary(const Bench& b) {
    struct Tally { int steps = 0, good = 0, hitAsked = 0, hits = 0, wrong = 0, refuseAsked = 0, refused = 0, listed = 0, ambiguous = 0, staleAsked = 0,
                   staleGood = 0, falseOk = 0, missed = 0, screen = 0, notListed = 0; long ms = 0; };
    std::map<std::wstring, Tally> per;
    Tally all;
    for (const auto& r : b.rows) {
        for (Tally* t : { &per[r.scene], &all }) {
            ++t->steps;
            t->ms += r.ms;
            if (r.good) ++t->good;
            if (r.expect == Expect::Hit) { ++t->hitAsked; if (r.verdict == L"HIT") ++t->hits; }
            if (r.expect == Expect::Refuse || r.expect == Expect::Absent) {
                ++t->refuseAsked;
                if (r.good) ++t->refused;

                if (r.step.find(L"several") != std::wstring::npos || r.step.find(L"two") != std::wstring::npos || r.step.find(L"all fit") != std::wstring::npos ||
                    r.scene == L"canvas") {
                    ++t->ambiguous;
                    if (r.listedCandidates) ++t->listed;
                }
            }
            if (r.verdict == L"WRONG") ++t->wrong;
            if (r.verdict == L"FALSE OK") ++t->falseOk;
            if (r.verdict == L"MISSED") ++t->missed;
            if (r.verdict == L"NEEDS SCREEN") ++t->screen;
            if (r.verdict == L"NOT LISTED") ++t->notListed;
            if (r.stale) { ++t->staleAsked; if (r.good) ++t->staleGood; }
        }
    }
    Out(L"\n================ Scorecard ================\n");
    Out(L"scene     steps  right  hit/asked  wrong  refused/asked  false-ok  missed  needs-screen  not-listed\n");
    auto line = [](const std::wstring& name, const Tally& t) {
        wchar_t buf[256];
        swprintf_s(buf, L"%-9ls %5d  %5d  %4d/%-4d  %5d  %6d/%-6d  %8d  %6d  %12d  %10d\n", name.c_str(), t.steps, t.good, t.hits, t.hitAsked,
                   t.wrong, t.refused, t.refuseAsked, t.falseOk, t.missed, t.screen, t.notListed);
        Out(buf);
    };
    for (const auto& [name, t] : per) line(name, t);
    line(L"TOTAL", all);
    Out(L"\nRight outcome:                    " + std::to_wstring(all.good) + L"/" + std::to_wstring(all.steps) + L"\n");
    Out(L"Intended element hit:             " + std::to_wstring(all.hits) + L"/" + std::to_wstring(all.hitAsked) + L" steps that should act\n");
    Out(L"Wrong element (must be 0):        " + std::to_wstring(all.wrong) + L"\n");
    Out(L"Refused correctly:                " + std::to_wstring(all.refused) + L"/" + std::to_wstring(all.refuseAsked) +
        L" (ambiguous ones that listed the candidates: " + std::to_wstring(all.listed) + L"/" + std::to_wstring(all.ambiguous) + L")\n");
    Out(L"Stale list handled:               " + std::to_wstring(all.staleGood) + L"/" + std::to_wstring(all.staleAsked) + L"\n");
    Out(L"Claimed success, nothing happened: " + std::to_wstring(all.falseOk) + L"\n");
    Out(L"Focus taken from the user:        " + std::to_wstring(b.focusStolen) + L"\n");
    Out(L"Time in steps:                    " + std::to_wstring(all.ms) + L" ms\n");
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--host") return Host::Run();
    bool input = false;
    for (int i = 1; i < argc; ++i) if (std::string(argv[i]) == "--input") input = true;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Out(L"Wincast app-driving bench (no model; Wincast's tool functions against the bench's own windows)\n");
    if (Engine::Automation::IsSessionLocked()) {
        Out(L"The PC is locked: Wincast's steps don't run then. Nothing was done.\n");
        return 2;
    }
    Bench b;
    b.userFront = GetForegroundWindow();
    if (!b.Start()) {
        Out(L"Couldn't start the test windows.\n");
        b.Finish();
        return 2;
    }
    {
        const UINT dpi = GetDpiForWindow(b.windows[L"chats"]);
        Out(L"Test windows at " + std::to_wstring(dpi) + L" DPI (" + std::to_wstring(dpi * 100 / 96) + L"% scale)\n");
    }
    Out(L"\n  ok   scene    step                               expect  verdict        time     what Wincast said\n");
    Chats(b);
    Quirks(b);
    Long(b);
    Stale(b);
    Form(b);
    Covered(b);
    CanvasOcr(b);
    if (input) Live(b);
    Summary(b);
    b.Finish();
    CoUninitialize();
    return 0;
}
