#include "engine/OllamaClient.h"
#include "ui/Renderer.h"
#include "ui/PadVisuals.h"
#include "Config.h"
#include "engine/IconCache.h"
#include "engine/AiActions.h"
#include "engine/CloudAi.h"
#include "engine/TextTools.h"
#include "utils/StringUtil.h"
#include "Version.h"
#include <dxgiformat.h>
#include <algorithm>
#include <cmath>

#ifdef DrawText
#undef DrawText
#endif

namespace Wincast::UI {

namespace {

// Where AI questions go, said plainly: only Ollama on this PC keeps them here
std::wstring AiWhereLine() {
    const auto& cfg = Wincast::ConfigManager::Instance().GetConfig();
    if (cfg.aiProvider != L"ollama") return L"Questions go to your cloud AI provider (" + cfg.aiProvider + L")";
    if (Wincast::Engine::OllamaClient::IsLocalEndpoint(cfg.ollamaEndpoint)) return L"Everything runs on this PC through Ollama";
    return L"Questions go to the Ollama server at " + cfg.ollamaEndpoint;
}


// Segoe Fluent Icons code points (all checked against the font on Windows 11)
constexpr wchar_t kGlyphSearch = 0xE721;
constexpr wchar_t kGlyphSparkle = 0xF4A5;
constexpr wchar_t kGlyphBolt = 0xE945;
constexpr wchar_t kGlyphApps = 0xF0E2;
constexpr wchar_t kGlyphDocument = 0xE8A5;
constexpr wchar_t kGlyphFolder = 0xE8B7;
constexpr wchar_t kGlyphWindow = 0xE737;
constexpr wchar_t kGlyphCalculator = 0xE8EF;
constexpr wchar_t kGlyphMoney = 0xE8C7;
constexpr wchar_t kGlyphGlobe = 0xE774;
constexpr wchar_t kGlyphSettings = 0xE713;
constexpr wchar_t kGlyphChevronLeft = 0xE76B;
constexpr wchar_t kGlyphChevronRight = 0xE76C;
constexpr wchar_t kGlyphChevronDownSmall = 0xE70D;
constexpr wchar_t kGlyphVolume = 0xE767;
constexpr wchar_t kGlyphStopSquare = 0xE71A;
constexpr wchar_t kGlyphCheck = 0xE73E;
constexpr wchar_t kGlyphCancel = 0xE711;
constexpr wchar_t kGlyphAdd = 0xE710;
constexpr wchar_t kGlyphOpen = 0xE8A7;
constexpr wchar_t kGlyphShowInFolder = 0xE8DA;
constexpr wchar_t kGlyphAdmin = 0xE7EF;
constexpr wchar_t kGlyphCopy = 0xE8C8;
constexpr wchar_t kGlyphKeyboard = 0xE765;
constexpr wchar_t kGlyphInfo = 0xE946;
constexpr wchar_t kGlyphPen = 0xE70F;
constexpr wchar_t kGlyphReturn = 0xE751;
constexpr wchar_t kGlyphChat = 0xE8BD;
constexpr wchar_t kGlyphDelete = 0xE74D;
constexpr wchar_t kGlyphWarning = 0xE7BA;

template <class T>
void SafeRelease(T** ppT) {
    if (*ppT) {
        (*ppT)->Release();
        *ppT = nullptr;
    }
}

struct Block {
    bool code = false;
    std::wstring lang;
    std::wstring text;
};

// Light markdown cleanup for prose: **bold** markers, "# " headings, "- " bullets.
std::wstring CleanProse(const std::wstring& in) {
    std::wstring s = in;
    for (size_t p; (p = s.find(L"**")) != std::wstring::npos;) s.erase(p, 2);

    std::wstring out;
    out.reserve(s.size());
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t nl = s.find(L'\n', pos);
        std::wstring line = s.substr(pos, nl == std::wstring::npos ? std::wstring::npos : nl - pos);

        size_t i = 0;
        while (i < line.size() && line[i] == L'#') ++i;
        if (i > 0 && i < line.size() && line[i] == L' ') line.erase(0, i + 1);

        size_t indent = 0;
        while (indent < line.size() && line[indent] == L' ') ++indent;
        if (indent + 1 < line.size() && (line[indent] == L'-' || line[indent] == L'*') && line[indent + 1] == L' ') {
            line.replace(indent, 1, L"•");
        }

        out += line;
        if (nl == std::wstring::npos) break;
        out += L'\n';
        pos = nl + 1;
    }
    return out;
}

std::vector<Block> SplitBlocks(const std::wstring& s) {
    std::vector<Block> blocks;
    size_t pos = 0;
    auto pushText = [&](const std::wstring& t) {
        std::wstring trimmed = Util::TrimW(CleanProse(t));
        if (!trimmed.empty()) blocks.push_back({ false, L"", trimmed });
    };

    while (pos < s.size()) {
        size_t open = s.find(L"```", pos);
        if (open == std::wstring::npos) {
            pushText(s.substr(pos));
            break;
        }
        if (open > pos) pushText(s.substr(pos, open - pos));

        size_t langEnd = s.find(L'\n', open + 3);
        std::wstring lang = Util::TrimW(s.substr(open + 3, (langEnd == std::wstring::npos ? s.size() : langEnd) - open - 3));
        size_t codeStart = (langEnd == std::wstring::npos) ? s.size() : langEnd + 1;
        size_t close = s.find(L"```", codeStart);
        std::wstring code = (close == std::wstring::npos) ? s.substr(codeStart) : s.substr(codeStart, close - codeStart);
        while (!code.empty() && (code.back() == L'\n' || code.back() == L'\r')) code.pop_back();
        if (!code.empty()) blocks.push_back({ true, lang, code });
        if (close == std::wstring::npos) break;
        pos = close + 3;
    }
    return blocks;
}

D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) {
    c.a = a;
    return c;
}

std::vector<std::wstring> SplitChord(const std::wstring& chord) {
    std::vector<std::wstring> parts;
    size_t start = 0;
    while (true) {
        size_t plus = chord.find(L'+', start);
        if (plus == std::wstring::npos || plus + 1 >= chord.size() || plus == start) {
            parts.push_back(chord.substr(start));
            break;
        }
        parts.push_back(chord.substr(start, plus - start));
        start = plus + 1;
    }
    return parts;
}

// A value that reads as a key chord ("Alt+Shift+W", "Win") is drawn as keycaps.
bool LooksLikeChord(const std::wstring& v) {
    if (v == L"Win") return true;
    if (v.empty() || v.size() > 30 || v.find(L' ') != std::wstring::npos) return false;
    return v.find(L'+') != std::wstring::npos && v.front() != L'+';
}

// The kind label at the right of a result row, in plain words.
std::wstring KindLabel(const SearchResultItem& item) {
    const std::wstring& a = item.accessory;
    if (a == L"App") return L"Application";
    if (a == L"File (Everything)") return L"File";
    if (a == L"Web Search") return L"Web";
    if (a == L"AI") return L"Ask AI";
    if (a == L"System" && item.type == ItemType::Application) return L"Setting";
    if (a == L"Settings") return L"Setting";
    return a;
}

wchar_t GlyphForAction(ActionType t) {
    switch (t) {
        case ActionType::Open: return kGlyphOpen;
        case ActionType::OpenFolder: return kGlyphShowInFolder;
        case ActionType::RunAsAdmin: return kGlyphAdmin;
        case ActionType::CopyResult:
        case ActionType::CopyPath:
        case ActionType::CopyFullExpression: return kGlyphCopy;
        case ActionType::WebSearch: return kGlyphGlobe;
        case ActionType::AskAi: return kGlyphSparkle;
        case ActionType::Close: return kGlyphCancel;
        case ActionType::Delete: return kGlyphDelete;
    }
    return kGlyphOpen;
}

wchar_t GlyphForTab(const std::wstring& tab) {
    if (tab == L"General") return kGlyphSettings;
    if (tab == L"Appearance") return static_cast<wchar_t>(0xE790);   // Color
    if (tab == L"Search") return kGlyphSearch;
    if (tab == L"AI") return kGlyphSparkle;
    if (tab == L"Clipboard") return static_cast<wchar_t>(0xE77F);    // Paste
    if (tab == L"Snippets") return static_cast<wchar_t>(0xE943);     // Code
    if (tab == L"Writing tools") return kGlyphPen;
    if (tab == L"Windows") return kGlyphWindow;
    if (tab == L"Screen text") return static_cast<wchar_t>(0xE8B3);  // SelectAll
    if (tab == L"Shortcuts") return kGlyphKeyboard;
    if (tab == L"Controller") return static_cast<wchar_t>(0xE7FC);   // Game
    if (tab == L"Wheel") return static_cast<wchar_t>(0xEB05);        // PieSingle
    if (tab == L"About") return kGlyphInfo;
    // First-run welcome steps
    if (tab == L"Open") return kGlyphKeyboard;
    if (tab == L"Privacy") return static_cast<wchar_t>(0xE72E);   // Lock
    if (tab == L"Finish") return static_cast<wchar_t>(0xE73E);    // CheckMark
    return kGlyphSettings;
}

} // namespace

wchar_t Renderer::GlyphForEmoji(const std::wstring& emojiIn) {
    std::wstring emoji;
    for (wchar_t c : emojiIn) {
        if (c != 0xFE0F && c != 0x200D) emoji += c;
    }
    struct Map { const wchar_t* emoji; wchar_t glyph; };
    static const Map kMap[] = {
        { L"🚀", kGlyphApps }, { L"⚙", kGlyphSettings }, { L"🌐", kGlyphGlobe }, { L"✨", kGlyphSparkle },
        { L"📁", kGlyphFolder }, { L"📂", 0xE838 }, { L"📄", kGlyphDocument }, { L"🧮", kGlyphCalculator },
        { L"💱", kGlyphMoney }, { L"🔎", kGlyphSearch }, { L"🪟", kGlyphWindow }, { L"📋", 0xE77F },
        { L"⏻", 0xE7E8 }, { L"🌙", 0xE708 }, { L"😴", 0xE708 }, { L"🎤", 0xE720 }, { L"🎨", 0xE790 },
        { L"🎭", 0xE76E }, { L"👤", 0xE77B }, { L"💡", 0xEA80 }, { L"💽", 0xEDA2 }, { L"💾", 0xE74E },
        { L"📈", 0xEAFC }, { L"📊", 0xE9D2 }, { L"📐", 0xE740 }, { L"📜", 0xE7C3 }, { L"📝", 0xE8FD },
        { L"📦", 0xE7B8 }, { L"📶", 0xE701 }, { L"📷", 0xE722 }, { L"🔄", 0xE72C }, { L"🔊", 0xE767 },
        { L"🔋", 0xE83F }, { L"🔒", 0xE72E }, { L"🔔", 0xEA8F }, { L"🔢", kGlyphCalculator }, { L"🔧", 0xE90F },
        { L"🕒", 0xE823 }, { L"🚪", 0xF3B1 }, { L"🧩", 0xEA86 }, { L"⌨", kGlyphKeyboard }, { L"⬆", 0xE898 },
        { L"▬", 0xE921 }, { L"¶", 0xE8E4 }, { L"✂", 0xE8C6 }, { L"✉", 0xE715 }, { L"✍", kGlyphPen },
        { L"✅", 0xE930 }, { L"⚡", kGlyphBolt }, { L"⭐", 0xE734 },
        { L"🐞", 0xEBE8 }, { L"❓", 0xE897 }, { L"⚠", 0xE7BA }, { L"💬", 0xE8BD },
    };
    for (const auto& m : kMap) {
        if (emoji == m.emoji) return m.glyph;
    }
    return 0;
}

wchar_t Renderer::GlyphFor(const SearchResultItem& item) const {
    if (item.type == ItemType::Emoji) return 0;   // the emoji itself, in colour (not a matching icon)
    wchar_t g = GlyphForEmoji(item.iconGlyph);
    if (!g) {
        switch (item.type) {
            case ItemType::Application: g = kGlyphApps; break;
            case ItemType::File: g = item.isFolder ? kGlyphFolder : kGlyphDocument; break;
            case ItemType::WindowAction: g = kGlyphWindow; break;
            case ItemType::MathResult: g = kGlyphCalculator; break;
            case ItemType::CurrencyResult: g = kGlyphMoney; break;
            case ItemType::WebSearchResult: g = kGlyphGlobe; break;
            case ItemType::OllamaPrompt: g = kGlyphSparkle; break;
            case ItemType::SystemCommand: g = kGlyphSettings; break;
            case ItemType::AiChat: g = kGlyphChat; break;
        }
    }
    // Windows 10's Segoe MDL2 Assets has none of the newer Fluent-only symbols
    if (!m_hasFluent && g >= 0xF000) g = kGlyphBolt;
    return g;
}

Renderer::Renderer() {}

Renderer::~Renderer() {
    Cleanup();
}

IDWriteTextFormat* Renderer::MakeFormat(const wchar_t* family, DWRITE_FONT_WEIGHT weight, float size, bool wrap, bool ellipsis) {
    IDWriteTextFormat* fmt = nullptr;
    m_pDWriteFactory->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &fmt);
    if (!fmt) return nullptr;
    fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (ellipsis) {
        IDWriteInlineObject* sign = nullptr;
        if (SUCCEEDED(m_pDWriteFactory->CreateEllipsisTrimmingSign(fmt, &sign)) && sign) {
            DWRITE_TRIMMING trimming = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            fmt->SetTrimming(&trimming, sign);
            sign->Release();
        }
    }
    return fmt;
}

