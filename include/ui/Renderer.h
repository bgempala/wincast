#pragma once

#include "Types.h"
#include "ui/Theme.h"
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
    std::wstring status;      // "Starting Ollama", "Loading model"...
    bool generating = false;
    bool showCursor = true;
    int tick = 0;             // drives the animated dots
};

// ---- Settings panel -------------------------------------------------------------------------

enum class RowKind { Header, Note, Toggle, Choice, Number, Text, Button, Hotkey, AddHotkey, Capture };

struct SettingsRow {
    RowKind kind = RowKind::Note;
    int id = 0;               // identifies the setting this row edits
    std::wstring label;
    std::wstring value;       // current value / button caption / key chord
    std::wstring hint;        // second line (explanation or status)
    bool on = false;          // toggles
    bool enabled = true;
    int tone = 0;             // hint colour: 0 dim, 1 good, 2 warning, 3 error, 4 accent
    std::vector<std::wstring> options;  // Choice rows drawn as a segmented control (Theme: System / Light / Dark)
    int optionIndex = -1;               // the selected one
    bool selectable() const { return kind != RowKind::Header && kind != RowKind::Note && enabled; }
};

struct SettingsViewModel {
    std::wstring title = L"Settings";
    std::wstring page;                // big title above the rows: the tab, or "Shortcut" in the editor
    std::vector<std::wstring> tabs;
    int tab = 0;
    bool showTabs = true;
    std::vector<SettingsRow> rows;
    int selected = 0;
    float scroll = 0.0f;              // content scroll in DIPs
    bool editingText = false;         // selected Text row is being edited
    const Util::TextInput* input = nullptr;
    bool showCursor = true;
};

namespace SettingsLayout {
    constexpr float kSidebarW = 176.0f;
    constexpr float kHeaderH = 52.0f;
    constexpr float kTabH = 36.0f;
    constexpr float kPad = 10.0f;
    constexpr float kPageTitleH = 46.0f;
    constexpr float kSegmentW = 64.0f;
    constexpr float kControlInset = 14.0f;   // controls stop this far from the row's right edge

    inline float RowHeight(const SettingsRow& r) {
        switch (r.kind) {
            case RowKind::Header: return 38.0f;
            case RowKind::Note: return r.hint.empty() ? 32.0f : 46.0f;
            case RowKind::Hotkey: return 56.0f;
            default: return r.hint.empty() ? 50.0f : 60.0f;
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

    // Largest scroll offset used by the last DrawAiView call.
    float AiMaxScroll() const { return m_aiMaxScroll; }

    // Segoe Fluent Icons code point for a result (0 = none), exposed for tests.
    static wchar_t GlyphForEmoji(const std::wstring& emoji);

private:
    bool CreateDeviceIndependentResources();
    bool CreateDeviceResources(HWND hwnd);
    void DiscardDeviceResources();

    IDWriteTextFormat* MakeFormat(const wchar_t* family, DWRITE_FONT_WEIGHT weight, float size, bool wrap, bool ellipsis = false);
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
    bool m_hasFluent = false;                     // Segoe Fluent Icons (Windows 11); else Segoe MDL2 Assets

    ThemeColors m_theme = ThemeColors::Dark();
    HWND m_hwnd = nullptr;
    float m_dpi = 96.0f;
    float m_aiMaxScroll = 0.0f;
    bool m_useGpu = false;
    bool m_glass = false;
    bool m_frame = true;
};

} // namespace Wincast::UI
