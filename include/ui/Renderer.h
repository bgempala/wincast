#pragma once

#include "Types.h"
#include "ui/Theme.h"
#include "ui/Snow.h"
#include "engine/OllamaClient.h"
#include "utils/TextInput.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#ifdef DrawText
#undef DrawText
#endif

#include <d2d1.h>
#include <dwrite.h>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>
#include <set>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace Wincast::UI {

// All measurements are in DIPs (device independent pixels, 96 per inch).
namespace Layout {
    constexpr float kBarHeight = 60.0f;
    constexpr float kRowHeight = 44.0f;
    constexpr float kSectionHeight = 30.0f;   // a heading above a group of rows ("Apps & files")
    constexpr float kListPad = 6.0f;
    constexpr float kSideMargin = 8.0f;
    constexpr float kFooterHeight = 38.0f;
    constexpr float kAiHeaderHeight = 52.0f;
    constexpr float kAiInputHeight = 46.0f;
    constexpr float kActionRowHeight = 36.0f;
    constexpr float kActionPanelWidth = 320.0f;

    inline float ListTop() { return kBarHeight + kListPad; }

    // Row i begins a group whose heading is shown above it.
    inline bool StartsSection(const std::vector<SearchResultItem>& list, int i) {
        if (i < 0 || i >= static_cast<int>(list.size()) || list[i].section.empty()) return false;
        return i == 0 || list[i].section != list[i - 1].section;
    }

    // Top of row i, relative to the list's top edge, when row `from` is the first one shown.
    // The first row's heading is shown only when that row begins its group.
    inline float RowOffset(const std::vector<SearchResultItem>& list, int from, int i) {
        float y = 0.0f;
        for (int k = from; k <= i && k < static_cast<int>(list.size()); ++k) {
            if (StartsSection(list, k)) y += kSectionHeight;
            if (k < i) y += kRowHeight;
        }
        return y;
    }

    // Height of `count` rows starting at `from`, headings included.
    inline float ListHeight(const std::vector<SearchResultItem>& list, int from, int count) {
        if (count <= 0) return 0.0f;
        return RowOffset(list, from, from + count - 1) + kRowHeight;
    }

    // How many rows starting at `from` fit completely into `usable` DIPs (at least one).
    inline int RowsFitting(const std::vector<SearchResultItem>& list, int from, float usable) {
        int n = 0;
        while (from + n < static_cast<int>(list.size()) && ListHeight(list, from, n + 1) <= usable + 0.5f) ++n;
        return std::max(1, n);
    }

    inline float ActionPanelHeight(size_t actions) {
        return std::min(320.0f, 40.0f + static_cast<float>(actions) * kActionRowHeight + 8.0f);
    }
}

struct FooterPill {
    std::wstring key;     // "↵", "Ctrl+K": each part becomes its own keycap
    std::wstring label;   // "Open"
};

struct SearchViewModel {
    const Util::TextInput* query = nullptr;
    bool showCursor = true;
    std::wstring chip;                     // mode badge in the bar: "Writing", "Folders", "AI"
    std::wstring placeholder;
    const std::vector<SearchResultItem>* list = nullptr;
    int selected = 0;
    int hover = -1;
    int scrollTop = 0;
    std::wstring selectedHint;             // "Open", shown on the selected row next to ↵
    std::wstring status;                   // footer, left
    std::vector<FooterPill> pills;         // footer, right
    bool showActions = false;              // Ctrl+K panel
    const std::vector<ActionItem>* actions = nullptr;
    int actionSelected = 0;
};