void Renderer::SetChatTextScale(float scale) {
    scale = std::clamp(scale, 0.8f, 1.4f);
    if (std::fabs(scale - m_chatScale) < 0.001f) return;
    m_chatScale = scale;
    if (!m_pDWriteFactory || !m_fmtAiText || !m_fmtCode) return;   // made with this scale when they are created
    IDWriteTextFormat* text = MakeFormat(m_textFamily, DWRITE_FONT_WEIGHT_REGULAR, 14.0f * scale, true);
    IDWriteTextFormat* code = MakeFormat(m_monoFamily, DWRITE_FONT_WEIGHT_REGULAR, 12.5f * scale, true);
    if (!text || !code) {
        if (text) text->Release();
        if (code) code->Release();
        return;
    }
    text->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 21.0f * scale, 16.0f * scale);
    code->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 19.0f * scale, 14.5f * scale);
    m_fmtAiText->Release();
    m_fmtCode->Release();
    m_fmtAiText = text;
    m_fmtCode = code;
}

bool Renderer::CreateDeviceIndependentResources() {
    if (m_pD2DFactory && m_pDWriteFactory && m_fmtSearch) return true;

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &m_pD2DFactory);
    if (FAILED(hr)) return false;

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&m_pDWriteFactory));
    if (FAILED(hr)) return false;

    // Windows 11's variable UI font (Text for body, Display for the big query); fall back to Segoe UI.
    const wchar_t* family = L"Segoe UI";
    const wchar_t* display = L"Segoe UI";
    const wchar_t* icons = L"Segoe MDL2 Assets";
    const wchar_t* mono = L"Consolas";
    {
        IDWriteFontCollection* fonts = nullptr;
        if (SUCCEEDED(m_pDWriteFactory->GetSystemFontCollection(&fonts)) && fonts) {
            auto has = [&](const wchar_t* name) {
                UINT32 index = 0;
                BOOL exists = FALSE;
                return SUCCEEDED(fonts->FindFamilyName(name, &index, &exists)) && exists;
            };
            if (has(L"Segoe UI Variable Text")) family = L"Segoe UI Variable Text";
            if (has(L"Segoe UI Variable Display")) display = L"Segoe UI Variable Display";
            else display = family;
            if (has(L"Segoe Fluent Icons")) { icons = L"Segoe Fluent Icons"; m_hasFluent = true; }
            if (has(L"Cascadia Mono")) mono = L"Cascadia Mono";
            fonts->Release();
        }
    }

    m_fmtSearch     = MakeFormat(display, DWRITE_FONT_WEIGHT_REGULAR, 22.0f, false);
    m_fmtTitle      = MakeFormat(family, DWRITE_FONT_WEIGHT_REGULAR, 14.0f, false, true);
    m_fmtSub        = MakeFormat(family, DWRITE_FONT_WEIGHT_REGULAR, 12.5f, false, true);
    m_fmtBadge      = MakeFormat(family, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.0f, false);
    m_fmtFooter     = MakeFormat(family, DWRITE_FONT_WEIGHT_REGULAR, 12.0f, false, true);
    m_fmtSection    = MakeFormat(family, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f, false, true);
    m_fmtIcon       = MakeFormat(L"Segoe UI Emoji", DWRITE_FONT_WEIGHT_REGULAR, 17.0f, false);
    m_fmtGlyph      = MakeFormat(icons, DWRITE_FONT_WEIGHT_REGULAR, 17.0f, false);
    m_fmtGlyphSmall = MakeFormat(icons, DWRITE_FONT_WEIGHT_REGULAR, 15.0f, false);
    m_fmtGlyphTiny  = MakeFormat(icons, DWRITE_FONT_WEIGHT_REGULAR, 9.0f, false);
    m_fmtGlyphKey   = MakeFormat(icons, DWRITE_FONT_WEIGHT_REGULAR, 12.0f, false);
    m_fmtGlyphLarge = MakeFormat(icons, DWRITE_FONT_WEIGHT_REGULAR, 26.0f, false);
    m_textFamily = family;
    m_monoFamily = mono;
    m_fmtAiText     = MakeFormat(family, DWRITE_FONT_WEIGHT_REGULAR, 14.0f * m_chatScale, true);
    m_fmtAiHeader   = MakeFormat(display, DWRITE_FONT_WEIGHT_SEMI_BOLD, 15.0f, false, true);
    m_fmtAiLabel    = MakeFormat(family, DWRITE_FONT_WEIGHT_REGULAR, 11.5f, false, true);
    m_fmtPage       = MakeFormat(display, DWRITE_FONT_WEIGHT_SEMI_BOLD, 22.0f, false, true);
    m_fmtCode       = MakeFormat(mono, DWRITE_FONT_WEIGHT_REGULAR, 12.5f * m_chatScale, true);
    m_fmtInput      = MakeFormat(family, DWRITE_FONT_WEIGHT_REGULAR, 14.0f, false);
    m_fmtSubWrap    = MakeFormat(family, DWRITE_FONT_WEIGHT_REGULAR, 12.5f, true, true);
    m_fmtHeroTitle  = MakeFormat(display, DWRITE_FONT_WEIGHT_SEMI_BOLD, 17.0f, false, true);
    m_fmtGlyphHero  = MakeFormat(icons, DWRITE_FONT_WEIGHT_REGULAR, 21.0f, false);

    IDWriteTextFormat* all[] = { m_fmtSearch, m_fmtTitle, m_fmtSub, m_fmtBadge, m_fmtFooter, m_fmtSection, m_fmtIcon, m_fmtGlyph,
                                 m_fmtGlyphSmall, m_fmtGlyphTiny, m_fmtGlyphKey, m_fmtGlyphLarge, m_fmtAiText, m_fmtAiHeader, m_fmtAiLabel,
                                 m_fmtPage, m_fmtCode, m_fmtInput, m_fmtSubWrap, m_fmtHeroTitle, m_fmtGlyphHero };
    for (IDWriteTextFormat* f : all) {
        if (!f) return false;
    }

    // Single-line text sits vertically centred in its layout box
    for (IDWriteTextFormat* f : { m_fmtSearch, m_fmtTitle, m_fmtSub, m_fmtBadge, m_fmtFooter, m_fmtSection, m_fmtInput,
                                  m_fmtAiHeader, m_fmtAiLabel, m_fmtPage, m_fmtHeroTitle }) {
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    for (IDWriteTextFormat* f : { m_fmtIcon, m_fmtGlyph, m_fmtGlyphSmall, m_fmtGlyphTiny, m_fmtGlyphKey, m_fmtGlyphLarge, m_fmtBadge, m_fmtGlyphHero }) {
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    // Comfortable line height for reading answers and code
    m_fmtAiText->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 21.0f * m_chatScale, 16.0f * m_chatScale);
    m_fmtCode->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 19.0f * m_chatScale, 14.5f * m_chatScale);
    // Settings hints wrap onto fixed-height lines, so a row's height follows its line count exactly
    m_fmtSubWrap->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, SettingsLayout::kHintLineH, 13.0f);
    m_fmtSubWrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    RegisterSettingsMeasure();
    return true;
}

bool Renderer::CreateDeviceResources(HWND hwnd) {
    if (m_pRenderTarget) return true;
    if (m_externalTarget || !hwnd) return false;

    RECT rc;
    GetClientRect(hwnd, &rc);
    D2D1_SIZE_U size = D2D1::SizeU(std::max<LONG>(1, rc.right - rc.left), std::max<LONG>(1, rc.bottom - rc.top));

    // Over the frosted backdrop the window needs real per-pixel alpha
    D2D1_PIXEL_FORMAT pixelFormat = m_glass ? D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)
                                            : D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_IGNORE);
    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        m_useGpu ? D2D1_RENDER_TARGET_TYPE_DEFAULT : D2D1_RENDER_TARGET_TYPE_SOFTWARE, pixelFormat, m_dpi, m_dpi);
    D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(hwnd, size);

    HRESULT hr = m_pD2DFactory->CreateHwndRenderTarget(rtProps, hwndProps, &m_pHwndTarget);
    if (FAILED(hr)) return false;
    m_pRenderTarget = m_pHwndTarget;
    // ClearType needs an opaque background; over glass, text is smoothed in greyscale
    if (m_glass) m_pRenderTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    m_pRenderTarget->CreateSolidColorBrush(m_theme.text, &m_pBrush);
    return m_pBrush != nullptr;
}

void Renderer::DiscardDeviceResources() {
    for (auto& [id, bmp] : m_iconBitmaps) SafeRelease(&bmp);
    m_iconBitmaps.clear();
    SafeRelease(&m_pBrush);
    DropCache();
    for (auto& glow : m_bulbGlow) SafeRelease(&glow);
    if (!m_externalTarget) {
        SafeRelease(&m_pRenderTarget);
        m_pHwndTarget = nullptr;
    }
}

bool Renderer::Initialize(HWND hwnd) {
    m_hwnd = hwnd;
    if (!CreateDeviceIndependentResources()) return false;
    return CreateDeviceResources(hwnd);
}

bool Renderer::InitializeResources() {
    return CreateDeviceIndependentResources();
}

void Renderer::AttachTarget(ID2D1RenderTarget* target) {
    for (auto& [id, bmp] : m_iconBitmaps) SafeRelease(&bmp);
    m_iconBitmaps.clear();
    SafeRelease(&m_pBrush);
    DropCache();
    for (auto& glow : m_bulbGlow) SafeRelease(&glow);
    SafeRelease(&m_pRenderTarget);
    m_pHwndTarget = nullptr;
    m_externalTarget = true;
    m_pRenderTarget = target;
    if (target) {
        target->AddRef();
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->CreateSolidColorBrush(m_theme.text, &m_pBrush);
    }
}

void Renderer::Cleanup() {
    for (auto& [id, bmp] : m_iconBitmaps) SafeRelease(&bmp);
    m_iconBitmaps.clear();
    SafeRelease(&m_pBrush);
    DropCache();
    for (auto& glow : m_bulbGlow) SafeRelease(&glow);
    SafeRelease(&m_wire);
    SafeRelease(&m_pRenderTarget);
    m_pHwndTarget = nullptr;
    m_externalTarget = false;
    for (IDWriteTextFormat** f : { &m_fmtSearch, &m_fmtTitle, &m_fmtSub, &m_fmtBadge, &m_fmtFooter, &m_fmtSection, &m_fmtIcon,
                                   &m_fmtGlyph, &m_fmtGlyphSmall, &m_fmtGlyphTiny, &m_fmtGlyphKey, &m_fmtGlyphLarge, &m_fmtAiText, &m_fmtAiHeader,
                                   &m_fmtAiLabel, &m_fmtPage, &m_fmtCode, &m_fmtInput, &m_fmtSubWrap, &m_fmtHeroTitle, &m_fmtGlyphHero }) {
        SafeRelease(f);
    }
    if (SettingsLayout::Measure().ctx == this) SettingsLayout::Measure() = {};
    if (SettingsLayout::ControlWidth().ctx == this) SettingsLayout::ControlWidth() = {};
    m_hintLines.clear();
    SafeRelease(&m_pDWriteFactory);
    SafeRelease(&m_pD2DFactory);
}

void Renderer::Resize(UINT widthPx, UINT heightPx) {
    if (m_pHwndTarget && widthPx > 0 && heightPx > 0) {
        m_pHwndTarget->Resize(D2D1::SizeU(widthPx, heightPx));
    }
}

void Renderer::SetDpi(float dpi) {
    m_dpi = dpi;
    DropCache();   // made at the old DPI
    if (m_pRenderTarget) m_pRenderTarget->SetDpi(dpi, dpi);
}

void Renderer::SetTheme(const ThemeColors& theme) {
    m_theme = theme;
}

D2D1_SIZE_F Renderer::GetSize() const {
    return m_pRenderTarget ? m_pRenderTarget->GetSize() : D2D1::SizeF(0, 0);
}

void Renderer::BeginDraw() {
    CreateDeviceResources(m_hwnd);
    if (m_pRenderTarget) {
        m_pRenderTarget->BeginDraw();
    }
}

HRESULT Renderer::EndDraw() {
    if (!m_pRenderTarget) return S_OK;
    HRESULT hr = m_pRenderTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        DiscardDeviceResources();
    }
    return hr;
}

// ---- Helpers --------------------------------------------------------------------------------

ID2D1SolidColorBrush* Renderer::Brush(const D2D1_COLOR_F& color) {
    m_pBrush->SetColor(color);
    return m_pBrush;
}

void Renderer::Text(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, const D2D1_COLOR_F& color) {
    if (s.empty() || rect.right <= rect.left) return;
    m_pRenderTarget->DrawText(s.c_str(), static_cast<UINT32>(s.length()), fmt, rect, Brush(color), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Renderer::Glyph(wchar_t glyph, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, const D2D1_COLOR_F& color) {
    if (!glyph) return;
    m_pRenderTarget->DrawText(&glyph, 1, fmt, rect, Brush(color), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float Renderer::TextWidth(const std::wstring& s, IDWriteTextFormat* fmt) {
    if (s.empty()) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(m_pDWriteFactory->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.length()), fmt, 4000.0f, 100.0f, &layout)) || !layout) {
        return static_cast<float>(s.length()) * 7.0f;
    }
    DWRITE_TEXT_METRICS tm = {};
    layout->GetMetrics(&tm);
    layout->Release();
    return tm.widthIncludingTrailingWhitespace;
}

void Renderer::FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& fill) {
    m_pRenderTarget->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), Brush(fill));
}

void Renderer::StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& stroke) {
    D2D1_RECT_F inset = D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f);
    m_pRenderTarget->DrawRoundedRectangle(D2D1::RoundedRect(inset, radius, radius), Brush(stroke), 1.0f);
}

void Renderer::Shadow(const D2D1_RECT_F& r, float radius) {
    for (int i = 4; i >= 1; --i) {
        const float grow = static_cast<float>(i) * 2.5f;
        FillRound(D2D1::RectF(r.left - grow, r.top - grow + 4.0f, r.right + grow, r.bottom + grow + 4.0f), radius + grow, m_theme.shadow);
    }
}

