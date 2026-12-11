// wincast_film: renders short clips of Wincast's real screens, frame by frame, as transparent PNG sequences for the
// demo video. Same Renderer and view models as the app; the data is staged (no files or chats from this PC).
//
//   wincast_film.exe <output folder> [scale]
//
// Each clip goes to <output>/<clip>/f_0000.png ... at 30 frames per second. The window clips are the window alone
// (rounded corners, Windows' acrylic tint imitated, transparent outside); the controller overlays are drawn as they
// float over the desktop.

#include "ui/Renderer.h"
#include "ui/Themes.h"
#include "ui/PadVisuals.h"
#include "engine/ResultGroups.h"
#include "engine/ChatStore.h"
#include "engine/Calculator.h"
#include "engine/PadKeyboard.h"
#include "Config.h"
#include <windows.h>
#include <wincodec.h>
#include <filesystem>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")

using namespace Wincast;
using namespace Wincast::UI;

namespace {

IWICImagingFactory* g_wic = nullptr;
float g_scale = 2.0f;

SearchResultItem Item(const wchar_t* id, ItemType type, const wchar_t* title, const wchar_t* subtitle, const wchar_t* accessory, const wchar_t* glyph) {
    SearchResultItem r;
    r.id = id;
    r.type = type;
    r.title = title;
    r.subtitle = subtitle;
    r.accessory = accessory;
    r.iconGlyph = glyph;
    return r;
}

// Straight-alpha PNG (premultiplied pixels are converted by WIC), which Fusion's Loader expects
bool SavePng(IWICBitmap* bmp, const std::wstring& path) {
    IWICFormatConverter* conv = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    bool ok = SUCCEEDED(g_wic->CreateFormatConverter(&conv)) &&
              SUCCEEDED(conv->Initialize(bmp, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
              SUCCEEDED(g_wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(g_wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
              SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
              SUCCEEDED(frame->SetPixelFormat(&fmt)) && SUCCEEDED(frame->WriteSource(conv, nullptr)) && SUCCEEDED(frame->Commit()) &&
              SUCCEEDED(enc->Commit());
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (stream) stream->Release();
    if (conv) conv->Release();
    return ok;
}

D2D1_RENDER_TARGET_PROPERTIES Props() {
    const float dpi = 96.0f * g_scale;
    return D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
}

std::wstring FramePath(const std::wstring& dir, int f) {
    wchar_t name[32];
    swprintf_s(name, L"\\f_%04d.png", f);
    return dir + name;
}

// One frame of a window clip: the window (winW x winH DIPs) at the top left of a canvas of canvasW x canvasH DIPs
void WindowFrame(Renderer& r, const ThemeColors& theme, float canvasW, float canvasH, float winW, float winH, const std::wstring& path,
                 const std::function<void(float, float)>& draw) {
    const UINT pw = static_cast<UINT>(winW * g_scale), ph = static_cast<UINT>(winH * g_scale);
    IWICBitmap* window = nullptr;
    g_wic->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &window);
    ID2D1RenderTarget* rt = nullptr;
    r.Factory()->CreateWicBitmapRenderTarget(window, Props(), &rt);
    r.SetTheme(theme);
    r.AttachTarget(rt);
    r.SetDpi(96.0f * g_scale);
    r.BeginDraw();
    r.DrawBackground(winW, winH);
    draw(winW, winH);
    r.EndDraw();
    r.AttachTarget(nullptr);
    rt->Release();

    IWICBitmap* canvas = nullptr;
    g_wic->CreateBitmap(static_cast<UINT>(canvasW * g_scale), static_cast<UINT>(canvasH * g_scale), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &canvas);
    ID2D1RenderTarget* crt = nullptr;
    r.Factory()->CreateWicBitmapRenderTarget(canvas, Props(), &crt);
    crt->BeginDraw();
    crt->Clear(D2D1::ColorF(0, 0, 0, 0));
    const D2D1_RECT_F win = D2D1::RectF(0, 0, winW, winH);
    ID2D1SolidColorBrush* brush = nullptr;
    crt->CreateSolidColorBrush(theme.dark ? D2D1::ColorF(0x26282C, 0.97f) : D2D1::ColorF(0xFAFAFA, 0.97f), &brush);
    crt->FillRoundedRectangle(D2D1::RoundedRect(win, 8, 8), brush);
    ID2D1Bitmap* wb = nullptr;
    crt->CreateBitmapFromWicBitmap(window, &wb);
    ID2D1RoundedRectangleGeometry* clip = nullptr;
    r.Factory()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(win, 8, 8), &clip);
    crt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip), nullptr);
    crt->DrawBitmap(wb, win);
    crt->PopLayer();
    brush->SetColor(theme.border);
    crt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, winW - 0.5f, winH - 0.5f), 8, 8), brush, 1.0f);
    crt->EndDraw();
    SavePng(canvas, path);
    clip->Release(); wb->Release(); brush->Release(); crt->Release(); canvas->Release(); window->Release();
}