struct AiViewModel {
    const std::vector<Engine::ChatMessage>* messages = nullptr;
    const Util::TextInput* input = nullptr;
    std::wstring title = L"Ask AI";
    std::wstring icon = L"✨";
    std::wstring placeholder; // input box hint; empty = the chat default
    std::wstring model;
    std::wstring provider;    // the chat's provider now: an answer from another one is labelled with that one
    std::wstring status;      // "Starting Ollama", "Loading model"...
    bool generating = false;
    bool showCursor = true;
    int tick = 0;             // drives the animated dots
    bool stepSummary = false; // Settings > AI > Show steps: "A summary" folds the done steps into one line
    // What is unfolded: (message index, -1) its thinking, (message index, n) the step at actionLog[n] with its output
    const std::set<std::pair<size_t, int>>* expanded = nullptr;
    size_t copied = static_cast<size_t>(-1);     // the answer just copied: its button shows a check for a moment
    size_t speaking = static_cast<size_t>(-1);   // the answer being read aloud: its button stops it
    // Side questions (/btw) asked while the task runs: drawn under the chat until the task ends, then they join it
    const std::vector<Engine::ChatMessage>* side = nullptr;
    bool sideGenerating = false;
};

// ---- Settings panel -------------------------------------------------------------------------

// Preview: a wheel drawn in the page (options = slice labels, optionIndex = the highlighted one, value = centre text)
// Hero: a page's top (glyph, label = name, hint = what it does; id != 0 = the feature's on / off switch, `on`)
// Link: opens a sub-page or goes to a setting (value = its state, drawn with a chevron)
// Empty: an empty list (glyph, label, hint), drawn as a soft card
enum class RowKind { Header, Note, Toggle, Choice, Number, Text, Button, Hotkey, AddHotkey, Capture, Preview, Hero, Link, Empty };

struct SettingsRow {
    RowKind kind = RowKind::Note;
    int id = 0;               // identifies the setting this row edits (a Header's id: its "+ Add" target)
    std::wstring label;
    std::wstring value;       // current value / button caption / key chord
    std::wstring hint;        // second line (explanation or status); wraps onto up to three lines
    bool on = false;          // toggles
    bool enabled = true;
    int tone = 0;             // hint colour: 0 dim, 1 good, 2 warning, 3 error, 4 accent
    std::vector<std::wstring> options;  // Choice rows drawn as a segmented control (Theme: System / Light / Dark)
    int optionIndex = -1;               // the selected one
    wchar_t glyph = 0;                  // Hero / Empty / Link: Segoe Fluent Icons symbol
    int lines = 1;                      // lines the hint takes at the current width (set from the renderer's measure)
    bool resettable = false;            // changed from its default: a reset arrow before the control, Backspace resets
    std::vector<uint32_t> swatches;     // 0xRRGGBB dots drawn before the value (theme previews)
    bool selectable() const {
        if (!enabled) return false;
        switch (kind) {
            case RowKind::Header: case RowKind::Note: case RowKind::Preview: case RowKind::Empty: return false;
            case RowKind::Hero: return id != 0;
            default: return true;
        }
    }
};

struct SettingsViewModel {
    std::wstring title = L"Settings";
    std::wstring page;                // big title above the rows: the tab, or "Shortcut" in the editor
    std::wstring parent;              // a sub-page: the page it belongs to ("AI" in "AI > Provider"), drawn with a back arrow
    std::vector<std::wstring> tabs;
    std::vector<std::wstring> tabGroups;   // per tab: a group label drawn above it ("" = none)
    int tab = 0;                      // -1: none highlighted (search results)
    bool showTabs = true;
    bool showSearch = false;          // the search box at the top of the sidebar
    bool searching = false;           // typing goes into it
    std::wstring searchText;
    std::vector<SettingsRow> rows;
    int selected = 0;
    float scroll = 0.0f;              // content scroll in DIPs
    bool editingText = false;         // selected Text row is being edited
    const Util::TextInput* input = nullptr;
    bool showCursor = true;

    // The welcome tour: when active, the page is an animated stage with a title and a few lines (no rows)
    struct TourModel {
        bool active = false;
        int scene = 0;            // Tour::Scene
        int page = 0, count = 0;
        double t = 0.0;           // seconds since the page appeared
        bool still = false;       // reduced motion: everything in place, no entrance
        std::wstring title, body, keys;
    } tour;
};