float Renderer::DrawKeycaps(const std::wstring& chord, float rightX, float cy) {
    std::vector<std::wstring> parts = SplitChord(chord);
    float x = rightX;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        const bool enter = *it == L"↵";   // the text arrow is tiny at this size: use the icon font's return key
        const float w = enter ? 22.0f : std::max(20.0f, TextWidth(*it, m_fmtBadge) + 12.0f);
        D2D1_RECT_F r = D2D1::RectF(x - w, cy - 10.0f, x, cy + 10.0f);
        FillRound(r, 4.0f, m_theme.keycapBg);
        if (!m_snowScope.empty()) SnowSurface(m_snowScope + L":" + std::to_wstring(m_snowCap++) + L":" + *it, r, *it);
        if (enter) Glyph(kGlyphReturn, m_fmtGlyphKey, r, m_theme.keycapText);
        else Text(*it, m_fmtBadge, r, m_theme.keycapText);
        x -= w + 3.0f;
    }
    return x + 3.0f;
}

void Renderer::DrawTextField(const Util::TextInput& input, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect,
                             const std::wstring& placeholder, bool showCursor) {
    const float availW = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    const std::wstring& text = input.Text();

    if (m_snow && m_snow->InLayout()) m_snow->SetCaret(rect.left + 1.0f, rect.top + h / 2.0f);   // typing blows from here
    if (text.empty()) {
        Text(placeholder, fmt, rect, m_theme.placeholder);
        if (showCursor) {
            const float half = fmt == m_fmtSearch ? 12.0f : 9.0f;
            m_pRenderTarget->DrawLine(D2D1::Point2F(rect.left + 1.0f, rect.top + h / 2 - half),
                                      D2D1::Point2F(rect.left + 1.0f, rect.top + h / 2 + half), Brush(m_theme.accent), 1.6f);
        }
        return;
    }

    IDWriteTextLayout* layout = nullptr;
    if (FAILED(m_pDWriteFactory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.length()), fmt, 20000.0f, h, &layout)) || !layout) {
        Text(text, fmt, rect, m_theme.text);
        return;
    }

    float caretX = 0, caretY = 0;
    DWRITE_HIT_TEST_METRICS caretMetrics = {};
    layout->HitTestTextPosition(static_cast<UINT32>(std::min(input.Cursor(), text.length())), FALSE, &caretX, &caretY, &caretMetrics);

    // Scroll horizontally so the caret stays visible
    float scroll = std::max(0.0f, caretX - (availW - 8.0f));
    const float originX = rect.left - scroll;
    if (m_snow && m_snow->InLayout()) m_snow->SetCaret(originX + caretX, rect.top + h / 2.0f);

    m_pRenderTarget->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (input.HasSelection()) {
        auto [s, e] = input.Selection();
        UINT32 count = 0;
        layout->HitTestTextRange(static_cast<UINT32>(s), static_cast<UINT32>(e - s), 0, 0, nullptr, 0, &count);
        if (count > 0) {
            std::vector<DWRITE_HIT_TEST_METRICS> ranges(count);
            layout->HitTestTextRange(static_cast<UINT32>(s), static_cast<UINT32>(e - s), 0, 0, ranges.data(), count, &count);
            for (UINT32 i = 0; i < count; ++i) {
                D2D1_RECT_F r = D2D1::RectF(originX + ranges[i].left, rect.top + ranges[i].top,
                                            originX + ranges[i].left + ranges[i].width, rect.top + ranges[i].top + ranges[i].height);
                m_pRenderTarget->FillRectangle(r, Brush(m_theme.selectionBg));
            }
        }
    }

    m_pRenderTarget->DrawTextLayout(D2D1::Point2F(originX, rect.top), layout, Brush(m_theme.text));

    if (showCursor && !input.HasSelection()) {
        float cy0 = rect.top + caretY + 1.0f;
        float cy1 = cy0 + (caretMetrics.height > 0 ? caretMetrics.height - 2.0f : 22.0f);
        m_pRenderTarget->DrawLine(D2D1::Point2F(originX + caretX + 0.5f, cy0), D2D1::Point2F(originX + caretX + 0.5f, cy1), Brush(m_theme.accent), 1.6f);
    }

    m_pRenderTarget->PopAxisAlignedClip();
    layout->Release();
}

ID2D1Bitmap* Renderer::IconFor(const SearchResultItem& item) {
    auto it = m_iconBitmaps.find(item.id);
    if (it != m_iconBitmaps.end()) return it->second;

    auto icon = Engine::IconCache::Instance().Get(item);
    if (!icon || icon->width <= 0) return nullptr; // still loading (or no icon): try again next frame

    ID2D1Bitmap* bmp = nullptr;
    m_pRenderTarget->CreateBitmap(
        D2D1::SizeU(icon->width, icon->height), icon->bgra.data(), icon->width * 4,
        D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
        &bmp);
    if (m_iconBitmaps.size() > 400) {
        for (auto& [id, b] : m_iconBitmaps) SafeRelease(&b);
        m_iconBitmaps.clear();
    }
    m_iconBitmaps[item.id] = bmp;
    return bmp;
}

// ---- Search view ----------------------------------------------------------------------------

void Renderer::DrawBackground(float width, float height) {
    if (!m_pRenderTarget) return;
    if (m_glass) {
        m_pRenderTarget->Clear(D2D1::ColorF(0, 0, 0, 0));
        m_pRenderTarget->FillRectangle(D2D1::RectF(0, 0, width, height), Brush(m_theme.windowTint));
    } else {
        m_pRenderTarget->Clear(m_theme.windowBg);
    }
    if (m_frame) {
        m_pRenderTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, width - 0.5f, height - 0.5f), Brush(m_theme.border), 1.0f);
    }
}

void Renderer::DrawSearchBar(const Util::TextInput& query, bool showCursor, float width, bool showDivider, const std::wstring& chip,
                             const std::wstring& placeholder) {
    Glyph(kGlyphSearch, m_fmtGlyph, D2D1::RectF(16.0f, 0.0f, 42.0f, Layout::kBarHeight), m_theme.placeholder);

    float rightEdge = width - 22.0f;
    if (!chip.empty()) {
        const float chipW = TextWidth(chip, m_fmtFooter) + 20.0f;
        D2D1_RECT_F chipRect = D2D1::RectF(width - 18.0f - chipW, Layout::kBarHeight / 2 - 12.0f, width - 18.0f, Layout::kBarHeight / 2 + 12.0f);
        FillRound(chipRect, 12.0f, WithAlpha(m_theme.accent, m_theme.dark ? 0.16f : 0.12f));
        SnowSurface(L"chip", D2D1::RectF(chipRect.left + 4.0f, chipRect.top, chipRect.right - 4.0f, chipRect.bottom));
        m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(chip, m_fmtFooter, chipRect, m_theme.accent);
        m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        rightEdge = chipRect.left - 12.0f;
    }

    D2D1_RECT_F field = D2D1::RectF(52.0f, 8.0f, rightEdge, Layout::kBarHeight - 8.0f);
    DrawTextField(query, m_fmtSearch, field, placeholder.empty() ? std::wstring(L"Search apps, files, math, currency… or type /ai") : placeholder, showCursor);

    if (showDivider) {
        m_pRenderTarget->DrawLine(D2D1::Point2F(0, Layout::kBarHeight - 0.5f), D2D1::Point2F(width, Layout::kBarHeight - 0.5f), Brush(m_theme.hairline), 1.0f);
        SnowSurface(L"divider", D2D1::RectF(0.0f, Layout::kBarHeight - 0.5f, width, Layout::kBarHeight));
    }
}

void Renderer::DrawSectionLabel(const std::wstring& text, float x, float top, float right) {
    Text(text, m_fmtSection, D2D1::RectF(x, top + 9.0f, right, top + Layout::kSectionHeight - 1.0f), m_theme.textFaint);
}