// One frame of an overlay clip: drawn into a transparent canvas of width x height DIPs
void OverlayFrame(Renderer& r, float width, float height, const std::wstring& path, const std::function<void(ID2D1RenderTarget*)>& draw) {
    IWICBitmap* canvas = nullptr;
    g_wic->CreateBitmap(static_cast<UINT>(width * g_scale), static_cast<UINT>(height * g_scale), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &canvas);
    ID2D1RenderTarget* rt = nullptr;
    r.Factory()->CreateWicBitmapRenderTarget(canvas, Props(), &rt);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    draw(rt);
    rt->EndDraw();
    SavePng(canvas, path);
    rt->Release(); canvas->Release();
}

float Ramp(int f, int a, int b) { return f <= a ? 0.0f : f >= b ? 1.0f : static_cast<float>(f - a) / static_cast<float>(b - a); }
float EaseOut(float u) { return 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u); }

std::wstring Dir(const std::wstring& out, const wchar_t* clip) {
    const std::wstring d = out + L"\\" + clip;
    std::filesystem::create_directories(d);
    return d;
}

// Typing schedule: the text shown at frame f when `text` starts at `start` with one character every `per` frames
std::wstring Typed(const std::wstring& text, int f, int start, float per) {
    if (f < start) return L"";
    const size_t n = static_cast<size_t>((f - start) / per) + 1;
    return text.substr(0, std::min(n, text.size()));
}
int TypedEnd(const std::wstring& text, int start, float per) { return start + static_cast<int>((text.size() - 1) * per + 0.999f); }

} // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring out = argc > 1 ? argv[1] : L".";
    g_scale = argc > 2 ? static_cast<float>(_wtof(argv[2])) : 2.0f;
    std::filesystem::create_directories(out);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_wic));
    Engine::ChatStore::SetFolderForTests((std::filesystem::temp_directory_path() / L"wincast_film_chats").wstring());

    Renderer r;
    r.SetSurface(true, false);
    if (!r.InitializeResources()) { std::cerr << "fonts/factories failed" << std::endl; return 1; }
    const ThemeColors theme = ThemeColors::Dark();
    IDWriteFactory* dw = nullptr;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&dw));

    // ---------------------------------------------------------------- launch: three searches typed one after another
    {
        struct Query { std::wstring text; int start; std::vector<SearchResultItem> results; std::wstring status; };
        std::vector<Query> qs;
        qs.push_back({ L"spotify", 4, {
            Item(L"spotify", ItemType::Application, L"Spotify", L"Microsoft Store app", L"App", L"🚀"),
            Item(L"ai", ItemType::OllamaPrompt, L"Ask AI about “spotify”", L"gemma4 · on this PC", L"AI", L"✨"),
            Item(L"web_fallback", ItemType::WebSearchResult, L"Search the web for “spotify”", L"Google", L"Web Search", L"🌐") }, L"3 results" });
        {
            std::vector<SearchResultItem> calc;
            SearchResultItem c = Item(L"calc_result", ItemType::MathResult, L"= 288", L"12% of 2400", L"Calculation", L"🧮");
            if (auto v = Engine::Calculator::Evaluate(L"12% of 2400")) { c.title = L"= " + v->displayValue; c.subtitle = v->description; }
            calc.push_back(c);
            calc.push_back(Item(L"web_fallback", ItemType::WebSearchResult, L"Search the web for “12% of 2400”", L"Google", L"Web Search", L"🌐"));
            qs.push_back({ L"12% of 2400", 36, calc, L"Enter copies the result" });
        }
        qs.push_back({ L"wifi", 80, {
            Item(L"wifi_off", ItemType::SystemCommand, L"Turn Wi-Fi off", L"Wi-Fi is on", L"System", L"📶"),
            Item(L"wifi_settings", ItemType::Application, L"Wi-Fi", L"Settings › Network & internet", L"Setting", L"⚙️"),
            Item(L"bt", ItemType::Application, L"Bluetooth & devices", L"Settings", L"Setting", L"⚙️") }, L"3 results" });
        for (auto& q : qs) Engine::GroupResults(q.results);
        float maxH = Layout::kBarHeight;
        for (auto& q : qs) maxH = std::max(maxH, Layout::kBarHeight + 2 * Layout::kListPad + Layout::kFooterHeight + Layout::ListHeight(q.results, 0, static_cast<int>(q.results.size())));
        const std::wstring dir = Dir(out, L"launch");
        const int frames = 118;
        for (int f = 0; f < frames; ++f) {
            int qi = 0;
            for (int i = 0; i < static_cast<int>(qs.size()); ++i) if (f >= qs[i].start - 2) qi = i;
            const Query& q = qs[qi];
            const std::wstring shown = Typed(q.text, f, q.start, 2.0f);
            Util::TextInput input;
            input.SetText(shown);
            std::vector<SearchResultItem> none;
            const bool list = shown.size() >= 2;
            const auto& items = list ? q.results : none;
            const float h = list ? Layout::kBarHeight + 2 * Layout::kListPad + Layout::kFooterHeight + Layout::ListHeight(items, 0, static_cast<int>(items.size()))
                                 : Layout::kBarHeight;
            const bool typing = f >= q.start && f <= TypedEnd(q.text, q.start, 2.0f) + 2;
            WindowFrame(r, theme, 750, maxH, 750, h, FramePath(dir, f), [&](float w, float hh) {
                SearchViewModel vm;
                vm.query = &input;
                vm.showCursor = typing || (f / 15) % 2 == 0;
                vm.list = &items;
                vm.selected = 0;
                vm.selectedHint = q.results[0].type == ItemType::MathResult ? L"Copy" : L"Open";
                vm.status = q.status;
                vm.pills = { { L"↵", vm.selectedHint }, { L"Tab", L"Ask AI" }, { L"Ctrl+K", L"Actions" } };
                r.DrawSearchView(vm, w, hh, hh);
            });
        }
        std::wcout << L"launch " << frames << std::endl;
    }

    // ---------------------------------------------------------------- ai: a task typed, its steps ticking off, the answer
    {
        const std::wstring dir = Dir(out, L"ai");
        const std::wstring ask = L"sort my videos by orientation";
        const int askStart = 4;
        const float askPer = 1.5f;
        const int sent = TypedEnd(ask, askStart, askPer) + 5;
        const std::vector<std::pair<int, std::wstring>> steps = {
            { sent + 12, L"✓ Found 24 videos in Downloads" },
            { sent + 19, L"✓ Made folders Vertical and Horizontal" },
            { sent + 26, L"✓ Moved 14 videos to Vertical" },
            { sent + 33, L"✓ Moved 10 videos to Horizontal" } };
        const std::wstring answer = L"Done: 14 vertical and 10 horizontal. Say “undo ai” to put them back.";
        const int ansStart = sent + 39;
        const int ansEnd = ansStart + static_cast<int>(answer.size() / 3) + 1;
        const int frames = ansEnd + 26;
        for (int f = 0; f < frames; ++f) {
            std::vector<Engine::ChatMessage> msgs;
            Util::TextInput input;
            if (f < sent) input.SetText(Typed(ask, f, askStart, askPer));
            const bool generating = f >= sent && f < ansEnd;
            if (f >= sent) {
                Engine::ChatMessage u;
                u.role = L"user";
                u.content = L"Sort my videos by orientation";
                msgs.push_back(u);
                Engine::ChatMessage a;
                a.role = L"assistant";
                for (auto& [at, s] : steps) if (f >= at) a.actionLog.push_back(s);
                if (f >= ansStart) a.content = answer.substr(0, std::min(answer.size(), static_cast<size_t>((f - ansStart + 1) * 3)));
                if (f >= ansEnd) a.stats = L"4.2 s";
                if (f >= sent + 12) {
                    a.toolCallsJson = "[{}]";
                    msgs.push_back(a);
                }
            }
            WindowFrame(r, theme, 750, 560, 750, 560, FramePath(dir, f), [&](float w, float h) {
                AiViewModel vm;
                vm.messages = &msgs;
                vm.input = &input;
                vm.model = L"gemma4:12b";
                vm.generating = generating;
                vm.showCursor = f < sent ? true : (f / 15) % 2 == 0;
                vm.tick = f / 4;
                float scroll = 1.0e6f;
                r.DrawAiView(vm, w, h, scroll, true);
                r.DrawFooter(generating ? L"Working" : L"AI can be wrong", { { L"Ctrl+N", L"New chat" }, { L"Ctrl+H", L"History" }, { L"Esc", L"Back" } },
                             h - Layout::kFooterHeight, w);
            });
        }
        std::wcout << L"ai " << frames << std::endl;
    }

    // ---------------------------------------------------------------- ai_check: a step that changed nothing is reported as such
    {
        const std::wstring dir = Dir(out, L"ai_check");
        const std::vector<std::pair<int, std::wstring>> steps = {
            { 6, L"✓ Clicked the message box" },
            { 13, L"✓ Typed “Running 10 min late”" },
            { 20, L"⚠ Pressed Enter, but nothing changed" } };
        const std::wstring answer = L"I typed it, but it doesn't look sent: the text is still in the box. Check the app before I try again.";
        const int ansStart = 28;
        const int ansEnd = ansStart + static_cast<int>(answer.size() / 3) + 1;
        const int frames = ansEnd + 30;
        for (int f = 0; f < frames; ++f) {
            std::vector<Engine::ChatMessage> msgs(1);
            msgs[0].role = L"user";
            msgs[0].content = L"Tell the team I'm running 10 min late";
            Engine::ChatMessage a;
            a.role = L"assistant";
            a.toolCallsJson = "[{}]";
            for (auto& [at, s] : steps) if (f >= at) a.actionLog.push_back(s);
            if (f >= ansStart) a.content = answer.substr(0, std::min(answer.size(), static_cast<size_t>((f - ansStart + 1) * 3)));
            if (f >= ansEnd) a.stats = L"3.6 s";
            if (f >= 6) msgs.push_back(a);
            Util::TextInput input;
            const bool generating = f < ansEnd;
            WindowFrame(r, theme, 750, 420, 750, 420, FramePath(dir, f), [&](float w, float h) {
                AiViewModel vm;
                vm.messages = &msgs;
                vm.input = &input;
                vm.model = L"gemma4:12b";
                vm.generating = generating;
                vm.tick = f / 4;
                float scroll = 1.0e6f;
                r.DrawAiView(vm, w, h, scroll, true);
                r.DrawFooter(generating ? L"Working" : L"AI can be wrong", { { L"Esc", L"Back" } }, h - Layout::kFooterHeight, w);
            });
        }
        std::wcout << L"ai_check " << frames << std::endl;
    }

    // ---------------------------------------------------------------- the controller overlays
    {   // the wheel: opens, the stick sweeps to File Explorer, let go
        const std::wstring dir = Dir(out, L"wheel");
        const std::vector<std::wstring> labels = { L"Ask Wincast's AI", L"Screenshot (snip)", L"File Explorer", L"Quick settings", L"Show the desktop",
                                                   L"On-screen keyboard", L"Notifications", L"Wincast settings" };
        const int frames = 54;
        for (int f = 0; f < frames; ++f) {
            const int sel = f < 12 ? -1 : f < 18 ? 0 : f < 24 ? 1 : 2;
            const float alpha = EaseOut(Ramp(f, 0, 6)) * (1.0f - Ramp(f, 44, 49));
            OverlayFrame(r, PadVisuals::kWheelSize, PadVisuals::kWheelSize, FramePath(dir, f), [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawWheel(rt, dw, theme, labels, sel, alpha);
            });
        }
        std::wcout << L"wheel " << frames << std::endl;
    }
    {   // the keyboard: "spot" typed with the sticks, then the suggestion picked
        const std::wstring dir = Dir(out, L"keyboard");
        PadVisuals::KeyboardView kv;
        for (int g = 0; g < 8; ++g) kv.groups[g] = Engine::Pad::Keyboard::Group(g, false);
        auto groupOf = [&](wchar_t ch) {
            for (int g = 0; g < 8; ++g) if (kv.groups[g].find(ch) != std::wstring::npos) return g;
            return 0;
        };
        const std::wstring word = L"spotify";
        const int letters[] = { 10, 18, 26, 34 };   // s p o t
        const int frames = 62;
        for (int f = 0; f < frames; ++f) {
            size_t typed = 0;
            for (int i = 0; i < 4; ++i) if (f >= letters[i]) typed = i + 1;
            const bool picked = f >= 46;
            kv.word = picked ? word : word.substr(0, typed);
            const wchar_t next = typed < 4 ? word[typed] : word[3];
            kv.selected = groupOf(next);
            kv.suggestions = typed >= 2 ? std::vector<std::wstring>{ L"spotify", typed >= 4 ? L"spot" : L"speak" } : std::vector<std::wstring>{};
            const float alpha = EaseOut(Ramp(f, 0, 6)) * (1.0f - Ramp(f, 56, 61));
            const D2D1_SIZE_F ks = PadVisuals::KeyboardSize();
            OverlayFrame(r, ks.width, ks.height, FramePath(dir, f), [&](ID2D1RenderTarget* rt) { PadVisuals::DrawKeyboard(rt, dw, theme, kv, alpha); });
        }
        std::wcout << L"keyboard " << frames << std::endl;
    }
    {   // the window switcher: hold LB, step through the open windows
        const std::wstring dir = Dir(out, L"switcher");
        std::vector<PadVisuals::SwitcherItem> sw = { { L"Wincast — README.md", L"code" }, { L"Inbox - Mail", L"mail" },
                                                     { L"Reel 12 - DaVinci Resolve", L"resolve" }, { L"Downloads", L"explorer" },
                                                     { L"Spotify", L"spotify" }, { L"Untitled - Notepad", L"notepad" } };
        const D2D1_SIZE_F ss = PadVisuals::SwitcherSize(sw.size());
        const int frames = 46;
        for (int f = 0; f < frames; ++f) {
            const int sel = std::min(4, 1 + std::max(0, (f - 8) / 7));
            const float alpha = EaseOut(Ramp(f, 0, 5)) * (1.0f - Ramp(f, 40, 45));
            OverlayFrame(r, ss.width, ss.height, FramePath(dir, f), [&](ID2D1RenderTarget* rt) { PadVisuals::DrawSwitcher(rt, dw, theme, sw, sel, alpha); });
        }
        std::wcout << L"switcher " << frames << std::endl;
    }
    {   // the card that asks before taking control, through its animation
        const std::wstring dir = Dir(out, L"card");
        const D2D1_SIZE_F card = PadVisuals::CardSize();
        const int frames = 60;
        for (int f = 0; f < frames; ++f) {
            OverlayFrame(r, card.width, card.height, FramePath(dir, f), [&](ID2D1RenderTarget* rt) {
                PadVisuals::CardState st;
                st.t = f / 30.0f;
                st.countdown = 1.0f - st.t / 12.0f;
                st.chip = L"Xbox-style controller · wired";
                st.hover = f >= 40 ? 0 : -1;
                PadVisuals::DrawCard(rt, dw, theme, st);
            });
        }
        std::wcout << L"card " << frames << std::endl;
    }

    if (dw) dw->Release();
    g_wic->Release();
    CoUninitialize();
    return 0;
}