namespace SettingsLayout {
    constexpr float kSidebarW = 184.0f;
    constexpr float kHeaderH = 52.0f;
    constexpr float kTabH = 30.0f;
    constexpr float kGroupH = 26.0f;          // a group label above a run of tabs
    constexpr float kSearchH = 32.0f;         // the sidebar's search box
    constexpr float kPad = 10.0f;
    constexpr float kPageTitleH = 46.0f;
    constexpr float kSegmentW = 64.0f;
    constexpr float kControlInset = 14.0f;   // controls stop this far from the row's right edge
    constexpr float kHintLineH = 17.0f;      // each extra line of a wrapped hint

    // The renderer measures how many lines a row's hint wraps onto at a window width (set while a renderer lives)
    using MeasureFn = int (*)(void* ctx, const SettingsRow& row, float width);
    struct Measurer { MeasureFn fn = nullptr; void* ctx = nullptr; };
    inline Measurer& Measure() { static Measurer m; return m; }
    // ...and how wide a row's control is (where the reset arrow sits)
    using WidthFn = float (*)(void* ctx, const SettingsRow& row);
    struct ControlWidther { WidthFn fn = nullptr; void* ctx = nullptr; };
    inline ControlWidther& ControlWidth() { static ControlWidther m; return m; }

    inline float RowHeight(const SettingsRow& r) {
        const float extra = static_cast<float>(std::clamp(r.lines, 1, 3) - 1) * kHintLineH;
        switch (r.kind) {
            case RowKind::Header: return r.label.empty() ? 8.0f : 38.0f;
            case RowKind::Note: return (r.hint.empty() ? 32.0f : 46.0f) + extra;
            case RowKind::Hotkey: return 56.0f;
            case RowKind::Preview: return 250.0f;
            case RowKind::Hero: return 88.0f + extra;
            case RowKind::Empty: return 96.0f + extra;
            default: return (r.hint.empty() ? 50.0f : 60.0f) + extra;
        }
    }

    inline float ContentHeight(const std::vector<SettingsRow>& rows) {
        float h = 0;
        for (const auto& r : rows) h += RowHeight(r) + 2.0f;
        return h;
    }

    // Top of the rows area / its visible height for a window laid out at `layoutHeight`.
    inline float ViewTop() { return kHeaderH + 10.0f + kPageTitleH; }
    inline float ViewHeight(float layoutHeight) { return layoutHeight - ViewTop() - Layout::kFooterHeight - 8.0f; }

    // Right edge of a row's control for a window `width` wide.
    inline float ControlRight(float width) { return width - 16.0f - kControlInset; }

    // The sidebar: the search box, then the tabs with their group labels
    inline float SearchTop() { return kHeaderH + 10.0f; }
    inline float TabsTop(bool showSearch) { return kHeaderH + 10.0f + (showSearch ? kSearchH + 10.0f : 0.0f); }
    inline float TabTop(int i, bool showSearch, const std::vector<std::wstring>& groups) {
        float y = TabsTop(showSearch);
        for (int k = 0; k <= i; ++k) {
            if (k < static_cast<int>(groups.size()) && !groups[static_cast<size_t>(k)].empty()) y += kGroupH;
            if (k < i) y += kTabH;
        }
        return y;
    }
    // Which tab y falls on (-1: none)
    inline int TabAt(float y, int count, bool showSearch, const std::vector<std::wstring>& groups) {
        for (int i = 0; i < count; ++i) {
            const float top = TabTop(i, showSearch, groups);
            if (y >= top && y < top + kTabH) return i;
        }
        return -1;
    }
    inline bool InSearchBox(float x, float y, bool showSearch) {
        return showSearch && x < kSidebarW && y >= SearchTop() && y < SearchTop() + kSearchH;
    }