void Renderer::DrawResultRow(const SearchResultItem& item, const D2D1_RECT_F& rect, bool isSelected, bool isHovered, const std::wstring& hint) {
    if (isSelected) {
        FillRound(rect, 6.0f, m_theme.rowSelected);
        SnowSurface(L"sel", rect);   // the same key wherever the selection goes: its snow rides along
    } else if (isHovered) {
        FillRound(rect, 6.0f, m_theme.rowHover);
    }

    const float cy = (rect.top + rect.bottom) / 2.0f;
    const float iconSize = 24.0f;
    const float iconX = rect.left + 12.0f;
    D2D1_RECT_F iconRect = D2D1::RectF(iconX, cy - iconSize / 2, iconX + iconSize, cy + iconSize / 2);

    if (ID2D1Bitmap* bmp = IconFor(item)) {
        m_pRenderTarget->DrawBitmap(bmp, iconRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else if (wchar_t g = GlyphFor(item)) {
        const bool ai = g == kGlyphSparkle || item.type == ItemType::OllamaPrompt;
        Glyph(g, m_fmtGlyph, iconRect, ai ? m_theme.accent : m_theme.icon);
    } else {
        std::wstring glyph = item.iconGlyph.empty() ? L"⚡" : item.iconGlyph;
        // A symbol (↔, ✓) is drawn in the text colour: some also exist as colour emoji, which would look like icons
        const bool symbol = item.type == ItemType::Emoji && item.accessory == L"Symbol";
        m_pRenderTarget->DrawText(glyph.c_str(), static_cast<UINT32>(glyph.length()), m_fmtIcon, iconRect,
                                  Brush(m_theme.text), symbol ? D2D1_DRAW_TEXT_OPTIONS_NONE : D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }

    const float textX = iconX + iconSize + 12.0f;
    float rightLimit = rect.right - 12.0f;

    if (isSelected && !hint.empty()) {
        SnowScope(L"sel");
        float capsLeft = DrawKeycaps(L"↵", rightLimit, cy);
        SnowScope(nullptr);
        float w = TextWidth(hint, m_fmtFooter);
        Text(hint, m_fmtFooter, D2D1::RectF(capsLeft - 8.0f - w, rect.top, capsLeft - 7.0f, rect.bottom), m_theme.hintText);
        rightLimit = capsLeft - 8.0f - w - 16.0f;
    } else if (item.accessory == L"▸") {
        Glyph(kGlyphChevronRight, m_fmtGlyphTiny, D2D1::RectF(rightLimit - 14.0f, rect.top, rightLimit, rect.bottom), m_theme.textFaint);
        rightLimit -= 30.0f;
    } else if (LooksLikeChord(item.accessory)) {
        rightLimit = DrawKeycaps(item.accessory, rightLimit, cy) - 14.0f;
    } else if (!item.accessory.empty()) {
        const std::wstring label = KindLabel(item);
        float w = TextWidth(label, m_fmtFooter);
        Text(label, m_fmtFooter, D2D1::RectF(rightLimit - w - 1.0f, rect.top, rightLimit + 1.0f, rect.bottom), m_theme.textFaint);
        rightLimit -= w + 16.0f;
    }

    // Title, then the subtitle on the same line in a quieter colour
    const float avail = std::max(40.0f, rightLimit - textX);
    const float titleW = std::min(avail, TextWidth(item.title, m_fmtTitle) + 1.0f);
    Text(item.title, m_fmtTitle, D2D1::RectF(textX, rect.top, textX + titleW, rect.bottom), m_theme.text);
    const float subX = textX + titleW + 10.0f;
    if (!item.subtitle.empty() && rightLimit - subX > 40.0f) {
        Text(item.subtitle, m_fmtSub, D2D1::RectF(subX, rect.top + 1.0f, rightLimit, rect.bottom + 1.0f), m_theme.textDim);
    }
}

void Renderer::DrawFooter(const std::wstring& status, const std::vector<FooterPill>& pills, float y, float width) {
    if (!m_pRenderTarget) return;

    const float h = Layout::kFooterHeight;
    const float cy = y + h / 2.0f;
    m_pRenderTarget->DrawLine(D2D1::Point2F(0, y + 0.5f), D2D1::Point2F(width, y + 0.5f), Brush(m_theme.hairline), 1.0f);
    SnowSurface(L"footer", D2D1::RectF(0.0f, y + 0.5f, width, y + h));

    // A status that doesn't fit is never cut to "AI ca…": the leftmost (least important) hints give way first,
    // keeping at least two. Width of the hints = keycaps + label + separators, measured the way they are drawn.
    auto KeycapsWidth = [&](const std::wstring& chord) {   // as DrawKeycaps lays them out
        float w = 0.0f;
        for (const auto& part : SplitChord(chord))
            w += (part == L"↵" ? 22.0f : std::max(20.0f, TextWidth(part, m_fmtBadge) + 12.0f)) + 3.0f;
        return std::max(0.0f, w - 3.0f);
    };
    auto pillsWidth = [&](size_t first) {
        float w = 0.0f;
        for (size_t i = first; i < pills.size(); ++i) {
            w += KeycapsWidth(pills[i].key) + 7.0f + TextWidth(pills[i].label, m_fmtFooter);
            if (i + 1 < pills.size()) w += 24.0f;
        }
        return w;
    };
    size_t first = 0;
    if (!status.empty()) {
        const float need = TextWidth(status, m_fmtFooter) + 16.0f + 12.0f + 14.0f;
        while (pills.size() - first > 2 && need + pillsWidth(first) > width) ++first;
    }

    // Hints, laid out right to left: "Open ↵ | Actions Ctrl K"
    SnowScope(L"foot");
    float right = width - 14.0f;
    for (size_t n = 0; n < pills.size() - first; ++n) {
        const FooterPill& p = pills[pills.size() - 1 - n];
        float capsLeft = DrawKeycaps(p.key, right, cy);
        float w = TextWidth(p.label, m_fmtFooter);
        Text(p.label, m_fmtFooter, D2D1::RectF(capsLeft - 7.0f - w, y, capsLeft - 6.0f, y + h), m_theme.hintText);
        right = capsLeft - 7.0f - w;
        if (n + 1 < pills.size() - first) {
            const float sx = right - 12.0f;
            m_pRenderTarget->DrawLine(D2D1::Point2F(sx, cy - 7.0f), D2D1::Point2F(sx, cy + 7.0f), Brush(m_theme.hairline), 1.0f);
            right = sx - 12.0f;
        }
    }

    SnowScope(nullptr);
    Text(status, m_fmtFooter, D2D1::RectF(16.0f, y, std::max(40.0f, right - 12.0f), y + h), m_theme.textDim);
}

void Renderer::DrawActionPanel(const std::vector<ActionItem>& actions, int selectedIdx, const SearchResultItem* item,
                               float x, float y, float w, float h) {
    D2D1_RECT_F panel = D2D1::RectF(x, y, x + w, y + h);
    Shadow(panel, 8.0f);
    FillRound(panel, 8.0f, m_theme.panelBg);
    StrokeRound(panel, 8.0f, m_theme.panelBorder);
    SnowSurface(L"panel", D2D1::RectF(panel.left + 4.0f, panel.top, panel.right - 4.0f, panel.bottom));

    // The item the actions are for
    if (item) {
        const float cy = y + 22.0f;
        Glyph(GlyphFor(*item), m_fmtGlyphSmall, D2D1::RectF(x + 12.0f, cy - 9.0f, x + 30.0f, cy + 9.0f), m_theme.textDim);
        Text(item->title, m_fmtFooter, D2D1::RectF(x + 36.0f, cy - 10.0f, x + w - 14.0f, cy + 10.0f), m_theme.textDim);
    }

    float rowY = y + 40.0f;
    for (size_t i = 0; i < actions.size(); ++i) {
        if (rowY + Layout::kActionRowHeight > y + h - 4.0f) break;
        D2D1_RECT_F row = D2D1::RectF(x + 6.0f, rowY, x + w - 6.0f, rowY + Layout::kActionRowHeight);
        const bool sel = static_cast<int>(i) == selectedIdx;
        if (sel) FillRound(row, 5.0f, m_theme.rowSelected);
        const float cy = rowY + Layout::kActionRowHeight / 2.0f;

        const wchar_t g = GlyphForAction(actions[i].type);
        Glyph(!m_hasFluent && g >= 0xF000 ? kGlyphBolt : g, m_fmtGlyphSmall, D2D1::RectF(x + 14.0f, cy - 9.0f, x + 32.0f, cy + 9.0f),
              g == kGlyphSparkle ? m_theme.accent : m_theme.icon);

        float capsLeft = actions[i].shortcut.empty() ? x + w - 14.0f : DrawKeycaps(actions[i].shortcut, x + w - 14.0f, cy);
        Text(actions[i].title, m_fmtTitle, D2D1::RectF(x + 42.0f, rowY, capsLeft - 10.0f, rowY + Layout::kActionRowHeight),
             sel ? m_theme.text : WithAlpha(m_theme.text, 0.92f));
        rowY += Layout::kActionRowHeight;
    }
}

void Renderer::DrawSearchView(const SearchViewModel& vm, float width, float layoutHeight, float actualHeight) {
    if (!m_pRenderTarget || !vm.query) return;
    static const std::vector<SearchResultItem> kEmpty;
    const auto& list = vm.list ? *vm.list : kEmpty;
    const bool hasList = !list.empty();

    DrawSearchBar(*vm.query, vm.showCursor, width, hasList && actualHeight > Layout::kBarHeight + 2.0f, vm.chip, vm.placeholder);
    if (!hasList) return;

    const float listTop = Layout::ListTop();
    const float listBottom = layoutHeight - Layout::kFooterHeight - Layout::kListPad;
    const int rows = Layout::RowsFitting(list, vm.scrollTop, listBottom - listTop);
    for (int k = 0; k < rows; ++k) {
        const int idx = vm.scrollTop + k;
        if (idx >= static_cast<int>(list.size())) break;
        const float top = listTop + Layout::RowOffset(list, vm.scrollTop, idx);
        if (Layout::StartsSection(list, idx)) {
            DrawSectionLabel(list[idx].section, Layout::kSideMargin + 12.0f, top - Layout::kSectionHeight, width - Layout::kSideMargin - 12.0f);
        }
        D2D1_RECT_F rect = D2D1::RectF(Layout::kSideMargin, top, width - Layout::kSideMargin, top + Layout::kRowHeight);
        DrawResultRow(list[idx], rect, idx == vm.selected, idx == vm.hover, idx == vm.selected ? vm.selectedHint : std::wstring());
    }

    DrawFooter(vm.status, vm.pills, layoutHeight - Layout::kFooterHeight, width);

    if (vm.showActions && vm.actions && !vm.actions->empty()) {
        const float panelW = std::min(Layout::kActionPanelWidth, width - 28.0f);
        const float panelH = Layout::ActionPanelHeight(vm.actions->size());
        const float panelX = width - panelW - 10.0f;
        const float panelY = layoutHeight - Layout::kFooterHeight - panelH - 8.0f;
        const SearchResultItem* item = (vm.selected >= 0 && vm.selected < static_cast<int>(list.size())) ? &list[vm.selected] : nullptr;
        DrawActionPanel(*vm.actions, vm.actionSelected, item, panelX, panelY, panelW, panelH);
    }
}

// ---- AI view --------------------------------------------------------------------------------

bool Renderer::AiToggleAt(float x, float y, size_t& message, int& item) const {
    if (y < m_aiViewTop || y > m_aiViewBottom) return false;
    const float cy = y - m_aiDy;
    for (const auto& t : m_aiToggles) {
        if (x >= t.rect.left && x <= t.rect.right && cy >= t.rect.top && cy <= t.rect.bottom) {
            message = t.message;
            item = t.item;
            return true;
        }
    }
    return false;
}

std::vector<std::pair<size_t, int>> Renderer::AiToggles() const {
    std::vector<std::pair<size_t, int>> out;
    for (const auto& t : m_aiToggles) if (t.item >= -1) out.push_back({ t.message, t.item });   // folds only, not buttons
    return out;
}

void Renderer::DrawAiView(const AiViewModel& vm, float width, float height, float& scrollY, bool stickToBottom) {
    if (!m_pRenderTarget || !vm.messages || !vm.input) return;
    m_aiToggles.clear();

    // Header: icon tile, title, model chip
    {
        const float cy = Layout::kAiHeaderHeight / 2.0f;
        D2D1_RECT_F tile = D2D1::RectF(18.0f, cy - 13.0f, 44.0f, cy + 13.0f);
        FillRound(tile, 7.0f, WithAlpha(m_theme.accent, m_theme.dark ? 0.15f : 0.12f));
        wchar_t g = GlyphForEmoji(vm.icon);
        if (!g) g = kGlyphSparkle;
        if (!m_hasFluent && g >= 0xF000) g = kGlyphBolt;
        Glyph(g, m_fmtGlyphSmall, tile, m_theme.accent);
        Text(vm.title, m_fmtAiHeader, D2D1::RectF(54.0f, 0.0f, width * 0.6f, Layout::kAiHeaderHeight), m_theme.text);

        if (!vm.model.empty()) {
            std::wstring model = Engine::OllamaClient::DisplayName(vm.model);
            float modelW = TextWidth(model, m_fmtFooter) + 22.0f;
            D2D1_RECT_F chip = D2D1::RectF(width - 16.0f - modelW, cy - 13.0f, width - 16.0f, cy + 13.0f);
            FillRound(chip, 6.0f, m_theme.controlBg);
            m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            Text(model, m_fmtFooter, chip, m_theme.hintText);
            m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        m_pRenderTarget->DrawLine(D2D1::Point2F(0, Layout::kAiHeaderHeight - 0.5f), D2D1::Point2F(width, Layout::kAiHeaderHeight - 0.5f),
                                  Brush(m_theme.hairline), 1.0f);
        SnowSurface(L"aihead", D2D1::RectF(0.0f, Layout::kAiHeaderHeight - 0.5f, width, Layout::kAiHeaderHeight));
    }

    const float inputTop = height - Layout::kFooterHeight - Layout::kAiInputHeight - 12.0f;
    const float viewTop = Layout::kAiHeaderHeight + 4.0f;
    const float viewBottom = inputTop - 8.0f;
    const float viewH = std::max(10.0f, viewBottom - viewTop);
    const float padX = 24.0f;
    const float contentW = width - 2.0f * padX;

    // ---- Pass 1: lay everything out in content space -----------------------------------------
    struct Highlight { D2D1_RECT_F rect; D2D1_COLOR_F color; };
    struct Op {
        enum Kind { Fill, Layout, Label, GlyphOp } kind = Fill;
        IDWriteTextLayout* layout = nullptr;
        std::wstring text;
        IDWriteTextFormat* fmt = nullptr;
        D2D1_RECT_F rect{};
        D2D1_COLOR_F color{};
        D2D1_COLOR_F border{};
        bool hasBorder = false;
        float radius = 8.0f;
        wchar_t glyph = 0;
        std::vector<Highlight> highlights;              // drawn under a layout (writing tools: what changed)
        std::vector<ID2D1SolidColorBrush*> brushes;     // per-range colours of a diff layout; released with the layout
    };
    std::vector<Op> ops;
    float y = 16.0f;

    auto makeLayout = [&](const std::wstring& text, IDWriteTextFormat* fmt, float w, float& outH, float* outW = nullptr) -> IDWriteTextLayout* {
        IDWriteTextLayout* layout = nullptr;
        m_pDWriteFactory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.length()), fmt, w, 20000.0f, &layout);
        outH = 20.0f;
        if (outW) *outW = w;
        if (layout) {
            DWRITE_TEXT_METRICS tm = {};
            layout->GetMetrics(&tm);
            outH = std::max(18.0f, tm.height);
            if (outW) *outW = tm.widthIncludingTrailingWhitespace;
        }
        return layout;
    };
    auto addFill = [&](D2D1_RECT_F r, D2D1_COLOR_F c, bool border, D2D1_COLOR_F bc, float radius = 8.0f) {
        Op op; op.kind = Op::Fill; op.rect = r; op.color = c; op.hasBorder = border; op.border = bc; op.radius = radius;
        ops.push_back(std::move(op));
    };
    auto addLayout = [&](IDWriteTextLayout* l, float x, float yy, D2D1_COLOR_F c, float h) {
        Op op; op.kind = Op::Layout; op.layout = l; op.rect = D2D1::RectF(x, yy, x, yy + h); op.color = c;
        ops.push_back(std::move(op));
    };
    auto addLabel = [&](const std::wstring& t, IDWriteTextFormat* fmt, D2D1_RECT_F r, D2D1_COLOR_F c) {
        Op op; op.kind = Op::Label; op.text = t; op.fmt = fmt; op.rect = r; op.color = c;
        ops.push_back(std::move(op));
    };
    auto addGlyph = [&](wchar_t g, D2D1_RECT_F r, D2D1_COLOR_F c) {
        Op op; op.kind = Op::GlyphOp; op.glyph = g; op.rect = r; op.color = c;
        ops.push_back(std::move(op));
    };
    auto isOpen = [&](size_t message, int item) { return vm.expanded && vm.expanded->count({ message, item }) > 0; };
    // A foldable row: its label, then a chevron (right: folded, down: open); the whole row is the click target
    auto addToggleRow = [&](wchar_t lead, D2D1_COLOR_F leadTone, const std::wstring& text, size_t message, int item, bool open, float x0) -> float {
        const float textW = std::min(TextWidth(text, m_fmtTitle) + 2.0f, width - padX - x0 - 60.0f);
        if (lead) addGlyph(lead, D2D1::RectF(padX, y, padX + 16.0f, y + 22.0f), leadTone);
        addLabel(text, m_fmtTitle, D2D1::RectF(x0, y, x0 + textW, y + 22.0f), m_theme.textDim);
        Op chev; chev.kind = Op::GlyphOp; chev.glyph = open ? kGlyphChevronDownSmall : kGlyphChevronRight;
        chev.rect = D2D1::RectF(x0 + textW + 4.0f, y + 1.0f, x0 + textW + 18.0f, y + 21.0f); chev.color = m_theme.textFaint; chev.radius = -1.0f;
        ops.push_back(std::move(chev));
        m_aiToggles.push_back({ D2D1::RectF(padX - 6.0f, y - 2.0f, x0 + textW + 24.0f, y + 24.0f), message, item });
        return x0 + textW + 24.0f;
    };

    const auto& messages = *vm.messages;
    for (size_t i = 0; i < messages.size(); ++i) {
        const auto& msg = messages[i];
        if (msg.hidden) continue;
        const bool isLast = (i + 1 == messages.size());

        if (msg.role == L"user") {
            if (msg.side) {   // a side question: labelled, so it doesn't read as the task's next request
                addLabel(L"Side question", m_fmtAiLabel, D2D1::RectF(padX, y, width - padX, y + 16.0f), m_theme.textFaint);
                y += 18.0f;
            }
            // Your message: a quiet bubble on the right
            const float maxW = contentW * 0.74f;
            float textH = 0, textW = 0;
            auto* layout = makeLayout(msg.content, m_fmtAiText, maxW - 28.0f, textH, &textW);
            const float bubbleW = std::min(maxW, textW + 28.0f);
            const float bubbleH = textH + 20.0f;
            const float bx = width - padX - bubbleW;
            addFill(D2D1::RectF(bx, y, bx + bubbleW, y + bubbleH), m_theme.bubbleBg, false, {}, 11.0f);
            addLayout(layout, bx + 14.0f, y + 10.0f, m_theme.text, textH);
            y += bubbleH + 16.0f;
            continue;
        }

        // Assistant: plain text, no label; a quiet line with the model and speed underneath
        std::wstring visible = Engine::TextTools::HideVersionTags(Engine::Ai::StripThinking(msg.content));
        const bool waiting = isLast && vm.generating && (visible.empty() || msg.isAction);

        // Its reasoning: a folded "Thinking" row; while it is still thinking, the latest of it shows faintly underneath
        std::wstring thinking = msg.thinking;
        if (const std::wstring inl = Engine::Ai::ExtractThinking(msg.content); !inl.empty()) thinking += (thinking.empty() ? L"" : L"\n\n") + inl;
        thinking = Util::TrimW(thinking);
        const bool thinkingNow = waiting && !msg.isAction && !thinking.empty() && msg.actionLog.empty();
        if (!thinking.empty()) {
            const bool open = isOpen(i, -1);
            const float after = addToggleRow(0, {}, thinkingNow ? L"Thinking" : L"Thought process", i, -1, open, padX);
            if (thinkingNow) {
                for (int d = 0; d < 3; ++d) {
                    const float phase = static_cast<float>((vm.tick + 3 - d) % 3) / 2.0f;
                    addFill(D2D1::RectF(after + 4.0f + d * 9.0f, y + 8.0f, after + 9.0f + d * 9.0f, y + 13.0f),
                            WithAlpha(m_theme.accent, 0.35f + 0.65f * (1.0f - phase)), false, {}, 2.5f);
                }
            }
            y += 26.0f;
            std::wstring shown;
            if (open) shown = thinking;
            else if (thinkingNow) {   // the last couple of sentences, as it writes them
                shown = thinking.size() > 240 ? thinking.substr(thinking.size() - 240) : thinking;
                if (thinking.size() > 240) {
                    const size_t sp = shown.find(L' ');
                    shown = L"\u2026" + (sp != std::wstring::npos && sp < 40 ? shown.substr(sp + 1) : shown);
                }
                for (auto& c : shown) if (c == L'\n' || c == L'\r') c = L' ';
            }
            if (!shown.empty()) {
                float h = 0;
                auto* layout = makeLayout(shown, m_fmtSubWrap, contentW - 18.0f, h);
                addFill(D2D1::RectF(padX + 3.0f, y, padX + 5.0f, y + h), WithAlpha(m_theme.textFaint, 0.5f), false, {}, 0.0f);
                addLayout(layout, padX + 16.0f, y, open ? m_theme.textDim : m_theme.textFaint, h);
                y += h + 12.0f;
            }
        }

        if (waiting && !thinkingNow) {
            const float cy = y + 10.0f;
            for (int d = 0; d < 3; ++d) {
                const float phase = static_cast<float>((vm.tick + 3 - d) % 3) / 2.0f;
                addFill(D2D1::RectF(padX + d * 11.0f, cy - 3.0f, padX + d * 11.0f + 6.0f, cy + 3.0f),
                        WithAlpha(m_theme.accent, 0.35f + 0.65f * (1.0f - phase)), false, {}, 3.0f);
            }
            std::wstring label = msg.isAction ? L"Working on it" : (vm.status.empty() ? L"Thinking" : vm.status);
            addLabel(label, m_fmtFooter, D2D1::RectF(padX + 42.0f, y, width - padX, y + 20.0f), m_theme.textDim);
            y += 30.0f;
        } else if (!msg.isAction) {
            if (msg.isError) {
                float h = 0;
                auto* layout = makeLayout(visible, m_fmtAiText, contentW - 24.0f, h);
                addFill(D2D1::RectF(padX - 4.0f, y - 2.0f, width - padX + 4.0f, y + h + 18.0f), WithAlpha(m_theme.danger, 0.10f), true,
                        WithAlpha(m_theme.danger, 0.30f));
                addLayout(layout, padX + 8.0f, y + 8.0f, m_theme.danger, h);
                y += h + 28.0f;
            } else if (!msg.diff.empty() && !(isLast && vm.generating)) {
                // Writing tools: the result with what changed marked (added: green highlight, removed: struck-through red)
                std::wstring merged;
                struct Range { UINT32 start; UINT32 length; int kind; };
                std::vector<Range> ranges;
                for (const auto& [kind, text] : msg.diff) {
                    ranges.push_back({ static_cast<UINT32>(merged.size()), static_cast<UINT32>(text.size()), kind });
                    merged += text;
                }
                float h = 0;
                auto* layout = makeLayout(merged, m_fmtAiText, contentW, h);
                Op op; op.kind = Op::Layout; op.layout = layout; op.rect = D2D1::RectF(padX, y, padX, y + h); op.color = m_theme.text;
                if (layout) {
                    ID2D1SolidColorBrush* addBrush = nullptr;
                    ID2D1SolidColorBrush* delBrush = nullptr;
                    m_pRenderTarget->CreateSolidColorBrush(m_theme.success, &addBrush);
                    m_pRenderTarget->CreateSolidColorBrush(m_theme.danger, &delBrush);
                    for (const Range& r : ranges) {
                        if (r.kind == 0 || r.length == 0) continue;
                        const DWRITE_TEXT_RANGE tr = { r.start, r.length };
                        if (r.kind == 1 && addBrush) layout->SetDrawingEffect(addBrush, tr);
                        if (r.kind == 2 && delBrush) {
                            layout->SetDrawingEffect(delBrush, tr);
                            layout->SetStrikethrough(TRUE, tr);
                        }
                        UINT32 count = 0;
                        layout->HitTestTextRange(r.start, r.length, 0, 0, nullptr, 0, &count);
                        if (count > 0) {
                            std::vector<DWRITE_HIT_TEST_METRICS> hits(count);
                            layout->HitTestTextRange(r.start, r.length, 0, 0, hits.data(), count, &count);
                            const D2D1_COLOR_F tint = WithAlpha(r.kind == 1 ? m_theme.success : m_theme.danger, m_theme.dark ? 0.16f : 0.12f);
                            for (UINT32 k = 0; k < count; ++k) {
                                op.highlights.push_back({ D2D1::RectF(hits[k].left - 1.0f, hits[k].top + 1.0f,
                                                                      hits[k].left + hits[k].width + 1.0f, hits[k].top + hits[k].height - 1.0f), tint });
                            }
                        }
                    }
                    if (addBrush) op.brushes.push_back(addBrush);
                    if (delBrush) op.brushes.push_back(delBrush);
                }
                ops.push_back(std::move(op));
                y += h + 10.0f;
            } else {
                for (const Block& block : SplitBlocks(visible)) {
                    float h = 0;
                    if (block.code) {
                        auto* layout = makeLayout(block.text, m_fmtCode, contentW - 28.0f, h);
                        const float top = y;
                        addFill(D2D1::RectF(padX, top, width - padX, top + 30.0f + h + 24.0f), m_theme.codeBg, true, m_theme.codeBorder);
                        addLabel(block.lang.empty() ? std::wstring(L"code") : block.lang, m_fmtAiLabel,
                                 D2D1::RectF(padX + 12.0f, top, width - padX - 12.0f, top + 30.0f), m_theme.textFaint);
                        addFill(D2D1::RectF(padX + 1.0f, top + 30.0f, width - padX - 1.0f, top + 31.0f), m_theme.codeBorder, false, {}, 0.0f);
                        addLayout(layout, padX + 14.0f, top + 42.0f, m_theme.text, h);
                        y += 30.0f + h + 24.0f + 12.0f;
                    } else {
                        auto* layout = makeLayout(block.text, m_fmtAiText, contentW, h);
                        // a note written alongside steps ("Checking the build output..."): quieter than an answer
                        addLayout(layout, padX, y, msg.toolCallsJson.empty() ? m_theme.text : m_theme.textDim, h);
                        y += h + 10.0f;
                    }
                }
            }
        }

        // Steps the AI carried out: a quiet checklist. "A summary": the done steps as one line, problems and waiting steps kept.
        // A step with output (a command's, an edit's diff) is a foldable row: the output opens under it on a click.
        struct ShownLine { std::wstring text; int index; bool hasDetail; };
        std::vector<ShownLine> lines;
        if (vm.stepSummary && !(isLast && vm.generating)) {
            int done = 0;
            for (const auto& line : msg.actionLog) {
                if (line.empty() || line[0] == Engine::kStepDetailMark) continue;
                if (line[0] == L'\u2713') { ++done; continue; }
                lines.push_back({ line, -1, false });
            }
            if (done > 0) lines.insert(lines.begin(), { std::wstring(L"\u2713 ") + (done == 1 ? L"1 step done" : std::to_wstring(done) + L" steps done"), -1, false });
        } else {
            for (size_t k = 0; k < msg.actionLog.size(); ++k) {
                const auto& line = msg.actionLog[k];
                const bool detail = !line.empty() && line[0] == Engine::kStepDetailMark;
                if (detail && !lines.empty() && lines.back().index >= 0) { lines.back().hasDetail = true; continue; }
                lines.push_back({ line, static_cast<int>(k), false });
            }
        }
        for (const auto& shownLine : lines) {
            const std::wstring& line = shownLine.text;
            const wchar_t mark = line.empty() ? L' ' : line[0];
            if (mark == Engine::kStepDetailMark) {   // output with no step line above it: shown as it is
                float h = 0;
                auto* layout = makeLayout(line.substr(1), m_fmtCode, contentW - 48.0f, h);
                const float top = y;
                addFill(D2D1::RectF(padX + 24.0f, top, width - padX, top + h + 16.0f), m_theme.codeBg, true, m_theme.codeBorder);
                addLayout(layout, padX + 34.0f, top + 8.0f, m_theme.textDim, h);
                y += h + 16.0f + 8.0f;
                continue;
            }
            if (shownLine.hasDetail) {
                wchar_t g = kGlyphChevronRight;
                D2D1_COLOR_F tone = m_theme.textDim;
                if (mark == L'\u2713') { g = kGlyphCheck; tone = m_theme.success; }
                else if (mark == L'\u2715') { g = kGlyphCancel; tone = m_theme.danger; }
                else if (mark == L'\u26A0') { g = kGlyphWarning; tone = m_theme.warning; }
                const std::wstring text = (mark == L'\u2713' || mark == L'\u2715' || mark == L'\u25B6' || mark == L'\u26A0') ? Util::TrimW(line.substr(1)) : line;
                const bool open = isOpen(i, shownLine.index);
                addToggleRow(g, tone, text, i, shownLine.index, open, padX + 24.0f);
                y += 26.0f;
                if (open) {
                    // every output line that belongs to this step
                    for (size_t k = static_cast<size_t>(shownLine.index) + 1; k < msg.actionLog.size(); ++k) {
                        const auto& d = msg.actionLog[k];
                        if (d.empty() || d[0] != Engine::kStepDetailMark) break;
                        float h = 0;
                        auto* layout = makeLayout(d.substr(1), m_fmtCode, contentW - 48.0f, h);
                        const float top = y;
                        addFill(D2D1::RectF(padX + 24.0f, top, width - padX, top + h + 16.0f), m_theme.codeBg, true, m_theme.codeBorder);
                        addLayout(layout, padX + 34.0f, top + 8.0f, m_theme.textDim, h);
                        y += h + 16.0f + 8.0f;
                    }
                }
                continue;
            }
            wchar_t g = 0;
            D2D1_COLOR_F tone = m_theme.textDim;
            if (mark == L'✓') { g = kGlyphCheck; tone = m_theme.success; }
            else if (mark == L'✕') { g = kGlyphCancel; tone = m_theme.danger; }
            else if (mark == L'▶') { g = kGlyphChevronRight; tone = m_theme.accent; }
            else if (mark == L'⚠') { g = kGlyphWarning; tone = m_theme.warning; }
            std::wstring text = line;
            if (g) {
                text.erase(0, 1);
                text = Util::TrimW(text);
            }
            addGlyph(g ? g : kGlyphChevronRight, D2D1::RectF(padX, y, padX + 16.0f, y + 22.0f), tone);
            addLabel(text, m_fmtTitle, D2D1::RectF(padX + 24.0f, y, width - padX, y + 22.0f), m_theme.textDim);
            y += 26.0f;
        }

        // Under a finished answer (not under the notes written between steps): Copy, Read aloud, then model and speed
        if (!waiting && !msg.isAction && !msg.isError && !(isLast && vm.generating) && !msg.content.empty() && msg.toolCallsJson.empty()) {
            std::wstring meta = vm.model.empty() ? std::wstring() : Engine::OllamaClient::DisplayName(vm.model);
            // Answered by another provider earlier in the chat (Gemini before the local model took over): name that one
            if (!msg.provider.empty() && !vm.provider.empty() && msg.provider != vm.provider) meta = Engine::CloudAi::DisplayName(msg.provider);
            if (!msg.stats.empty()) meta += (meta.empty() ? L"" : L"  ·  ") + msg.stats;
            float x = padX - 5.0f;
            auto button = [&](wchar_t g, D2D1_COLOR_F tone, int item, bool on) {
                const D2D1_RECT_F r = D2D1::RectF(x, y - 3.0f, x + 24.0f, y + 21.0f);
                if (on) addFill(r, WithAlpha(m_theme.accent, 0.14f), false, {}, 6.0f);
                addGlyph(g, D2D1::RectF(r.left + 4.0f, r.top + 3.0f, r.right - 4.0f, r.bottom - 3.0f), tone);
                m_aiToggles.push_back({ r, i, item });
                x += 27.0f;
            };
            const bool copied = vm.copied == i, speaking = vm.speaking == i;
            button(copied ? kGlyphCheck : kGlyphCopy, copied ? m_theme.success : m_theme.textFaint, kAiCopy, false);
            button(speaking ? kGlyphStopSquare : kGlyphVolume, speaking ? m_theme.accent : m_theme.textFaint, kAiSpeak, speaking);
            if (msg.side) button(kGlyphAdd, m_theme.accent, kAiAddSide, false);   // the model sees this side answer from now on
            const std::wstring label = copied ? L"Copied" : speaking ? L"Reading aloud" : msg.side ? std::wstring(L"Side answer · + adds it to the chat") : meta;
            if (!label.empty()) addLabel(label, m_fmtAiLabel, D2D1::RectF(x + 6.0f, y, width - padX, y + 18.0f),
                                         copied ? m_theme.success : m_theme.textFaint);
            y += 24.0f;
        }
        y += 10.0f;
    }

    // Side questions asked while the task works: under it, in a quiet card each
    if (vm.side) {
        const auto& side = *vm.side;
        for (size_t k = 0; k < side.size(); ++k) {
            const auto& msg = side[k];
            if (msg.role == L"user") {
                addLabel(L"Side question (the task keeps going)", m_fmtAiLabel, D2D1::RectF(padX, y, width - padX, y + 16.0f), m_theme.textFaint);
                y += 18.0f;
                const float maxW = contentW * 0.74f;
                float textH = 0, textW = 0;
                auto* layout = makeLayout(msg.content, m_fmtAiText, maxW - 28.0f, textH, &textW);
                const float bubbleW = std::min(maxW, textW + 28.0f);
                const float bx = width - padX - bubbleW;
                addFill(D2D1::RectF(bx, y, bx + bubbleW, y + textH + 20.0f), m_theme.bubbleBg, false, {}, 11.0f);
                addLayout(layout, bx + 14.0f, y + 10.0f, m_theme.text, textH);
                y += textH + 20.0f + 10.0f;
                continue;
            }
            const std::wstring visible = Util::TrimW(Engine::Ai::StripThinking(msg.content));
            if (visible.empty() && vm.sideGenerating && k + 1 == side.size()) {
                const float cy = y + 10.0f;
                for (int d = 0; d < 3; ++d) {
                    const float phase = static_cast<float>((vm.tick + 3 - d) % 3) / 2.0f;
                    addFill(D2D1::RectF(padX + d * 11.0f, cy - 3.0f, padX + d * 11.0f + 6.0f, cy + 3.0f),
                            WithAlpha(m_theme.textFaint, 0.35f + 0.65f * (1.0f - phase)), false, {}, 3.0f);
                }
                addLabel(L"Answering beside the task", m_fmtFooter, D2D1::RectF(padX + 42.0f, y, width - padX, y + 20.0f), m_theme.textDim);
                y += 30.0f;
                continue;
            }
            float h = 0;
            auto* layout = makeLayout(visible.empty() ? std::wstring(L"(no answer)") : visible, m_fmtAiText, contentW - 24.0f, h);
            addFill(D2D1::RectF(padX - 4.0f, y - 2.0f, width - padX + 4.0f, y + h + 18.0f), WithAlpha(m_theme.textFaint, 0.08f), true,
                    WithAlpha(m_theme.textFaint, 0.20f));
            addLayout(layout, padX + 8.0f, y + 8.0f, msg.isError ? m_theme.danger : m_theme.textDim, h);
            y += h + 28.0f;
        }
    }

    // Friendly empty state
    if (messages.empty()) {
        const float t0 = viewTop + std::max(0.0f, viewH / 2.0f - 100.0f);
        auto center = [&](const std::wstring& s, IDWriteTextFormat* fmt, float top, float h, D2D1_COLOR_F c) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            Text(s, fmt, D2D1::RectF(24.0f, top, width - 24.0f, top + h), c);
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        };
        Glyph(m_hasFluent ? kGlyphSparkle : kGlyphBolt, m_fmtGlyphLarge, D2D1::RectF(0, t0, width, t0 + 36.0f), m_theme.accent);
        center(L"Ask anything — or tell me what to do", m_fmtAiHeader, t0 + 44.0f, 24.0f, m_theme.text);
        center(vm.status.empty() ? AiWhereLine() : vm.status, m_fmtFooter, t0 + 70.0f, 20.0f, m_theme.textDim);
        const wchar_t* examples[] = {
            L"“open chrome and search for cheap flights to Goa”",
            L"“snap this window to the right”",
            L"“summarize my clipboard”   ·   “convert 250 usd to inr”",
        };
        for (int i = 0; i < 3; ++i) center(examples[i], m_fmtFooter, t0 + 106.0f + static_cast<float>(i) * 24.0f, 20.0f, m_theme.textFaint);
        if (vm.title == L"Ask AI")   // the chat, not writing tools
            center(L"Answers are written by AI and can be wrong. Check what matters; Ctrl+R reports a bad one.", m_fmtFooter,
                   t0 + 190.0f, 20.0f, m_theme.textDim);
    }

    // ---- Scroll handling ------------------------------------------------------------------------
    const float contentH = y + 4.0f;
    m_aiMaxScroll = std::max(0.0f, contentH - viewH);
    if (stickToBottom) scrollY = m_aiMaxScroll;
    scrollY = std::clamp(scrollY, 0.0f, m_aiMaxScroll);

    // ---- Pass 2: draw -------------------------------------------------------------------------------
    m_pRenderTarget->PushAxisAlignedClip(D2D1::RectF(1.0f, viewTop, width - 1.0f, viewBottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float dy = viewTop - scrollY;
    m_aiDy = dy;
    m_aiViewTop = viewTop;
    m_aiViewBottom = viewBottom;
    for (auto& op : ops) {
        D2D1_RECT_F r = D2D1::RectF(op.rect.left, op.rect.top + dy, op.rect.right, op.rect.bottom + dy);
        if (r.bottom < viewTop - 600.0f || r.top > viewBottom + 600.0f) {
            if (op.layout) op.layout->Release();
            for (auto* b : op.brushes) b->Release();
            continue;
        }
        switch (op.kind) {
            case Op::Fill:
                if (op.radius > 0.0f) {
                    FillRound(r, op.radius, op.color);
                    if (op.hasBorder) StrokeRound(r, op.radius, op.border);
                } else {
                    m_pRenderTarget->FillRectangle(r, Brush(op.color));
                }
                break;
            case Op::Layout:
                for (const auto& hl : op.highlights) {
                    FillRound(D2D1::RectF(r.left + hl.rect.left, r.top + hl.rect.top, r.left + hl.rect.right, r.top + hl.rect.bottom), 3.0f, hl.color);
                }
                if (op.layout) m_pRenderTarget->DrawTextLayout(D2D1::Point2F(r.left, r.top), op.layout, Brush(op.color));
                break;
            case Op::Label:
                Text(op.text, op.fmt, r, op.color);
                break;
            case Op::GlyphOp:
                Glyph(op.glyph, op.radius < 0.0f ? m_fmtGlyphTiny : m_fmtGlyphSmall, r, op.color);   // radius < 0: a small chevron
                break;
        }
        if (op.layout) op.layout->Release();
        for (auto* b : op.brushes) b->Release();
    }
    m_pRenderTarget->PopAxisAlignedClip();

    // Scroll indicator
    if (m_aiMaxScroll > 1.0f) {
        float trackH = viewH;
        float thumbH = std::max(24.0f, trackH * viewH / contentH);
        float thumbY = viewTop + (trackH - thumbH) * (scrollY / m_aiMaxScroll);
        FillRound(D2D1::RectF(width - 7.0f, thumbY, width - 4.0f, thumbY + thumbH), 1.5f, WithAlpha(m_theme.textDim, 0.45f));
    }

    // ---- Input box ------------------------------------------------------------------------------------
    D2D1_RECT_F inputRect = D2D1::RectF(16.0f, inputTop, width - 16.0f, inputTop + Layout::kAiInputHeight);
    FillRound(inputRect, 10.0f, m_theme.controlBg);
    StrokeRound(inputRect, 10.0f, vm.generating ? m_theme.controlBorder : WithAlpha(m_theme.accent, 0.55f));
    SnowSurface(L"aiinput", D2D1::RectF(inputRect.left + 6.0f, inputRect.top, inputRect.right - 6.0f, inputRect.bottom));
    float fieldRight = width - 30.0f;
    if (!vm.generating) {
        SnowScope(L"ai");
        fieldRight = DrawKeycaps(L"↵", width - 26.0f, inputTop + Layout::kAiInputHeight / 2.0f) - 10.0f;
        SnowScope(nullptr);
    }
    DrawTextField(*vm.input, m_fmtInput, D2D1::RectF(30.0f, inputTop + 2.0f, fieldRight, inputTop + Layout::kAiInputHeight - 2.0f),
                  vm.generating ? std::wstring(L"Working… you can already type your next message")
                                : (vm.placeholder.empty() ? std::wstring(L"Ask a follow-up, or give me a task…") : vm.placeholder),
                  vm.showCursor);
}

// ---- Settings view --------------------------------------------------------------------------

// ---- Settings: measuring (the controller sizes rows with the same numbers the drawing uses) ----

namespace {
int MeasureTrampoline(void* ctx, const SettingsRow& row, float width) { return static_cast<Renderer*>(ctx)->SettingsHintLines(row, width); }
float WidthTrampoline(void* ctx, const SettingsRow& row) { return static_cast<Renderer*>(ctx)->SettingsControlWidth(row); }
}

void Renderer::RegisterSettingsMeasure() {
    SettingsLayout::Measure() = { &MeasureTrampoline, this };
    SettingsLayout::ControlWidth() = { &WidthTrampoline, this };
}

float Renderer::ChordWidth(const std::wstring& chord) {
    float w = 0;
    for (const auto& part : SplitChord(chord)) w += std::max(20.0f, TextWidth(part, m_fmtBadge) + 12.0f) + 3.0f;
    return w;
}

float Renderer::SettingsControlWidth(const SettingsRow& row) {
    if (!m_fmtSub) return 0;
    auto valueBox = [&]() {
        const bool chord = LooksLikeChord(row.value);
        const float inner = chord ? ChordWidth(row.value) : TextWidth(row.value, m_fmtSub);
        float w = std::max(110.0f, inner + 56.0f);
        if (!row.swatches.empty()) w += static_cast<float>(row.swatches.size()) * 13.0f + 8.0f;
        return w;
    };
    switch (row.kind) {
        case RowKind::Toggle: return 50.0f + TextWidth(row.on ? L"On" : L"Off", m_fmtSub);
        case RowKind::Choice:
            if (!row.options.empty()) return 4.0f + static_cast<float>(row.options.size()) * SettingsLayout::kSegmentW;
            return valueBox();
        case RowKind::Number: return valueBox();
        case RowKind::Text: return 250.0f;
        case RowKind::Button: return row.value.empty() ? 0.0f : TextWidth(row.value, m_fmtFooter) + 28.0f;
        case RowKind::Capture:
            if (row.tone == 4) return TextWidth(row.value, m_fmtFooter) + 28.0f;
            if (row.value.empty()) return TextWidth(L"Not set", m_fmtFooter) + 28.0f;
            return ChordWidth(row.value);
        case RowKind::Link: return (row.value.empty() ? 0.0f : TextWidth(row.value, m_fmtSub) + 10.0f) + 16.0f;
        case RowKind::Hero: return row.id != 0 ? 50.0f + TextWidth(row.on ? L"On" : L"Off", m_fmtSub) : 0.0f;
        case RowKind::Hotkey: return ChordWidth(row.value);
        default: return 0.0f;
    }
}

int Renderer::SettingsHintLines(const SettingsRow& row, float contentWidth) {
    if (!m_fmtSubWrap || !m_pDWriteFactory) return 1;
    std::wstring text;
    float w = 0;
    const float reset = row.resettable ? 26.0f : 0.0f;
    switch (row.kind) {
        case RowKind::Header: case RowKind::Hotkey: case RowKind::Preview: case RowKind::AddHotkey: return 1;
        case RowKind::Note: text = row.hint.empty() ? row.label : row.hint; w = contentWidth - 24.0f; break;
        case RowKind::Hero: text = row.hint; w = contentWidth - 76.0f - (row.id != 0 ? SettingsControlWidth(row) + 14.0f : 14.0f); break;
        case RowKind::Empty: text = row.hint; w = contentWidth - 80.0f; break;
        case RowKind::Link: text = row.hint; w = contentWidth - 40.0f - SettingsControlWidth(row) - (row.glyph ? 30.0f : 0.0f); break;
        default: text = row.hint; w = contentWidth - 40.0f - SettingsControlWidth(row) - reset; break;
    }
    if (text.empty() || w < 40.0f) return 1;
    const std::wstring key = text + L'\x1f' + std::to_wstring(static_cast<int>(w));
    if (auto it = m_hintLines.find(key); it != m_hintLines.end()) return it->second;
    int lines = 1;
    IDWriteTextLayout* layout = nullptr;
    if (SUCCEEDED(m_pDWriteFactory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), m_fmtSubWrap, w, 1000.0f, &layout)) && layout) {
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m))) lines = std::clamp(static_cast<int>(m.lineCount), 1, 3);
        layout->Release();
    }
    if (m_hintLines.size() > 2000) m_hintLines.clear();
    m_hintLines[key] = lines;
    return lines;
}

