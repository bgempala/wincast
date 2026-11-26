// wincast_snap: draws Wincast's screens offscreen with the real Renderer and saves them as PNG files,
// in the dark and the light theme, so the look can be checked without opening the window on the desktop.
//
//   wincast_snap.exe <output folder> [scale]
//
// The frosted backdrop Windows draws behind the real window is imitated with a soft gradient.

#include "ui/Renderer.h"
#include "ui/SettingsController.h"
#include "engine/ResultGroups.h"
#include "engine/TextTools.h"
#include "engine/ChatStore.h"
#include "Config.h"
#include <windows.h>
#include <wincodec.h>
#include <filesystem>
#include "ui/PadVisuals.h"
#include "engine/PadKeyboard.h"
#include <iostream>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")

using namespace Wincast;
using namespace Wincast::UI;

namespace {

IWICImagingFactory* g_wic = nullptr;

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

bool SavePng(IWICBitmap* bmp, const std::wstring& path) {
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    bool ok = SUCCEEDED(g_wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(g_wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
              SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
              SUCCEEDED(frame->WriteSource(bmp, nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (stream) stream->Release();
    return ok;
}

// One screen: the window drawn by `draw` at width x height DIPs, composed over an imitation desktop.
template <class Draw>
void Snap(Renderer& r, const ThemeColors& theme, float width, float height, float scale, const std::wstring& path, Draw draw) {
    const UINT pw = static_cast<UINT>(width * scale), ph = static_cast<UINT>(height * scale);
    const float margin = 36.0f;
    const UINT cw = static_cast<UINT>((width + 2 * margin) * scale), ch = static_cast<UINT>((height + 2 * margin) * scale);
    const float dpi = 96.0f * scale;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);

    // 1. The window's own pixels (transparent where the backdrop shows through)
    IWICBitmap* window = nullptr;
    g_wic->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &window);
    ID2D1RenderTarget* rt = nullptr;
    r.Factory()->CreateWicBitmapRenderTarget(window, props, &rt);
    r.SetTheme(theme);
    r.AttachTarget(rt);
    r.SetDpi(dpi);
    r.BeginDraw();
    r.DrawBackground(width, height);
    draw(width, height);
    r.EndDraw();
    r.AttachTarget(nullptr);
    rt->Release();

    // 2. Desktop imitation + blur-like backdrop + the window, with rounded corners, border and shadow
    IWICBitmap* canvas = nullptr;
    g_wic->CreateBitmap(cw, ch, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &canvas);
    ID2D1RenderTarget* crt = nullptr;
    r.Factory()->CreateWicBitmapRenderTarget(canvas, props, &crt);
    crt->BeginDraw();
    ID2D1GradientStopCollection* stops = nullptr;
    D2D1_GRADIENT_STOP gs[2];
    gs[0] = { 0.0f, theme.dark ? D2D1::ColorF(0x3B4552) : D2D1::ColorF(0xE6E9EE) };
    gs[1] = { 1.0f, theme.dark ? D2D1::ColorF(0x2E2833) : D2D1::ColorF(0xDCD8E3) };
    crt->CreateGradientStopCollection(gs, 2, &stops);
    ID2D1LinearGradientBrush* grad = nullptr;
    crt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(width + 2 * margin, height + 2 * margin)), stops, &grad);
    crt->FillRectangle(D2D1::RectF(0, 0, width + 2 * margin, height + 2 * margin), grad);
    ID2D1SolidColorBrush* brush = nullptr;
    crt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, theme.dark ? 0.06f : 0.018f), &brush);
    const D2D1_RECT_F win = D2D1::RectF(margin, margin, margin + width, margin + height);
    for (int i = 6; i >= 1; --i) {
        const float g = i * 3.0f;
        crt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(win.left - g, win.top - g + 8, win.right + g, win.bottom + g + 8), 8 + g, 8 + g), brush);
    }
    // Acrylic: what is behind, lightened or darkened towards the theme (Windows' own tint)
    brush->SetColor(theme.dark ? D2D1::ColorF(0x2C2C2C, 0.80f) : D2D1::ColorF(0xFCFCFC, 0.80f));
    crt->FillRoundedRectangle(D2D1::RoundedRect(win, 8, 8), brush);
    ID2D1Bitmap* wb = nullptr;
    crt->CreateBitmapFromWicBitmap(window, &wb);
    ID2D1RoundedRectangleGeometry* clip = nullptr;
    r.Factory()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(win, 8, 8), &clip);
    crt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip), nullptr);
    crt->DrawBitmap(wb, win);
    crt->PopLayer();
    brush->SetColor(theme.border);
    crt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(win.left + 0.5f, win.top + 0.5f, win.right - 0.5f, win.bottom - 0.5f), 8, 8), brush, 1.0f);
    crt->EndDraw();
    SavePng(canvas, path);
    std::wcout << path << std::endl;

    clip->Release(); wb->Release(); brush->Release(); grad->Release(); stops->Release(); crt->Release(); canvas->Release(); window->Release();
}