    // Which segment of a segmented Choice row x falls on, or -1.
    inline int SegmentAt(const SettingsRow& r, float x, float width) {
        const int n = static_cast<int>(r.options.size());
        if (n == 0) return -1;
        const float right = ControlRight(width) - 2.0f;
        const float left = right - static_cast<float>(n) * kSegmentW;
        if (x < left || x >= right) return -1;
        return std::clamp(static_cast<int>((x - left) / kSegmentW), 0, n - 1);
    }
}

class Renderer {
public:
    Renderer();
    ~Renderer();

    bool Initialize(HWND hwnd);
    void Cleanup();

    // Offscreen drawing (the snapshot tool): fonts and factories only, then a render target from outside.
    bool InitializeResources();
    ID2D1Factory* Factory() const { return m_pD2DFactory; }
    void AttachTarget(ID2D1RenderTarget* target);

    void Resize(UINT widthPx, UINT heightPx);
    void SetDpi(float dpi);
    // Settings > AI > Chat text size: the answers' and code's text, 1 = normal
    void SetChatTextScale(float scale);
    void SetTheme(const ThemeColors& theme);

    // glass: Windows draws a frosted backdrop behind the window; we lay a translucent tint over it.
    // frame: draw the 1px window edge ourselves (Windows 10 has no DWM border).
    void SetSurface(bool glass, bool frame) {
        if (glass != m_glass) {
            m_glass = glass;
            DiscardDeviceResources();
        }
        m_frame = frame;
    }

    // Software drawing (default) uses ~45 MB less memory than the GPU path with identical frame times.
    // Switching takes effect on the next frame.
    void SetUseGpu(bool useGpu) {
        if (useGpu != m_useGpu) {
            m_useGpu = useGpu;
            DiscardDeviceResources();
        }
    }
    const ThemeColors& Theme() const { return m_theme; }
    D2D1_SIZE_F GetSize() const; // DIPs

    void BeginDraw();
    HRESULT EndDraw();

    void DrawBackground(float width, float height);
    void DrawSearchView(const SearchViewModel& vm, float width, float layoutHeight, float actualHeight);
    void DrawFooter(const std::wstring& status, const std::vector<FooterPill>& pills, float y, float width);

    // Draws header, conversation and input box. Updates scrollY (clamped / pinned to the bottom).
    void DrawAiView(const AiViewModel& vm, float width, float height, float& scrollY, bool stickToBottom);

    void DrawSettings(const SettingsViewModel& vm, float width, float height);
    // How many lines a Settings row's hint wraps onto in a content area `contentWidth` wide, and how wide its control is
    int SettingsHintLines(const SettingsRow& row, float contentWidth);
    float SettingsControlWidth(const SettingsRow& row);

    // Largest scroll offset used by the last DrawAiView call.
    float AiMaxScroll() const { return m_aiMaxScroll; }
    // The chat's foldable rows ("Thinking", "Ran a command") and an answer's buttons, as last drawn: which one is at a
    // window point. item: -1 thinking, n a step, kAiCopy / kAiSpeak an answer's Copy / Read aloud
    static constexpr int kAiCopy = -2, kAiSpeak = -3, kAiAddSide = -4;   // kAiAddSide: a side answer's "Add to chat"
    bool AiToggleAt(float x, float y, size_t& message, int& item) const;
    std::vector<std::pair<size_t, int>> AiToggles() const;

    // Segoe Fluent Icons code point for a result (0 = none), exposed for tests.
    static wchar_t GlyphForEmoji(const std::wstring& emoji);