// The Wincast mark: a rounded square in the brand gradient with a chevron and a four-point star
void Renderer::DrawLogo(const D2D1_RECT_F& r) {
    if (!m_pRenderTarget || !m_pD2DFactory) return;
    const float s = r.right - r.left;
    ID2D1GradientStopCollection* stops = nullptr;
    D2D1_GRADIENT_STOP g[2] = { { 0.0f, D2D1::ColorF(0x4F8BFF) }, { 1.0f, D2D1::ColorF(0x8B5CF6) } };
    ID2D1LinearGradientBrush* grad = nullptr;
    if (SUCCEEDED(m_pRenderTarget->CreateGradientStopCollection(g, 2, &stops)) && stops) {
        m_pRenderTarget->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                                                   stops, &grad);
        stops->Release();
    }
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, s * 0.24f, s * 0.24f);
    if (grad) { m_pRenderTarget->FillRoundedRectangle(rr, grad); grad->Release(); }
    else m_pRenderTarget->FillRoundedRectangle(rr, Brush(m_theme.accent));
    // chevron ">"
    ID2D1PathGeometry* path = nullptr;
    if (SUCCEEDED(m_pD2DFactory->CreatePathGeometry(&path)) && path) {
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(path->Open(&sink)) && sink) {
            sink->BeginFigure(D2D1::Point2F(r.left + s * 0.27f, r.top + s * 0.30f), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(r.left + s * 0.47f, r.top + s * 0.50f));
            sink->AddLine(D2D1::Point2F(r.left + s * 0.27f, r.top + s * 0.70f));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            sink->Release();
        }
        ID2D1StrokeStyle* round = nullptr;
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                         D2D1_LINE_JOIN_ROUND);
        m_pD2DFactory->CreateStrokeStyle(props, nullptr, 0, &round);
        m_pRenderTarget->DrawGeometry(path, Brush(D2D1::ColorF(1, 1, 1, 1)), s * 0.085f, round);
        if (round) round->Release();
        path->Release();
    }
    // four-point star
    ID2D1PathGeometry* star = nullptr;
    if (SUCCEEDED(m_pD2DFactory->CreatePathGeometry(&star)) && star) {
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(star->Open(&sink)) && sink) {
            const float cx = r.left + s * 0.68f, cy = r.top + s * 0.50f, R = s * 0.17f, k = s * 0.035f;
            sink->BeginFigure(D2D1::Point2F(cx, cy - R), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx + k, cy - k));
            sink->AddLine(D2D1::Point2F(cx + R, cy));
            sink->AddLine(D2D1::Point2F(cx + k, cy + k));
            sink->AddLine(D2D1::Point2F(cx, cy + R));
            sink->AddLine(D2D1::Point2F(cx - k, cy + k));
            sink->AddLine(D2D1::Point2F(cx - R, cy));
            sink->AddLine(D2D1::Point2F(cx - k, cy - k));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
        }
        m_pRenderTarget->FillGeometry(star, Brush(D2D1::ColorF(1, 1, 1, 1)));
        star->Release();
    }
}