// The controller overlay on an imitation desktop: `draw` paints into a transparent layer of width x height DIPs
template <class Draw>
void SnapOverlay(Renderer& r, const ThemeColors& theme, float width, float height, float scale, const std::wstring& path, Draw draw) {
    const UINT pw = static_cast<UINT>(width * scale), ph = static_cast<UINT>(height * scale);
    const float dpi = 96.0f * scale;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    IWICBitmap* canvas = nullptr;
    g_wic->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &canvas);
    ID2D1RenderTarget* rt = nullptr;
    r.Factory()->CreateWicBitmapRenderTarget(canvas, props, &rt);
    rt->BeginDraw();
    ID2D1GradientStopCollection* stops = nullptr;
    D2D1_GRADIENT_STOP gs[2];
    gs[0] = { 0.0f, theme.dark ? D2D1::ColorF(0x3B4552) : D2D1::ColorF(0xE6E9EE) };
    gs[1] = { 1.0f, theme.dark ? D2D1::ColorF(0x2E2833) : D2D1::ColorF(0xDCD8E3) };
    rt->CreateGradientStopCollection(gs, 2, &stops);
    ID2D1LinearGradientBrush* grad = nullptr;
    rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(width, height)), stops, &grad);
    rt->FillRectangle(D2D1::RectF(0, 0, width, height), grad);
    draw(rt);
    rt->EndDraw();
    SavePng(canvas, path);
    std::wcout << path << std::endl;
    grad->Release(); stops->Release(); rt->Release(); canvas->Release();
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring outDir = argc > 1 ? argv[1] : L".";
    const float scale = argc > 2 ? static_cast<float>(_wtof(argv[2])) : 1.0f;
    std::filesystem::create_directories(outDir);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_wic));

    // The settings screens count saved chats: point them at an empty folder so every run looks the same
    Engine::ChatStore::SetFolderForTests((std::filesystem::temp_directory_path() / L"wincast_snap_chats").wstring());

    Renderer r;
    r.SetSurface(true, false);
    if (!r.InitializeResources()) { std::cerr << "fonts/factories failed" << std::endl; return 1; }

    // ---- Content ----
    std::vector<SearchResultItem> results = {
        Item(L"notepad", ItemType::Application, L"Notepad", L"C:\\Windows\\System32\\notepad.exe", L"App", L"🚀"),
        Item(L"ai", ItemType::OllamaPrompt, L"Ask AI about “note”", L"llama3 · on this PC", L"AI", L"✨"),
        Item(L"notif", ItemType::Application, L"Notification settings", L"System › Notifications", L"System", L"⚙️"),
        Item(L"sticky", ItemType::Application, L"Sticky Notes", L"Microsoft Store app", L"App", L"🚀"),
        Item(L"notes", ItemType::File, L"meeting-notes.md", L"Documents › Work", L"File", L"📄"),
        Item(L"lock", ItemType::SystemCommand, L"Lock", L"Lock the PC", L"System", L"🔒"),
        Item(L"web_fallback", ItemType::WebSearchResult, L"Search the web for “note”", L"Google", L"Web Search", L"🌐"),
    };
    Engine::GroupResults(results);
    Util::TextInput query;
    query.SetText(L"note");

    // "/ai": the ask row, then the saved chats
    std::vector<SearchResultItem> chats = {
        Item(L"ai_prompt", ItemType::OllamaPrompt, L"Ask Wincast AI…", L"Local AI via Ollama • answers questions and can open apps, search the web, snap windows…", L"AI", L"✨"),
        Item(L"chat:1", ItemType::AiChat, L"open notepad and snap it to the left", L"Today 14:32 · 4 messages", L"Chat", L""),
        Item(L"chat:2", ItemType::AiChat, L"What's using all my memory?", L"Yesterday 21:10 · 6 messages", L"Chat", L""),
        Item(L"chat:3", ItemType::AiChat, L"Write a polite reply saying I'll send the invoice on Monday", L"Wed 11:05 · 2 messages", L"Chat", L""),
        Item(L"chat:4", ItemType::AiChat, L"टाइमर 10 मिनट का सेट करो", L"3 Nov · 2 messages", L"Chat", L""),
    };
    Engine::GroupResults(chats);
    Util::TextInput aiQuery;
    aiQuery.SetText(L"/ai ");
    Util::TextInput empty;

    std::vector<ActionItem> actions = {
        { ActionType::Open, L"Open Application", L"↵" },
        { ActionType::RunAsAdmin, L"Run as Administrator", L"Ctrl+Shift+↵" },
        { ActionType::OpenFolder, L"Show in Explorer", L"Ctrl+O" },
        { ActionType::CopyPath, L"Copy Path", L"Ctrl+C" },
        { ActionType::AskAi, L"Ask AI about “note”", L"Tab" },
    };

    std::vector<Engine::ChatMessage> chat(4);
    chat[0].role = L"user";
    chat[0].content = L"Write a PowerShell one-liner that lists the 5 biggest files in Downloads";
    chat[1].role = L"assistant";
    chat[1].content = L"This sorts the files by size and shows each one in megabytes:\n```powershell\nGet-ChildItem \"$HOME\\Downloads\" -File |\n  Sort-Object Length -Descending |\n  Select-Object -First 5 Name, @{n='MB'; e={[math]::Round($_.Length / 1MB, 1)}}\n```";
    chat[1].stats = L"2.4 s · 41 tok/s";
    chat[2].role = L"user";
    chat[2].content = L"Open the folder and select the biggest one";
    chat[3].role = L"assistant";
    chat[3].content = L"Done. It's selected in File Explorer.";
    chat[3].actionLog = { L"✓ Opened Downloads in File Explorer", L"✓ Selected Setup_2026.exe (1.2 GB)" };
    chat[3].stats = L"3.1 s";
    Util::TextInput aiInput;

    std::vector<Engine::ChatMessage> writing(2);
    writing[0].role = L"user";
    writing[0].content = L"Change tone · Friendly";
    writing[1].role = L"assistant";
    const std::wstring before = L"Hi all, the deploy is moved to Friday because QA found two blockers. Please don't merge anything into main until then. Thanks.";
    const std::wstring after = L"Hi everyone! Quick heads-up: we're moving the deploy to Friday so QA can sort out two blockers. Could you hold off on merging into main until then? Thanks so much!";
    writing[1].content = after;
    for (const auto& d : Engine::TextTools::DiffWords(before, after)) writing[1].diff.push_back({ static_cast<int>(d.kind), d.text });
    writing[1].stats = L"1.8 s";

    for (int t = 0; t < 2; ++t) {
        const bool dark = t == 0;
        const ThemeColors theme = dark ? ThemeColors::Dark() : ThemeColors::Light();
        const std::wstring suffix = dark ? L"_dark.png" : L"_light.png";

        auto searchVm = [&](bool withActions) {
            SearchViewModel vm;
            vm.query = &query;
            vm.list = &results;
            vm.selected = 0;
            vm.hover = 3;
            vm.selectedHint = withActions ? L"" : L"Open";
            vm.status = std::to_wstring(results.size()) + L" results";
            vm.pills = { { L"↵", L"Open" }, { L"Tab", L"Ask AI" }, { L"Ctrl+K", L"Actions" } };
            vm.showActions = withActions;
            vm.actions = &actions;
            return vm;
        };
        const float listH = Layout::kBarHeight + 2 * Layout::kListPad + Layout::kFooterHeight + Layout::ListHeight(results, 0, static_cast<int>(results.size()));

        Snap(r, theme, 750, Layout::kBarHeight, scale, outDir + L"\\1_bar" + suffix, [&](float w, float h) {
            SearchViewModel vm;
            vm.query = &empty;
            r.DrawSearchView(vm, w, h, h);
        });
        Snap(r, theme, 750, listH, scale, outDir + L"\\2_search" + suffix, [&](float w, float h) {
            r.DrawSearchView(searchVm(false), w, h, h);
        });
        Snap(r, theme, 750, listH, scale, outDir + L"\\3_actions" + suffix, [&](float w, float h) {
            r.DrawSearchView(searchVm(true), w, h, h);
        });
        Snap(r, theme, 750, 620, scale, outDir + L"\\4_chat" + suffix, [&](float w, float h) {
            AiViewModel vm;
            vm.messages = &chat;
            vm.input = &aiInput;
            vm.model = L"llama3:latest";
            float scroll = 0;
            r.DrawAiView(vm, w, h, scroll, false);
            r.DrawFooter(L"AI can be wrong", { { L"Ctrl+M", L"Model" }, { L"Ctrl+N", L"New chat" },
                                                              { L"Ctrl+H", L"History" }, { L"Ctrl+R", L"Report" }, { L"Esc", L"Back" } }, h - Layout::kFooterHeight, w);
        });
        const float chatsH = Layout::kBarHeight + 2 * Layout::kListPad + Layout::kFooterHeight + Layout::ListHeight(chats, 0, static_cast<int>(chats.size()));
        Snap(r, theme, 750, chatsH, scale, outDir + L"\\8_chats" + suffix, [&](float w, float h) {
            SearchViewModel vm;
            vm.query = &aiQuery;
            vm.chip = L"AI";
            vm.list = &chats;
            vm.selected = 1;
            vm.selectedHint = L"Continue";
            vm.status = L"Ollama ready • gemma3:4b";
            vm.pills = { { L"↵", L"Continue" }, { L"Shift+Del", L"Delete" }, { L"Ctrl+K", L"Actions" } };
            r.DrawSearchView(vm, w, h, h);
        });
        Snap(r, theme, 750, 620, scale, outDir + L"\\5_writing" + suffix, [&](float w, float h) {
            AiViewModel vm;
            vm.messages = &writing;
            vm.input = &aiInput;
            vm.model = L"llama3:latest";
            vm.title = L"Writing tools";
            vm.icon = L"✍️";
            vm.placeholder = L"Refine it: “make it friendlier”, “shorter”, “in French”…";
            float scroll = 0;
            r.DrawAiView(vm, w, h, scroll, false);
            r.DrawFooter(L"Replaces the selection in Outlook", { { L"↵", L"Replace" }, { L"Ctrl+C", L"Copy" }, { L"Ctrl+R", L"Retry" }, { L"Esc", L"Back" } }, h - Layout::kFooterHeight, w);
        });
        Snap(r, theme, 750, 620, scale, outDir + L"\\6_chat_empty" + suffix, [&](float w, float h) {
            std::vector<Engine::ChatMessage> none;
            AiViewModel vm;
            vm.messages = &none;
            vm.input = &aiInput;
            vm.model = L"llama3:latest";
            float scroll = 0;
            r.DrawAiView(vm, w, h, scroll, false);
            r.DrawFooter(L"Runs on this PC through Ollama", { { L"Ctrl+N", L"New chat" }, { L"Esc", L"Back" } }, h - Layout::kFooterHeight, w);
        });

        SettingsController settings;
        settings.Open({});
        for (int tab = 0; tab < 6; ++tab) {
            if (tab == 1) { settings.OnKeyDown(VK_TAB, false, false); continue; }
            Snap(r, theme, 750, 640, scale, outDir + L"\\7_settings" + std::to_wstring(tab) + suffix, [&](float w, float h) {
                SettingsViewModel vm = settings.BuildModel(true, h);
                r.DrawSettings(vm, w, h);
                r.DrawFooter(settings.StatusText(), settings.Pills(), h - Layout::kFooterHeight, w);
            });
            settings.OnKeyDown(VK_TAB, false, false);
        }

        // The first-run welcome, step by step (a portable build never asks Task Scheduler)
        {
            SettingsController welcome;
            welcome.OpenWelcome({});
            for (int step = 0; step < 4; ++step) {
                Snap(r, theme, 750, 640, scale, outDir + L"\\6_welcome" + std::to_wstring(step) + suffix, [&](float w, float h) {
                    SettingsViewModel vm = welcome.BuildModel(true, h);
                    r.DrawSettings(vm, w, h);
                    r.DrawFooter(welcome.StatusText(), welcome.Pills(), h - Layout::kFooterHeight, w);
                });
                welcome.OnKeyDown(VK_TAB, false, false);
            }
        }

        // The AI page further down: the Connectors section, with two sample connectors
        auto& cfg = ConfigManager::Instance().GetMutableConfig();
        const std::string oldServers = cfg.mcpServersJson;
        cfg.mcpServersJson = R"({"playwright":{"command":"npx","args":["@playwright/mcp@latest"]},)"
                             R"("DaVinci Resolve":{"command":"C:\\Program Files\\Blackmagic Design\\DaVinci Resolve\\ResolveMCP.exe","trust":"trusted"}})";
        SettingsController connectors;
        connectors.Open({});
        connectors.OnKeyDown(VK_TAB, false, false);
        connectors.OnKeyDown(VK_TAB, false, false);
        for (int i = 0; i < 40; ++i) {
            SettingsViewModel probe = connectors.BuildModel(false, 640);
            if (probe.selected >= 0 && probe.selected < static_cast<int>(probe.rows.size()) && probe.rows[probe.selected].label == L"Refresh connector tools") break;
            connectors.OnKeyDown(VK_DOWN, false, false);
        }
        Snap(r, theme, 750, 640, scale, outDir + L"\\7_settings2_connectors" + suffix, [&](float w, float h) {
            SettingsViewModel vm = connectors.BuildModel(true, h);
            r.DrawSettings(vm, w, h);
            r.DrawFooter(connectors.StatusText(), connectors.Pills(), h - Layout::kFooterHeight, w);
        });
        cfg.mcpServersJson = oldServers;

        // The controller overlay: the connect card through its animation, the hint panel, the wheel, a toast
        {
            IDWriteFactory* dw = nullptr;
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&dw));
            const D2D1_SIZE_F card = PadVisuals::CardSize();
            const float times[4] = { 0.3f, 0.7f, 1.0f, 3.0f };
            for (int i = 0; i < 4; ++i) {
                SnapOverlay(r, theme, card.width, card.height, scale, outDir + L"\\8_pad_card" + std::to_wstring(i) + suffix, [&](ID2D1RenderTarget* rt) {
                    PadVisuals::CardState st;
                    st.t = times[i];
                    st.countdown = 1.0f - times[i] / 12.0f;
                    st.chip = L"Xbox-style controller \u00B7 wired";
                    st.hover = i == 3 ? 0 : -1;
                    PadVisuals::DrawCard(rt, dw, theme, st);
                });
            }
            std::vector<PadVisuals::HintItem> items = {
                { L"Y", L"Copy" }, { L"A", L"Paste" }, { L"X", L"Cut" }, { L"B", L"Undo" }, { L"\u25B2", L"Redo" }, { L"\u25BC", L"Select all" },
                { L"\u25C0", L"Backspace" }, { L"\u25B6", L"Space" }, { L"RT", L"Writing tools" }, { L"LT", L"Clipboard history" },
                { L"View", L"Screenshot (snip)" }, { L"Menu", L"Copy text from the screen" } };
            const D2D1_SIZE_F hs = PadVisuals::HintsSize(items.size());
            SnapOverlay(r, theme, hs.width, hs.height, scale, outDir + L"\\8_pad_hints" + suffix, [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawHints(rt, dw, theme, L"Edit (hold RB)", items, 1.0f);
            });
            std::wstring labels[8] = { L"Ask Wincast's AI", L"Screenshot (snip)", L"File Explorer", L"Quick settings", L"Show the desktop",
                                       L"On-screen keyboard", L"Notifications", L"Wincast settings" };
            SnapOverlay(r, theme, PadVisuals::kWheelSize, PadVisuals::kWheelSize, scale, outDir + L"\\8_pad_wheel" + suffix, [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawWheel(rt, dw, theme, labels, 2, 1.0f);
            });
            std::vector<PadVisuals::SwitcherItem> sw = { { L"Wincast \u2014 README.md", L"code" }, { L"Inbox - Mail", L"msedge" },
                                                         { L"DaVinci Resolve - Reel 12", L"resolve" }, { L"Downloads", L"explorer" },
                                                         { L"Spotify Premium", L"spotify" }, { L"Untitled - Notepad", L"notepad" },
                                                         { L"Calculator", L"calculator" }, { L"Settings", L"systemsettings" } };
            const D2D1_SIZE_F ss = PadVisuals::SwitcherSize(sw.size());
            SnapOverlay(r, theme, ss.width, ss.height, scale, outDir + L"\\8_pad_switcher" + suffix, [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawSwitcher(rt, dw, theme, sw, 2, 1.0f);
            });
            SnapOverlay(r, theme, 180, 60, scale, outDir + L"\\8_pad_hopring" + suffix, [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawHopRing(rt, theme, D2D1::SizeF(180, 60), 1.0f);
            });
            {
                PadVisuals::KeyboardView kv;
                for (int g = 0; g < 8; ++g) kv.groups[g] = Engine::Pad::Keyboard::Group(g, false);
                kv.selected = 1;
                kv.word = L"tom";
                kv.suggestions = { L"tomorrow", L"tomato" };
                const D2D1_SIZE_F ks = PadVisuals::KeyboardSize();
                SnapOverlay(r, theme, ks.width, ks.height, scale, outDir + L"\\8_pad_keyboard" + suffix, [&](ID2D1RenderTarget* rt) {
                    PadVisuals::DrawKeyboard(rt, dw, theme, kv, 1.0f);
                });
                const D2D1_SIZE_F ps = PadVisuals::PracticeSize();
                SnapOverlay(r, theme, ps.width, ps.height, scale, outDir + L"\\8_pad_practice" + suffix, [&](ID2D1RenderTarget* rt) {
                    PadVisuals::DrawPractice(rt, dw, theme, 2, 5, L"Scroll with the right stick", 1.0f);
                });
            }
            const std::wstring toast = L"Controller on \u00B7 hold View + Menu to hand it back";
            const D2D1_SIZE_F ts = PadVisuals::ToastSize(dw, toast);
            SnapOverlay(r, theme, ts.width, ts.height, scale, outDir + L"\\8_pad_toast" + suffix, [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawToast(rt, dw, theme, toast, 1.0f);
            });
            if (dw) dw->Release();
        }
    }

    g_wic->Release();
    CoUninitialize();
    return 0;
}