    // ---- Christmas (RendererSnow.cpp) ----
    // While the field's layout is open, drawing lists what snow can sit on (rows, keycaps, switches, cards, lines).
    void SetSnowField(Snow::Field* field) { m_snow = field; }
    // Snow over everything drawn so far: falling flakes (flakes), what settled and was knocked loose, and the fairy lights
    // (twinkle: animated; off for reduced motion)
    void DrawSnow(const Snow::Field& field, bool flakes, bool lights, bool twinkle);
    // A copy of the window's contents, so a snow frame draws only the snow: the window is drawn into it between
    // BeginCachedFrame and EndCachedFrame (instead of BeginDraw / EndDraw), and PresentCached puts it on screen with the snow.
    bool BeginCachedFrame();
    void EndCachedFrame();
    HRESULT PresentCached(const Snow::Field* field, bool flakes, bool lights, bool twinkle);
    bool HasCache() const { return m_cacheTarget != nullptr; }
    void DropCache();

private:
    bool CreateDeviceIndependentResources();
    bool CreateDeviceResources(HWND hwnd);
    void DiscardDeviceResources();

    IDWriteTextFormat* MakeFormat(const wchar_t* family, DWRITE_FONT_WEIGHT weight, float size, bool wrap, bool ellipsis = false);
    const wchar_t* m_textFamily = L"Segoe UI";
    const wchar_t* m_monoFamily = L"Consolas";
    float m_chatScale = 1.0f;
    ID2D1Bitmap* IconFor(const SearchResultItem& item);
    wchar_t GlyphFor(const SearchResultItem& item) const;

    void DrawSearchBar(const Util::TextInput& query, bool showCursor, float width, bool showDivider, const std::wstring& chip,
                       const std::wstring& placeholder);
    void DrawResultRow(const SearchResultItem& item, const D2D1_RECT_F& rect, bool isSelected, bool isHovered, const std::wstring& hint);
    void DrawSectionLabel(const std::wstring& text, float x, float top, float right);
    void DrawActionPanel(const std::vector<ActionItem>& actions, int selectedIdx, const SearchResultItem* item,
                         float x, float y, float w, float h);