void Renderer::DrawSettings(const SettingsViewModel& vm, float width, float height) {
    if (!m_pRenderTarget) return;
    RegisterSettingsMeasure();   // the controller sizes rows with this renderer's fonts

    auto toneColor = [&](int tone) {
        switch (tone) {
            case 1: return m_theme.success;
            case 2: return m_theme.warning;
            case 3: return m_theme.danger;
            case 4: return m_theme.accent;
            default: return m_theme.textDim;
        }
    };
    auto glyphOk = [&](wchar_t g) { return (!m_hasFluent && g >= 0xF000) ? kGlyphBolt : g; };

    // Header
    Text(vm.title.rfind(L"Welcome", 0) == 0 ? vm.title : std::wstring(L"Settings"), m_fmtAiHeader,
         D2D1::RectF(20.0f, 0.0f, width * 0.6f, SettingsLayout::kHeaderH), m_theme.text);
    {
        const std::wstring version = std::wstring(L"Wincast ") + std::to_wstring(WINCAST_VERSION_MAJOR) + L"." + std::to_wstring(WINCAST_VERSION_MINOR);
        float w = TextWidth(version, m_fmtFooter);
        Text(version, m_fmtFooter, D2D1::RectF(width - 18.0f - w, 0.0f, width - 17.0f, SettingsLayout::kHeaderH), m_theme.textFaint);
    }
    m_pRenderTarget->DrawLine(D2D1::Point2F(0, SettingsLayout::kHeaderH - 0.5f), D2D1::Point2F(width, SettingsLayout::kHeaderH - 0.5f),
                              Brush(m_theme.hairline), 1.0f);
    SnowSurface(L"head", D2D1::RectF(0.0f, SettingsLayout::kHeaderH - 0.5f, width, SettingsLayout::kHeaderH));

    if (vm.tour.active) { DrawTour(vm.tour, width, height); return; }

    const float bodyBottom = height - Layout::kFooterHeight;

    // Sidebar: the search box, then the pages under their group labels
    if (vm.showTabs) {
        m_pRenderTarget->FillRectangle(D2D1::RectF(0, SettingsLayout::kHeaderH, SettingsLayout::kSidebarW, bodyBottom), Brush(m_theme.sidebarBg));
        m_pRenderTarget->PushAxisAlignedClip(D2D1::RectF(0, SettingsLayout::kHeaderH, SettingsLayout::kSidebarW, bodyBottom), D2D1_ANTIALIAS_MODE_ALIASED);
        if (vm.showSearch) {
            const float top = SettingsLayout::SearchTop();
            D2D1_RECT_F box = D2D1::RectF(10.0f, top, SettingsLayout::kSidebarW - 10.0f, top + SettingsLayout::kSearchH);
            FillRound(box, 7.0f, m_theme.controlBg);
            StrokeRound(box, 7.0f, vm.searching ? WithAlpha(m_theme.accent, 0.7f) : m_theme.controlBorder);
            SnowSurface(L"find", box);
            Glyph(kGlyphSearch, m_fmtGlyphTiny, D2D1::RectF(box.left + 6.0f, box.top, box.left + 24.0f, box.bottom), m_theme.textDim);
            const D2D1_RECT_F textRect = D2D1::RectF(box.left + 28.0f, box.top, box.right - 8.0f, box.bottom);
            if (vm.searching && !vm.searchText.empty()) {
                Text(vm.searchText, m_fmtSub, textRect, m_theme.text);
            } else {
                Text(L"Search settings", m_fmtSub, textRect, m_theme.placeholder);
            }
            if (vm.searching && vm.showCursor) {
                const float x = std::min(textRect.right - 1.0f, textRect.left + (vm.searchText.empty() ? 0.0f : TextWidth(vm.searchText, m_fmtSub)) + 1.0f);
                m_pRenderTarget->DrawLine(D2D1::Point2F(x, box.top + 9.0f), D2D1::Point2F(x, box.bottom - 9.0f), Brush(m_theme.accent), 1.2f);
            }
        }
        for (size_t i = 0; i < vm.tabs.size(); ++i) {
            const float top = SettingsLayout::TabTop(static_cast<int>(i), vm.showSearch, vm.tabGroups);
            if (i < vm.tabGroups.size() && !vm.tabGroups[i].empty()) {
                Text(vm.tabGroups[i], m_fmtSection, D2D1::RectF(18.0f, top - SettingsLayout::kGroupH + 4.0f, SettingsLayout::kSidebarW - 10.0f, top - 2.0f),
                     m_theme.textFaint);
            }
            D2D1_RECT_F rect = D2D1::RectF(8.0f, top, SettingsLayout::kSidebarW - 8.0f, top + SettingsLayout::kTabH - 2.0f);
            const bool active = static_cast<int>(i) == vm.tab;
            if (active) {
                FillRound(rect, 6.0f, m_theme.rowSelected);
                if (rect.top >= SettingsLayout::kHeaderH && rect.top < bodyBottom - 6.0f) SnowSurface(L"tab", rect);
            }
            const wchar_t g = glyphOk(GlyphForTab(vm.tabs[i]));
            Glyph(g, m_fmtGlyphSmall, D2D1::RectF(rect.left + 8.0f, rect.top, rect.left + 28.0f, rect.bottom), active ? m_theme.accent : m_theme.textDim);
            Text(vm.tabs[i], m_fmtTitle, D2D1::RectF(rect.left + 36.0f, rect.top, rect.right - 6.0f, rect.bottom), active ? m_theme.text : m_theme.textDim);
        }
        m_pRenderTarget->PopAxisAlignedClip();
    }

    const float left = vm.showTabs ? SettingsLayout::kSidebarW + 16.0f : 20.0f;
    const float right = width - 16.0f;
    const float viewTop = SettingsLayout::ViewTop();
    const float viewBottom = height - Layout::kFooterHeight - 8.0f;

    // Page title; a sub-page shows where it belongs: "‹ AI › Provider"
    {
        const D2D1_RECT_F band = D2D1::RectF(left + 2.0f, SettingsLayout::kHeaderH + 10.0f, right, SettingsLayout::kHeaderH + 10.0f + SettingsLayout::kPageTitleH - 6.0f);
        if (!vm.parent.empty()) {
            float x = band.left - 4.0f;
            Glyph(kGlyphChevronLeft, m_fmtGlyphSmall, D2D1::RectF(x, band.top, x + 22.0f, band.bottom), m_theme.textDim);
            x += 24.0f;
            const float pw = TextWidth(vm.parent, m_fmtPage);
            Text(vm.parent, m_fmtPage, D2D1::RectF(x, band.top, x + pw + 2.0f, band.bottom), m_theme.textDim);
            x += pw + 6.0f;
            Glyph(kGlyphChevronRight, m_fmtGlyphTiny, D2D1::RectF(x, band.top, x + 16.0f, band.bottom), m_theme.textFaint);
            x += 20.0f;
            Text(vm.page, m_fmtPage, D2D1::RectF(x, band.top, band.right, band.bottom), m_theme.text);
        } else {
            Text(vm.page, m_fmtPage, band, m_theme.text);
        }
    }

    // Snow on the settings' controls: only where the top is in view (the list scrolls under the page title)
    auto snowOn = [&](const std::wstring& key, const D2D1_RECT_F& r, int state) {
        if (r.top >= viewTop && r.top <= viewBottom - 6.0f) SnowSurface(key, r, {}, state);
    };

    // Right-aligned controls; each returns the x where it starts
    auto valueBox = [&](const SettingsRow& row, float rightX, float cy, bool selected) -> float {
        const bool chord = LooksLikeChord(row.value);
        float inner = chord ? ChordWidth(row.value) : TextWidth(row.value, m_fmtSub);
        const float w = std::max(110.0f, inner + 56.0f);
        D2D1_RECT_F box = D2D1::RectF(rightX - w, cy - 15.0f, rightX, cy + 15.0f);
        FillRound(box, 6.0f, m_theme.controlBg);
        StrokeRound(box, 6.0f, selected ? WithAlpha(m_theme.accent, 0.6f) : m_theme.controlBorder);
        if (row.enabled) snowOn(L"box:" + std::to_wstring(row.id), box, static_cast<int>(std::hash<std::wstring>{}(row.value) % 100000));
        const D2D1_COLOR_F chevron = row.enabled ? m_theme.textFaint : WithAlpha(m_theme.textFaint, 0.5f);
        Glyph(kGlyphChevronLeft, m_fmtGlyphTiny, D2D1::RectF(box.left + 6.0f, box.top, box.left + 22.0f, box.bottom), chevron);
        Glyph(kGlyphChevronRight, m_fmtGlyphTiny, D2D1::RectF(box.right - 22.0f, box.top, box.right - 6.0f, box.bottom), chevron);
        if (chord) {
            DrawKeycaps(row.value, (box.left + box.right) / 2.0f + inner / 2.0f, cy);
        } else {
            m_fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            Text(row.value, m_fmtSub, D2D1::RectF(box.left + 22.0f, box.top, box.right - 22.0f, box.bottom), row.enabled ? m_theme.text : m_theme.placeholder);
            m_fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        float startX = box.left;
        // theme previews: background, surface, text and accent as small dots before the box
        for (size_t k = row.swatches.size(); k-- > 0;) {
            const uint32_t c = row.swatches[k];
            const float x = startX - 8.0f - 5.0f;
            const D2D1_ELLIPSE dot = D2D1::Ellipse(D2D1::Point2F(x, cy), 5.5f, 5.5f);
            m_pRenderTarget->FillEllipse(dot, Brush(D2D1::ColorF(c)));
            m_pRenderTarget->DrawEllipse(dot, Brush(m_theme.controlBorder), 1.0f);
            startX = x - 7.5f + 2.0f;
        }
        return startX;
    };
    auto segmented = [&](const SettingsRow& row, float rightX, float cy) -> float {
        const int n = static_cast<int>(row.options.size());
        D2D1_RECT_F track = D2D1::RectF(rightX - 4.0f - n * SettingsLayout::kSegmentW, cy - 15.0f, rightX, cy + 15.0f);
        FillRound(track, 6.0f, m_theme.segmentTrack);
        StrokeRound(track, 6.0f, m_theme.cardBorder);
        if (row.enabled) snowOn(L"seg:" + std::to_wstring(row.id), track, row.optionIndex);
        m_fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        for (int k = 0; k < n; ++k) {
            D2D1_RECT_F seg = D2D1::RectF(track.left + 2.0f + k * SettingsLayout::kSegmentW, track.top + 2.0f,
                                          track.left + 2.0f + (k + 1) * SettingsLayout::kSegmentW, track.bottom - 2.0f);
            const bool on = k == row.optionIndex;
            if (on) {
                FillRound(seg, 4.0f, m_theme.segmentOn);
                if (!m_theme.dark) StrokeRound(seg, 4.0f, m_theme.cardBorder);
            }
            Text(row.options[k], m_fmtSub, seg, on ? m_theme.text : m_theme.textDim);
        }
        m_fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        return track.left;
    };
    auto button = [&](const std::wstring& text, float rightX, float cy, D2D1_COLOR_F fg, D2D1_COLOR_F border, bool selected) -> float {
        float w = TextWidth(text, m_fmtFooter) + 28.0f;
        D2D1_RECT_F r = D2D1::RectF(rightX - w, cy - 15.0f, rightX, cy + 15.0f);
        FillRound(r, 6.0f, m_theme.controlBg);
        StrokeRound(r, 6.0f, selected ? WithAlpha(m_theme.accent, 0.6f) : border);
        m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(text, m_fmtFooter, r, fg);
        m_fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        return r.left;
    };
    auto toggle = [&](const SettingsRow& row, float rightX, float cy) -> float {
        D2D1_RECT_F track = D2D1::RectF(rightX - 40.0f, cy - 10.0f, rightX, cy + 10.0f);
        const float alpha = row.enabled ? 1.0f : 0.4f;
        if (row.enabled) snowOn(L"sw:" + std::to_wstring(row.id), D2D1::RectF(track.left + 3.0f, track.top, track.right - 3.0f, track.bottom), row.on ? 1 : 0);
        if (row.on) {
            FillRound(track, 10.0f, WithAlpha(m_theme.accent, alpha));
            m_pRenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(track.right - 10.0f, cy), 6.0f, 6.0f), Brush(WithAlpha(m_theme.onAccent, alpha)));
        } else {
            StrokeRound(track, 10.0f, WithAlpha(m_theme.switchOffRing, m_theme.switchOffRing.a * alpha));
            m_pRenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(track.left + 10.0f, cy), 6.0f, 6.0f), Brush(WithAlpha(m_theme.switchOffKnob, alpha)));
        }
        const std::wstring state = row.on ? L"On" : L"Off";
        float w = TextWidth(state, m_fmtSub);
        Text(state, m_fmtSub, D2D1::RectF(track.left - 10.0f - w, cy - 10.0f, track.left - 9.0f, cy + 10.0f), m_theme.textDim);
        return track.left - 10.0f - w;
    };
    // a hint that wraps onto the lines the row was sized for
    auto hintText = [&](const SettingsRow& row, const std::wstring& text, float x0, float top, float x1, D2D1_COLOR_F color) {
        const float lines = static_cast<float>(std::clamp(row.lines, 1, 3));
        Text(text, m_fmtSubWrap, D2D1::RectF(x0, top, std::max(x0 + 10.0f, x1), top + lines * SettingsLayout::kHintLineH + 1.0f), color);
    };

    m_pRenderTarget->PushAxisAlignedClip(D2D1::RectF(left - 4.0f, viewTop, width - 1.0f, viewBottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Row tops in content space; groups (rows between two headings) are drawn as cards
    std::vector<float> tops(vm.rows.size());
    {
        float t = 0;
        for (size_t i = 0; i < vm.rows.size(); ++i) {
            tops[i] = t;
            t += SettingsLayout::RowHeight(vm.rows[i]) + 2.0f;
        }
    }
    const float y0 = viewTop - vm.scroll;
    std::vector<bool> inCard(vm.rows.size(), false);
    std::vector<bool> lastInCard(vm.rows.size(), false);
    for (size_t i = 0; i < vm.rows.size(); ++i) {
        if (vm.rows[i].kind != RowKind::Header) continue;
        size_t end = i + 1;
        while (end < vm.rows.size() && vm.rows[end].kind != RowKind::Header) ++end;
        if (end == i + 1) continue;
        for (size_t k = i + 1; k < end; ++k) inCard[k] = true;
        lastInCard[end - 1] = true;
        const float top = y0 + tops[i + 1];
        const float bottom = y0 + tops[end - 1] + SettingsLayout::RowHeight(vm.rows[end - 1]);
        if (bottom < viewTop || top > viewBottom) continue;
        D2D1_RECT_F card = D2D1::RectF(left, top, right, bottom);
        FillRound(card, 8.0f, m_theme.cardBg);
        StrokeRound(card, 8.0f, m_theme.cardBorder);
        snowOn(L"card:" + vm.rows[i].label, D2D1::RectF(card.left + 6.0f, card.top, card.right - 6.0f, card.bottom), 0);
    }

    for (size_t i = 0; i < vm.rows.size(); ++i) {
        const SettingsRow& row = vm.rows[i];
        const float h = SettingsLayout::RowHeight(row);
        const float top = y0 + tops[i];
        if (top + h < viewTop || top > viewBottom) continue;

        D2D1_RECT_F rect = D2D1::RectF(left, top, right, top + h);
        const float cy = top + ((row.hint.empty() || row.kind == RowKind::Hotkey) ? h / 2.0f : 22.0f);
        const bool selected = static_cast<int>(i) == vm.selected && row.selectable();
        const D2D1_COLOR_F labelColor = row.enabled ? m_theme.text : m_theme.placeholder;

        if (row.kind == RowKind::Hero) {
            FillRound(rect, 10.0f, m_theme.cardBg);
            StrokeRound(rect, 10.0f, m_theme.cardBorder);
        }
        if (selected) FillRound(D2D1::RectF(rect.left + 3.0f, rect.top + 3.0f, rect.right - 3.0f, rect.bottom - 3.0f), 6.0f, m_theme.rowSelected);
        if (inCard[i] && !lastInCard[i]) {
            const float ly = top + h + 1.0f;
            m_pRenderTarget->DrawLine(D2D1::Point2F(rect.left + 14.0f, ly), D2D1::Point2F(rect.right - 14.0f, ly), Brush(m_theme.hairline), 1.0f);
        }

        const float ctrlRight = rect.right - SettingsLayout::kControlInset;
        switch (row.kind) {
            case RowKind::Header:
                if (row.label.empty()) break;
                Text(row.label, m_fmtSection, D2D1::RectF(rect.left + 2.0f, rect.top + 12.0f, rect.right - 70.0f, rect.bottom - 4.0f), m_theme.textDim);
                if (row.id != 0) {   // "+ Add" for a list
                    const float w = TextWidth(L"Add", m_fmtFooter);
                    const D2D1_RECT_F r = D2D1::RectF(rect.right - 14.0f - w - 18.0f, rect.top + 12.0f, rect.right - 6.0f, rect.bottom - 4.0f);
                    Glyph(kGlyphAdd, m_fmtGlyphTiny, D2D1::RectF(r.left, r.top, r.left + 14.0f, r.bottom), m_theme.accent);
                    Text(L"Add", m_fmtFooter, D2D1::RectF(r.left + 18.0f, r.top, r.right, r.bottom), m_theme.accent);
                }
                break;

            case RowKind::Hero: {
                const float tile = 46.0f;
                const D2D1_RECT_F t = D2D1::RectF(rect.left + 16.0f, top + 18.0f, rect.left + 16.0f + tile, top + 18.0f + tile);
                if (row.glyph == 0) {
                    DrawLogo(t);
                } else {
                    FillRound(t, 11.0f, WithAlpha(m_theme.accent, m_theme.dark ? 0.16f : 0.12f));
                    Glyph(glyphOk(row.glyph), m_fmtGlyphHero, t, m_theme.accent);
                }
                float controlLeft = ctrlRight;
                if (row.id != 0) controlLeft = toggle(row, ctrlRight, top + 18.0f + tile / 2.0f);
                const float tx = t.right + 14.0f;
                Text(row.label, m_fmtHeroTitle, D2D1::RectF(tx, top + 16.0f, controlLeft - 12.0f, top + 40.0f), m_theme.text);
                if (!row.value.empty()) {   // a small tag after the name (About: the version)
                    const float lw = TextWidth(row.label, m_fmtHeroTitle);
                    Text(row.value, m_fmtFooter, D2D1::RectF(tx + lw + 10.0f, top + 16.0f, controlLeft - 12.0f, top + 40.0f), m_theme.textFaint);
                }
                hintText(row, row.hint, tx, top + 42.0f, controlLeft - 12.0f, toneColor(row.tone));
                break;
            }

            case RowKind::Empty: {
                Glyph(glyphOk(row.glyph ? row.glyph : kGlyphInfo), m_fmtGlyphLarge, D2D1::RectF(rect.left, top + 10.0f, rect.right, top + 42.0f), m_theme.textFaint);
                m_fmtTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                Text(row.label, m_fmtTitle, D2D1::RectF(rect.left + 20.0f, top + 44.0f, rect.right - 20.0f, top + 64.0f), m_theme.text);
                m_fmtTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                m_fmtSubWrap->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                hintText(row, row.hint, rect.left + 40.0f, top + 66.0f, rect.right - 40.0f, m_theme.textDim);
                m_fmtSubWrap->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                break;
            }

            case RowKind::Preview: {
                // the wheel as it will look, scaled to the row
                const float size = PadVisuals::WheelSize(row.options.size());
                const float s = (h - 8.0f) / size;
                D2D1_MATRIX_3X2_F old;
                m_pRenderTarget->GetTransform(&old);
                const float ox = (rect.left + rect.right) / 2.0f - size * s / 2.0f;
                m_pRenderTarget->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(ox, rect.top + 4.0f) * old);
                PadVisuals::DrawWheel(m_pRenderTarget, m_pDWriteFactory, m_theme, row.options, row.optionIndex, 1.0f, row.value);
                m_pRenderTarget->SetTransform(old);
                break;
            }

            case RowKind::Note:
                if (row.hint.empty()) {
                    hintText(row, row.label, rect.left + 14.0f, rect.top + 8.0f, rect.right - 10.0f, m_theme.textDim);
                } else {
                    Text(row.label, m_fmtSub, D2D1::RectF(rect.left + 14.0f, rect.top + 6.0f, rect.right - 10.0f, rect.top + 24.0f), m_theme.textDim);
                    hintText(row, row.hint, rect.left + 14.0f, rect.top + 26.0f, rect.right - 10.0f, toneColor(row.tone));
                }
                break;

            case RowKind::Hotkey: {
                float capsLeft = DrawKeycaps(row.value, ctrlRight, rect.top + h / 2.0f);
                Text(row.label, m_fmtTitle, D2D1::RectF(rect.left + 14.0f, rect.top + 8.0f, capsLeft - 12.0f, rect.top + 28.0f), labelColor);
                if (!row.hint.empty()) {
                    Text(row.hint, m_fmtSub, D2D1::RectF(rect.left + 14.0f, rect.top + 29.0f, capsLeft - 12.0f, rect.bottom - 6.0f), toneColor(row.tone));
                }
                break;
            }

            case RowKind::AddHotkey:
                Glyph(kGlyphAdd, m_fmtGlyphSmall, D2D1::RectF(rect.left + 12.0f, rect.top, rect.left + 30.0f, rect.bottom), m_theme.accent);
            {
                std::wstring label = row.label;   // the icon already says "add"
                while (!label.empty() && (label.front() == L'+' || label.front() == L' ')) label.erase(0, 1);
                Text(label, m_fmtTitle, D2D1::RectF(rect.left + 38.0f, rect.top, rect.right - 14.0f, rect.bottom), m_theme.accent);
            }
                break;

            default: {
                // The control on the right first: the hint below the label must stop short of it
                float controlLeft = ctrlRight;
                if (row.kind == RowKind::Toggle) {
                    controlLeft = toggle(row, ctrlRight, cy);
                } else if (row.kind == RowKind::Choice && !row.options.empty()) {
                    controlLeft = segmented(row, ctrlRight, cy);
                } else if (row.kind == RowKind::Choice || row.kind == RowKind::Number) {
                    controlLeft = valueBox(row, ctrlRight, cy, selected);
                } else if (row.kind == RowKind::Text) {
                    controlLeft = ctrlRight - 250.0f;
                    D2D1_RECT_F box = D2D1::RectF(ctrlRight - 250.0f, cy - 15.0f, ctrlRight, cy + 15.0f);
                    const bool editing = vm.editingText && selected && vm.input;
                    FillRound(box, 6.0f, m_theme.controlBg);
                    StrokeRound(box, 6.0f, editing ? m_theme.accent : m_theme.controlBorder);
                    if (editing) {
                        DrawTextField(*vm.input, m_fmtInput, D2D1::RectF(box.left + 10.0f, box.top + 1.0f, box.right - 10.0f, box.bottom - 1.0f), L"", vm.showCursor);
                    } else {
                        Text(row.value, m_fmtSub, D2D1::RectF(box.left + 10.0f, box.top, box.right - 10.0f, box.bottom), m_theme.text);
                    }
                } else if (row.kind == RowKind::Button && row.value.empty()) {
                    // a captionless button (an action picker row without a shortcut): the row itself is the target
                } else if (row.kind == RowKind::Button) {
                    D2D1_COLOR_F fg = row.tone == 3 ? m_theme.danger : m_theme.hintText;
                    if (!row.enabled) fg = WithAlpha(fg, 0.45f);
                    controlLeft = button(row.value, ctrlRight, cy, fg, row.tone == 3 ? WithAlpha(m_theme.danger, 0.4f) : m_theme.controlBorder, selected);
                } else if (row.kind == RowKind::Capture) {
                    if (row.tone == 4) { // waiting for keys
                        controlLeft = button(row.value, ctrlRight, cy, m_theme.accent, m_theme.accent, false);
                    } else if (row.value.empty()) {
                        controlLeft = button(L"Not set", ctrlRight, cy, m_theme.textDim, m_theme.controlBorder, selected);
                    } else {
                        controlLeft = DrawKeycaps(row.value, ctrlRight, cy);
                    }
                } else if (row.kind == RowKind::Link) {
                    Glyph(kGlyphChevronRight, m_fmtGlyphTiny, D2D1::RectF(ctrlRight - 14.0f, cy - 10.0f, ctrlRight, cy + 10.0f), m_theme.textFaint);
                    controlLeft = ctrlRight - 16.0f;
                    if (!row.value.empty()) {
                        const float w = TextWidth(row.value, m_fmtSub);
                        Text(row.value, m_fmtSub, D2D1::RectF(controlLeft - w - 2.0f, cy - 10.0f, controlLeft, cy + 10.0f), toneColor(row.tone == 4 ? 4 : 0));
                        controlLeft -= w + 10.0f;
                    }
                }
                if (row.resettable) {   // changed from its default: Backspace (or this arrow) puts it back
                    Glyph(static_cast<wchar_t>(0xE7A7), m_fmtGlyphTiny, D2D1::RectF(controlLeft - 24.0f, cy - 10.0f, controlLeft - 6.0f, cy + 10.0f), m_theme.textFaint);
                    controlLeft -= 26.0f;
                }

                // Label (+ optional hint) on the left; a link may lead with its icon
                float textLeft = rect.left + 14.0f;
                if (row.kind == RowKind::Link && row.glyph) {
                    Glyph(glyphOk(row.glyph), m_fmtGlyphSmall, D2D1::RectF(rect.left + 12.0f, cy - 11.0f, rect.left + 34.0f, cy + 11.0f), m_theme.accent);
                    textLeft = rect.left + 44.0f;
                }
                float textTop = row.hint.empty() ? rect.top + (h - 20.0f) / 2.0f : rect.top + 11.0f;
                Text(row.label, m_fmtTitle, D2D1::RectF(textLeft, textTop, std::min(rect.left + (right - left) * 0.62f, controlLeft - 12.0f), textTop + 20.0f), labelColor);
                if (!row.hint.empty()) {
                    hintText(row, row.hint, textLeft, rect.top + 33.0f, controlLeft - 12.0f, toneColor(row.tone));
                }
                break;
            }
        }
    }
    m_pRenderTarget->PopAxisAlignedClip();

    // Scroll indicator
    const float contentH = SettingsLayout::ContentHeight(vm.rows);
    const float viewH = viewBottom - viewTop;
    if (contentH > viewH + 1.0f) {
        float thumbH = std::max(24.0f, viewH * viewH / contentH);
        float maxScroll = contentH - viewH;
        float thumbY = viewTop + (viewH - thumbH) * (std::clamp(vm.scroll, 0.0f, maxScroll) / maxScroll);
        FillRound(D2D1::RectF(width - 7.0f, thumbY, width - 4.0f, thumbY + thumbH), 1.5f, WithAlpha(m_theme.textDim, 0.45f));
    }
}

} // namespace Wincast::UI