    // Small drawing helpers
    ID2D1SolidColorBrush* Brush(const D2D1_COLOR_F& color);
    void Text(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, const D2D1_COLOR_F& color);
    void Glyph(wchar_t glyph, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, const D2D1_COLOR_F& color);
    float TextWidth(const std::wstring& s, IDWriteTextFormat* fmt);
    float DrawKeycaps(const std::wstring& chord, float rightX, float cy);   // returns the left edge
    void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& fill);
    void StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& stroke);
    void Shadow(const D2D1_RECT_F& r, float radius);
    void DrawTextField(const Util::TextInput& input, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect,
                       const std::wstring& placeholder, bool showCursor);

    ID2D1Factory* m_pD2DFactory = nullptr;
    IDWriteFactory* m_pDWriteFactory = nullptr;
    ID2D1RenderTarget* m_pRenderTarget = nullptr;
    ID2D1HwndRenderTarget* m_pHwndTarget = nullptr;   // same object as m_pRenderTarget when drawing to the window
    bool m_externalTarget = false;
    ID2D1SolidColorBrush* m_pBrush = nullptr;
    std::unordered_map<std::wstring, ID2D1Bitmap*> m_iconBitmaps;

    IDWriteTextFormat* m_fmtSearch = nullptr;
    IDWriteTextFormat* m_fmtTitle = nullptr;      // row titles, settings labels
    IDWriteTextFormat* m_fmtSub = nullptr;        // subtitles, hints
    IDWriteTextFormat* m_fmtBadge = nullptr;      // keycaps
    IDWriteTextFormat* m_fmtFooter = nullptr;
    IDWriteTextFormat* m_fmtSection = nullptr;    // group headings
    IDWriteTextFormat* m_fmtIcon = nullptr;       // emoji fallback
    IDWriteTextFormat* m_fmtGlyph = nullptr;      // Segoe Fluent Icons, list size
    IDWriteTextFormat* m_fmtGlyphSmall = nullptr; // panels, sidebar
    IDWriteTextFormat* m_fmtGlyphTiny = nullptr;  // chevrons
    IDWriteTextFormat* m_fmtGlyphKey = nullptr;   // the return key inside keycaps
    IDWriteTextFormat* m_fmtGlyphLarge = nullptr; // empty states
    IDWriteTextFormat* m_fmtAiText = nullptr;
    IDWriteTextFormat* m_fmtAiHeader = nullptr;
    IDWriteTextFormat* m_fmtAiLabel = nullptr;    // small meta lines
    IDWriteTextFormat* m_fmtPage = nullptr;       // settings page title
    IDWriteTextFormat* m_fmtCode = nullptr;
    IDWriteTextFormat* m_fmtInput = nullptr;
    IDWriteTextFormat* m_fmtSubWrap = nullptr;    // settings hints, wrapped
    IDWriteTextFormat* m_fmtHeroTitle = nullptr;  // a settings page's hero
    IDWriteTextFormat* m_fmtGlyphHero = nullptr;
    std::unordered_map<std::wstring, int> m_hintLines;   // measured hint line counts
    void RegisterSettingsMeasure();
    float ChordWidth(const std::wstring& chord);
    void DrawLogo(const D2D1_RECT_F& r);

    // The welcome tour (RendererTour.cpp): the page under the header, and one stage per scene
    void DrawTour(const SettingsViewModel::TourModel& tour, float width, float height);
    void TourHello(const D2D1_RECT_F& stage, double t);
    void TourSearch(const D2D1_RECT_F& stage, double t);
    void TourAi(const D2D1_RECT_F& stage, double t);
    void TourWriting(const D2D1_RECT_F& stage, double t);
    void TourClipboard(const D2D1_RECT_F& stage, double t);
    void TourWheel(const D2D1_RECT_F& stage, double t);
    void TourController(const D2D1_RECT_F& stage, double t);
    void TourReady(const D2D1_RECT_F& stage, double t);
    void TourBar(const D2D1_RECT_F& r, const std::wstring& typed, bool caret, float alpha);   // a small search bar
    void TourCursor(float x, float y, float alpha);   // an arrow pointer
    void FillEllipse(float cx, float cy, float rx, float ry, const D2D1_COLOR_F& c);
    void StrokeEllipse(float cx, float cy, float rx, float ry, const D2D1_COLOR_F& c, float width);
    void FillSlice(float cx, float cy, float r0, float r1, float a0, float a1, const D2D1_COLOR_F& c);   // a ring segment, radians clockwise from up
    bool m_hasFluent = false;                     // Segoe Fluent Icons (Windows 11); else Segoe MDL2 Assets

    ThemeColors m_theme = ThemeColors::Dark();
    HWND m_hwnd = nullptr;
    float m_dpi = 96.0f;
    float m_aiMaxScroll = 0.0f;
    struct AiToggle { D2D1_RECT_F rect; size_t message; int item; };   // content coordinates
    std::vector<AiToggle> m_aiToggles;
    float m_aiDy = 0.0f, m_aiViewTop = 0.0f, m_aiViewBottom = 0.0f;
    bool m_useGpu = false;
    bool m_glass = false;
    bool m_frame = true;

    // Christmas
    void SnowSurface(const std::wstring& key, const D2D1_RECT_F& r, const std::wstring& keyName = {}, int state = 0);
    void SnowScope(const wchar_t* scope) { m_snowScope = scope ? scope : L""; m_snowCap = 0; }   // names the keycaps drawn next
    void DrawFairyLights(float width, float t, bool twinkle);
    Snow::Field* m_snow = nullptr;
    std::wstring m_snowScope;
    int m_snowCap = 0;
    ID2D1BitmapRenderTarget* m_cacheTarget = nullptr;
    ID2D1RadialGradientBrush* m_bulbGlow[4] = {};
    D2D1_COLOR_F m_bulbColors[4] = {};
    ID2D1PathGeometry* m_wire = nullptr;
    float m_wireWidth = 0.0f;
};

} // namespace Wincast::UI
