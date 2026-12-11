// wincast_snap: draws Wincast's screens offscreen with the real Renderer and saves them as PNG files,
// in the dark and the light theme, so the look can be checked without opening the window on the desktop.
//
//   wincast_snap.exe <output folder> [scale]
//
// The frosted backdrop Windows draws behind the real window is imitated with a soft gradient.

#include "ui/Renderer.h"
#include "ui/SettingsController.h"
#include "ui/SettingsIds.h"
#include "ui/Themes.h"
#include "engine/ResultGroups.h"
#include "engine/Permissions.h"
#include "engine/SearchEngine.h"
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
#include <set>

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
        Item(L"chat:6", ItemType::AiChat, L"Change tone · Friendly · Hi all, the deploy is moved to Friday", L"Writing tools · Today 15:40 · 6 messages", L"Writing", L""),
        Item(L"chat:1", ItemType::AiChat, L"open notepad and snap it to the left", L"Today 14:32 · 4 messages", L"Chat", L""),
        Item(L"chat:5", ItemType::AiChat, L"Explain · fatal: unable to access github.com: SSL certificate problem", L"Screen text · Today 10:02 · 4 messages", L"Screen", L""),
        Item(L"chat:2", ItemType::AiChat, L"What's using all my memory?", L"Yesterday 21:10 · 6 messages", L"Chat", L""),
        Item(L"chat:7", ItemType::AiChat, L"Fix spelling and grammar · hey man sorry i couldnt make it", L"Writing tools · Yesterday 19:12 · 4 messages", L"Writing", L""),
        Item(L"chat:3", ItemType::AiChat, L"Write a polite reply saying I'll send the invoice on Monday", L"Wed 11:05 · 2 messages", L"Chat", L""),
        Item(L"chat:4", ItemType::AiChat, L"टाइमर 10 मिनट का सेट करो", L"3 Nov · 2 messages", L"Chat", L""),
    };
    for (auto& c : chats) {
        if (c.type != ItemType::AiChat) continue;
        c.section = L"Chats & projects";   // one list, newest first; the kind is in the subtitle
    }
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

    // Project work: steps with an edit's diff and a build's output under them
    // Each round: a short note on what it's doing, its steps (a step with output folds open), its reasoning folded
    std::vector<Engine::ChatMessage> project(4);
    project[0].role = L"user";
    project[0].content = L"The contact form doesn't validate emails. Fix it and run the tests";
    project[1].role = L"assistant";
    project[1].thinking = L"The form is probably in a file named contact-something. I'll find it, read how it sends, then add a check before send().";
    project[1].content = L"Finding the form's code first.";
    project[1].toolCallsJson = "[{}]";
    project[1].actionLog = { L"✓ Opened project my-site", L"✓ Found 3 files for **/contact*", L"✓ Read contact.js (82 lines)" };
    project[2].role = L"assistant";
    project[2].content = L"It sends without checking the address; adding a check, then running the tests.";
    project[2].toolCallsJson = "[{}]";
    project[2].actionLog = {
        L"✓ Edited contact.js (+3 −1)",
        std::wstring(1, Engine::kStepDetailMark) + L"@@ line 41\n- if (form.email) send(form);\n+ if (!EMAIL.test(form.email)) {\n+     return showError('Please enter a valid email');\n+ }\n+ send(form);",
        L"✓ Ran: npm test",
        std::wstring(1, Engine::kStepDetailMark) + L"PASS  tests/contact.test.js\nTests:       14 passed, 14 total\nTime:        1.92 s",
    };
    project[3].role = L"assistant";
    project[3].content = L"Fixed: the form now checks the address before sending, and all 14 tests pass.";
    project[3].stats = L"38 s";
    const std::set<std::pair<size_t, int>> projectOpen = { { 2, 2 } };   // "Ran: npm test" unfolded

    // Still thinking: the row with its latest words underneath
    std::vector<Engine::ChatMessage> pondering(2);
    pondering[0].role = L"user";
    pondering[0].content = L"Is it cheaper to run the heater all day or only when I'm home?";
    pondering[1].role = L"assistant";
    pondering[1].thinking = L"The question is about thermal loss. A house loses heat in proportion to the difference between inside and outside. "
                            L"Keeping it warm all day means the difference is large for longer, so more heat leaks out. Reheating costs energy, "
                            L"but less than what leaks while it's warm, unless it's a heat pump in deep cold where efficiency drops.";

    // A long answer scrolled to its end: it used to go blank once its top left the view
    std::vector<Engine::ChatMessage> longAnswer(2);
    longAnswer[0].role = L"user";
    longAnswer[0].content = L"List 60 things to check before a release";
    longAnswer[1].role = L"assistant";
    for (int n = 1; n <= 60; ++n) longAnswer[1].content += std::to_wstring(n) + L". Check item number " + std::to_wstring(n) + L" of the release list and note anything odd\n";
    longAnswer[1].stats = L"12 s";

    std::vector<Engine::ChatMessage> writing(6);
    writing[0].role = L"user";
    writing[0].content = L"Change tone · Friendly";
    writing[1].role = L"assistant";
    const std::wstring before = L"Hi all, the deploy is moved to Friday because QA found two blockers. Please don't merge anything into main until then. Thanks.";
    const std::wstring after = L"Hi everyone! Quick heads-up: we're moving the deploy to Friday so QA can sort out two blockers. Could you hold off on merging into main until then? Thanks so much!";
    writing[1].content = after;
    for (const auto& d : Engine::TextTools::DiffWords(before, after)) writing[1].diff.push_back({ static_cast<int>(d.kind), d.text });
    writing[1].stats = L"1.8 s";
    writing[2].role = L"user";
    writing[2].content = L"why “heads-up”?";
    writing[3].role = L"assistant";
    writing[3].answer = true;
    writing[3].content = L"“Quick heads-up” warns people casually before the news, so it reads friendlier than “the deploy is moved”.";
    writing[3].stats = L"0.9 s";
    writing[4].role = L"user";
    writing[4].content = L"shorter";
    writing[5].role = L"assistant";
    const std::wstring shorter = L"Hi everyone! Heads-up: the deploy moves to Friday so QA can fix two blockers. Please hold off on merging into main until then. Thanks!";
    writing[5].content = shorter;
    for (const auto& d : Engine::TextTools::DiffWords(after, shorter)) writing[5].diff.push_back({ static_cast<int>(d.kind), d.text });
    writing[5].stats = L"1.2 s";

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
        // Launcher basics, straight from the search engine: emoji, a unit conversion, a time zone
        for (const auto& [name, text] : { std::pair{ L"2_search_emoji", L"emoji party" }, std::pair{ L"2_search_symbol", L"symbol arrow" },
                                          std::pair{ L"2_search_units", L"10 km to mi" }, std::pair{ L"2_search_time", L"5pm london in tokyo" } }) {
            std::vector<SearchResultItem> rows = Engine::SearchEngine::Instance().Query(text);
            if (rows.size() > 8) rows.resize(8);
            Engine::GroupResults(rows);
            Util::TextInput q;
            q.SetText(text);
            const float h2 = Layout::kBarHeight + 2 * Layout::kListPad + Layout::kFooterHeight + Layout::ListHeight(rows, 0, static_cast<int>(rows.size()));
            Snap(r, theme, 750, h2, scale, outDir + L"\\" + name + suffix, [&](float w, float h) {
                SearchViewModel vm;
                vm.query = &q;
                vm.list = &rows;
                vm.selected = 0;
                vm.hover = -1;
                vm.selectedHint = rows.empty() ? L"" : (rows[0].type == ItemType::Emoji ? L"Paste" : L"Copy");
                vm.status = std::to_wstring(rows.size()) + L" results";
                vm.pills = { { L"↵", vm.selectedHint }, { L"Ctrl+K", L"Actions" } };
                r.DrawSearchView(vm, w, h, h);
            });
        }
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
        Snap(r, theme, 750, 640, scale, outDir + L"\\4_chat_project" + suffix, [&](float w, float h) {
            AiViewModel vm;
            vm.messages = &project;
            vm.input = &aiInput;
            vm.model = L"gemma4:12b";
            vm.expanded = &projectOpen;
            float scroll = 0;
            r.DrawAiView(vm, w, h, scroll, true);
            r.DrawFooter(L"AI can be wrong", { { L"Ctrl+N", L"New chat" }, { L"Ctrl+E", L"Details" }, { L"Esc", L"Back" } }, h - Layout::kFooterHeight, w);
        });
        Snap(r, theme, 750, 460, scale, outDir + L"\\4_chat_thinking" + suffix, [&](float w, float h) {
            AiViewModel vm;
            vm.messages = &pondering;
            vm.input = &aiInput;
            vm.model = L"qwen3:8b";
            vm.generating = true;
            vm.tick = 1;
            float scroll = 0;
            r.DrawAiView(vm, w, h, scroll, true);
            r.DrawFooter(L"Thinking", { { L"Esc", L"Stop" } }, h - Layout::kFooterHeight, w);
        });
        Snap(r, theme, 750, 620, scale, outDir + L"\\4_chat_long" + suffix, [&](float w, float h) {
            AiViewModel vm;
            vm.messages = &longAnswer;
            vm.input = &aiInput;
            vm.model = L"gemma4:12b";
            float scroll = 1.0e6f;   // clamped to the end
            r.DrawAiView(vm, w, h, scroll, true);
            r.DrawFooter(L"AI can be wrong", { { L"Esc", L"Back" } }, h - Layout::kFooterHeight, w);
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
            vm.placeholder = L"Change it (“shorter”, “in French”), ask about it, or say what to do: “save it to my notes”";
            float scroll = 0;
            r.DrawAiView(vm, w, h, scroll, true);
            r.DrawFooter(L"Version 2", { { L"↵", L"Replace" }, { L"Ctrl+R", L"Retry" }, { L"Ctrl+D", L"Changes" }, { L"Ctrl+H", L"History" }, { L"Esc", L"Back" } }, h - Layout::kFooterHeight, w);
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

        // The mouse wheel must keep the view where it put it: redraws used to pull it back to the selected row
        {
            SettingsController wheel;
            wheel.Open({});
            wheel.GoTo(SettingsIds::kTabSearch);   // a page longer than the window
            const float atStart = wheel.BuildModel(false, 640).scroll;
            wheel.OnWheel(-3.0f, 640);
            const float afterThree = wheel.BuildModel(false, 640).scroll;
            wheel.OnWheel(-30.0f, 640);
            const float afterMany = wheel.BuildModel(false, 640).scroll;
            wheel.OnWheel(-0.25f, 640);   // a touchpad's fraction of a notch still moves it (unless already at the end)
            const float afterBit = wheel.BuildModel(false, 640).scroll;
            if (!(afterThree > atStart && afterMany > afterThree && afterBit >= afterMany)) {
                std::wcerr << L"FAIL settings wheel: " << atStart << L" -> " << afterThree << L" -> " << afterMany << L" -> "
                           << afterBit << std::endl;
                return 1;
            }
            std::wcout << L"settings wheel ok: " << atStart << L" -> " << afterThree << L" -> " << afterMany << std::endl;
        }

        SettingsController settings;
        settings.Open({});
        auto snapSettings = [&](SettingsController& c, const std::wstring& name) {
            for (int pass = 0; pass < 2; ++pass)   // the first pass measures wrapped hints, the second draws with them
                Snap(r, theme, 750, 640, scale, outDir + L"\\" + name + suffix, [&](float w, float h) {
                    SettingsViewModel vm = c.BuildModel(true, h, w);
                    r.DrawSettings(vm, w, h);
                    r.DrawFooter(c.StatusText(), c.Pills(), h - Layout::kFooterHeight, w);
                });
        };
        for (int tab = 0; tab < SettingsIds::kTabCount; ++tab) {
            settings.GoTo(tab);
            snapSettings(settings, L"7_settings" + std::to_wstring(tab));
        }
        // Controller, further down: vibration test, the button card, Starter layouts and the wheel button
        for (int step = 1; step <= 5; ++step) {
            SettingsController pad;
            pad.Open({});
            pad.GoTo(SettingsIds::kTabController);
            pad.BuildModel(true, 640, 750);
            pad.OnWheel(-7.0f * step, 640);
            snapSettings(pad, L"7_settings_controller_down" + std::to_wstring(step));
        }
        // Controller > Apps: DaVinci Resolve added, then a button's picker with Resolve's own shortcuts, searched
        {
            auto& padCfg = ConfigManager::Instance().GetMutableConfig();
            const std::string oldProfiles = padCfg.controllerProfilesJson;
            padCfg.controllerProfilesJson = R"([{"id":"app:resolve","title":"DaVinci Resolve","exe":"resolve","bindings":{}}])";
            SettingsController apps;
            apps.Open({});
            apps.GoTo(SettingsIds::kTabController, -1, SettingsIds::kPadProfile);
            apps.OnKeyDown(VK_RIGHT, false, false);   // Buttons for: DaVinci Resolve
            apps.GoTo(SettingsIds::kTabController, -1, SettingsIds::kPadProfile);
            snapSettings(apps, L"7_settings_controller_apps");
            apps.OnWheel(-4.0f, 640);
            snapSettings(apps, L"7_settings_controller_apps_down");
            apps.GoTo(SettingsIds::kTabController, -1, SettingsIds::kPadBindBase);
            apps.OnKeyDown(VK_RETURN, false, false);
            snapSettings(apps, L"7_settings_controller_app_picker");
            for (wchar_t c : std::wstring(L"blade")) apps.OnChar(c);
            snapSettings(apps, L"7_settings_controller_app_picker_search");
            apps.Close();
            padCfg.controllerProfilesJson = oldProfiles;
        }
        // AI: a section opened from the overview
        settings.GoTo(SettingsIds::kTabAi, 0);
        snapSettings(settings, L"7_settings_ai_provider");
        settings.GoTo(SettingsIds::kTabAi, 1);   // what it may do: down to the background rows
        settings.OnWheel(-9.0f, 640);
        snapSettings(settings, L"7_settings_ai_may_do");
        settings.GoTo(SettingsIds::kTabAi, 2);
        snapSettings(settings, L"7_settings_ai_speed");
        settings.GoTo(SettingsIds::kTabAi, 5);
        snapSettings(settings, L"7_settings_ai_personal");
        {   // AI > Permissions with two remembered OKs (a file of its own, never the real one)
            namespace P = Engine::Permissions;
            const std::wstring grantsFile = (std::filesystem::temp_directory_path() / L"wincast_snap_grants.json").wstring();
            P::SetFileForTests(grantsFile);
            P::ForgetAll();
            P::Ask chrome;
            chrome.key = { L"open_app", L"google chrome", L"" };
            chrome.title = L"Open Google Chrome";
            P::Allow(chrome, P::Now() - 86400 * 3);
            P::Ask asha;
            asha.key = { L"message", L"whatsapp", L"asha" };
            asha.title = L"Messages to Asha in WhatsApp";
            asha.payload = L"on my way";
            P::Allow(asha, P::Now() - 3600);
            settings.GoTo(SettingsIds::kTabAi, 8);
            snapSettings(settings, L"7_settings_ai_permissions");
            P::ForgetAll();
            P::SetFileForTests(L"");
        }
        // Settings search: typing on any page
        {
            SettingsController search;
            search.Open({});
            for (wchar_t c : std::wstring(L"theme")) search.OnChar(c);
            snapSettings(search, L"7_settings_search");
        }

        // The Wheel tab with a slice row selected (the preview lights it up), then the controller's wheel
        {
            SettingsController wheel;
            wheel.Open({});
            wheel.GoTo(SettingsIds::kTabWheel);
            for (int i = 0; i < 6; ++i) wheel.OnKeyDown(VK_DOWN, false, false);
            auto snapWheel = [&](const std::wstring& name) {
                Snap(r, theme, 750, 640, scale, outDir + L"\\7_" + name + suffix, [&](float w, float h) {
                    SettingsViewModel vm = wheel.BuildModel(true, h);
                    r.DrawSettings(vm, w, h);
                    r.DrawFooter(wheel.StatusText(), wheel.Pills(), h - Layout::kFooterHeight, w);
                });
            };
            snapWheel(L"wheel_slice");
            for (int i = 0; i < 12; ++i) wheel.OnKeyDown(VK_UP, false, false);
            wheel.OnKeyDown(VK_RIGHT, false, false);   // Wheel for: Controller
            snapWheel(L"wheel_controller");
        }

        // The action picker: the full list, then filtered by typing
        {
            SettingsController picker;
            picker.Open({});
            picker.OpenPicker(L"Wheel · Up", L"wincast_ai", true, nullptr);
            auto snapPicker = [&](const std::wstring& name) {
                Snap(r, theme, 750, 640, scale, outDir + L"\\9_" + name + suffix, [&](float w, float h) {
                    SettingsViewModel vm = picker.BuildModel(true, h);
                    r.DrawSettings(vm, w, h);
                    r.DrawFooter(picker.StatusText(), picker.Pills(), h - Layout::kFooterHeight, w);
                });
            };
            snapPicker(L"picker");
            for (wchar_t c : std::wstring(L"window")) picker.OnChar(c);
            snapPicker(L"picker_filtered");
            // a slot that sends a prompt: the typed row shows it
            picker.OpenPicker(L"A · tap", L"ai:summarize my clipboard", true, nullptr);
            snapPicker(L"picker_typed");
        }

        // The first-run welcome, step by step (a portable build never asks Task Scheduler)
        {
            SettingsController welcome;
            welcome.OpenWelcome({});
            // the tour comes first: each page at a few moments of its animation, the last one where it rests
            const int pages = welcome.TourPageCount();
            // WINCAST_TOUR_FILM=<height>: every page frame by frame (every 0.2 s) at that window height, for checking motion
            if (wchar_t film[16] = {}; dark && GetEnvironmentVariableW(L"WINCAST_TOUR_FILM", film, 16) > 0) {
                const int filmH = _wtoi(film);
                for (int page = 0; page < pages; ++page) {
                    welcome.TourGoTo(page);
                    const double len = Tour::LoopSeconds(static_cast<Tour::Scene>(page)) + 1.0;
                    for (int f = 0; f * 0.2 <= len; ++f) {
                        welcome.SetTourTime(f * 0.2);
                        wchar_t name[64];
                        swprintf_s(name, L"\\film_p%d_f%03d", page, f);
                        Snap(r, theme, 750, filmH, scale, outDir + name + suffix, [&](float w, float h) {
                            SettingsViewModel vm = welcome.BuildModel(true, h);
                            r.DrawSettings(vm, w, h);
                            r.DrawFooter(welcome.StatusText(), welcome.Pills(), h - Layout::kFooterHeight, w);
                        });
                    }
                }
            }
            for (int page = 0; page < pages; ++page) {
                welcome.TourGoTo(page);
                const auto scene = static_cast<Tour::Scene>(page);
                const double times[] = { 0.3, 1.5, 3.0, Tour::RestSeconds(scene) + 0.25 };
                for (int i = 0; i < 4; ++i) {
                    if (!dark && i < 3) continue;   // light: only the finished picture
                    welcome.SetTourTime(times[i]);
                    Snap(r, theme, 750, 640, scale, outDir + L"\\9_tour" + std::to_wstring(page) + L"_" + std::to_wstring(i) + suffix, [&](float w, float h) {
                        SettingsViewModel vm = welcome.BuildModel(true, h);
                        r.DrawSettings(vm, w, h);
                        r.DrawFooter(welcome.StatusText(), welcome.Pills(), h - Layout::kFooterHeight, w);
                    });
                }
            }
            welcome.SetTourTime(-1.0);
            welcome.OnKeyDown(VK_ESCAPE, false, false);   // skip the tour: the four choices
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
        connectors.GoTo(SettingsIds::kTabAi, 3);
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

        // The Projects section: one project folder that exists (this repository), one that's gone
        const auto oldProjects = cfg.aiProjects;
        cfg.aiProjects = { { std::filesystem::current_path().wstring(), true }, { L"D:\\code\\old-site", false } };
        SettingsController projects;
        projects.Open({});
        projects.GoTo(SettingsIds::kTabAi, 4);
        for (int i = 0; i < 60; ++i) {
            SettingsViewModel probe = projects.BuildModel(false, 640);
            if (probe.selected >= 0 && probe.selected < static_cast<int>(probe.rows.size()) && probe.rows[probe.selected].label == L"When the AI works in a project") break;
            projects.OnKeyDown(VK_DOWN, false, false);
        }
        Snap(r, theme, 750, 640, scale, outDir + L"\\7_settings2_projects" + suffix, [&](float w, float h) {
            SettingsViewModel vm = projects.BuildModel(true, h);
            r.DrawSettings(vm, w, h);
            r.DrawFooter(projects.StatusText(), projects.Pills(), h - Layout::kFooterHeight, w);
        });
        cfg.aiProjects = oldProjects;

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
            const std::vector<std::wstring> labels = { L"Ask Wincast's AI", L"Screenshot (snip)", L"File Explorer", L"Quick settings", L"Show the desktop",
                                                       L"On-screen keyboard", L"Notifications", L"Wincast settings" };
            SnapOverlay(r, theme, PadVisuals::kWheelSize, PadVisuals::kWheelSize, scale, outDir + L"\\8_pad_wheel" + suffix, [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawWheel(rt, dw, theme, labels, 2, 1.0f);
            });
            // the keyboard & mouse wheel at 4 and 12 slices, with its own centre text
            const std::vector<std::wstring> four = { L"Ask Wincast's AI", L"Screenshot (snip)", L"", L"File Explorer" };
            SnapOverlay(r, theme, PadVisuals::WheelSize(4), PadVisuals::WheelSize(4), scale, outDir + L"\\8_wheel_4" + suffix, [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawWheel(rt, dw, theme, four, 1, 1.0f, L"Release Ctrl+Alt+Space");
            });
            // The task card (background mode): working, with a stand-in picture of a chat app, and waiting for the screen
            {
                PadVisuals::TaskCardView working;
                working.app = L"WhatsApp";
                working.status = L"Filled “Type a message”";
                working.hasPicture = true;
                working.steps = { L"✓ Opened WhatsApp", L"✓ Clicked “Gourav”", L"✓ Filled “Type a message”" };
                const UINT pw = 480, ph = 270;
                std::vector<uint8_t> px(static_cast<size_t>(pw) * ph * 4);
                for (UINT y = 0; y < ph; ++y) {
                    for (UINT x = 0; x < pw; ++x) {
                        uint8_t v = 236;                                         // the chat
                        if (y < 28) v = 52;                                      // title bar
                        else if (x < 150) v = (y % 46 < 40) ? 248 : 228;         // the chat list
                        else if (y > 238) v = 250;                               // the message box
                        else if ((y - 40) % 60 < 26 && x > 300 && x < 460) v = 200;   // bubbles
                        uint8_t* p = &px[(static_cast<size_t>(y) * pw + x) * 4];
                        p[0] = p[1] = p[2] = v;
                        p[3] = 255;
                    }
                }
                const D2D1_SIZE_F ws = PadVisuals::TaskCardSize(working);
                SnapOverlay(r, theme, ws.width, ws.height, scale, outDir + L"\\8_task_card" + suffix, [&](ID2D1RenderTarget* rt) {
                    ID2D1Bitmap* bmp = nullptr;
                    rt->CreateBitmap(D2D1::SizeU(pw, ph), px.data(), pw * 4,
                                     D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), &bmp);
                    working.picture = bmp;
                    working.hover = 1;
                    PadVisuals::DrawTaskCard(rt, dw, theme, working, 1.0f);
                    if (bmp) bmp->Release();
                    working.picture = nullptr;
                });
                PadVisuals::TaskCardView waiting;
                waiting.waiting = true;
                waiting.app = L"WhatsApp";
                waiting.wait = 0.45f;
                const D2D1_SIZE_F wt = PadVisuals::TaskCardSize(waiting);
                SnapOverlay(r, theme, wt.width, wt.height, scale, outDir + L"\\8_task_waiting" + suffix, [&](ID2D1RenderTarget* rt) {
                    PadVisuals::DrawTaskCard(rt, dw, theme, waiting, 1.0f);
                });
            }
            std::vector<std::wstring> twelve = labels;
            for (const wchar_t* extra : { L"Task view", L"Volume up", L"Volume down", L"Play / pause" }) twelve.push_back(extra);
            SnapOverlay(r, theme, PadVisuals::WheelSize(12), PadVisuals::WheelSize(12), scale, outDir + L"\\8_wheel_12" + suffix, [&](ID2D1RenderTarget* rt) {
                PadVisuals::DrawWheel(rt, dw, theme, twelve, 9, 1.0f, L"Release Ctrl+Alt+Space");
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

    // Every built-in theme: the search list and the Appearance page
    for (const auto& info : Themes::All()) {
        if (info.custom) continue;
        const ThemeColors theme = Themes::Build(info.id, L"auto", nullptr, info.dark);
        const std::wstring base = outDir + L"\\10_theme_" + info.id;
        SearchViewModel vm;
        vm.query = &query;
        vm.list = &results;
        vm.selected = 0;
        vm.selectedHint = L"Open";
        vm.status = std::to_wstring(results.size()) + L" results";
        vm.pills = { { L"\u21b5", L"Open" }, { L"Tab", L"Ask AI" }, { L"Ctrl+K", L"Actions" } };
        const float listH = Layout::kBarHeight + 2 * Layout::kListPad + Layout::kFooterHeight + Layout::ListHeight(results, 0, static_cast<int>(results.size()));
        Snap(r, theme, 750, listH, scale, base + L"_search.png", [&](float w, float h) { r.DrawSearchView(vm, w, h, h); });
        SettingsController look;
        look.Open({});
        look.GoTo(SettingsIds::kTabAppearance);
        for (int pass = 0; pass < 2; ++pass)
            Snap(r, theme, 750, 640, scale, base + L"_settings.png", [&](float w, float h) {
                SettingsViewModel svm = look.BuildModel(true, h, w);
                r.DrawSettings(svm, w, h);
                r.DrawFooter(look.StatusText(), look.Pills(), h - Layout::kFooterHeight, w);
            });
    }

    // Christmas: Evergreen and Snowfall with snow that has been falling for a while (the same seed every run)
    for (const wchar_t* id : { Themes::kEvergreen, Themes::kSnowfall }) {
        const bool dark = std::wstring(id) == Themes::kEvergreen;
        const ThemeColors theme = Themes::Build(id, L"auto", nullptr, dark);
        const std::wstring base = outDir + L"\\11_christmas_" + id;
        // list the surfaces while drawing, let it snow, then draw the snow over the window
        auto withSnow = [&](float w, float h, bool live, auto drawWindow) {
            Snow::Field field(1225);
            field.BeginLayout(w, h);
            r.SetSnowField(&field);
            drawWindow(w, h);
            r.SetSnowField(nullptr);
            field.EndLayout();
            if (live) for (int i = 1; i <= 30 * 25; ++i) field.Step(i / 30.0, Snow::FlakeCount(Snow::Amount::Medium), true);
            r.DrawSnow(field, live, true, live);
        };
        SearchViewModel vm;
        vm.query = &query;
        vm.list = &results;
        vm.selected = 1;
        vm.selectedHint = L"Ask";
        vm.status = std::to_wstring(results.size()) + L" results";
        vm.pills = { { L"↵", L"Open" }, { L"Tab", L"Ask AI" }, { L"Ctrl+K", L"Actions" } };
        const float listH = Layout::kBarHeight + 2 * Layout::kListPad + Layout::kFooterHeight + Layout::ListHeight(results, 0, static_cast<int>(results.size()));
        Snap(r, theme, 750, listH, scale, base + L"_search.png", [&](float w, float h) {
            withSnow(w, h, true, [&](float ww, float hh) { r.DrawSearchView(vm, ww, hh, hh); });
        });
        Snap(r, theme, 750, listH, scale, base + L"_search_still.png", [&](float w, float h) {
            withSnow(w, h, false, [&](float ww, float hh) { r.DrawSearchView(vm, ww, hh, hh); });
        });
        Snap(r, theme, 750, Layout::kBarHeight, scale, base + L"_bar.png", [&](float w, float h) {
            withSnow(w, h, true, [&](float ww, float hh) { SearchViewModel bar; bar.query = &empty; bar.showCursor = true;
                                                            bar.placeholder = L"Merry Christmas! Change it in Settings › Appearance";
                                                            r.DrawSearchView(bar, ww, hh, hh); });
        });
        // as a user has it in December: the Christmas theme on, its options open
        auto& xcfg = ConfigManager::Instance().GetMutableConfig();
        const bool oldXmas = xcfg.christmasTheme;
        xcfg.christmasTheme = true;
        SettingsController look;
        look.Open({});
        look.GoTo(SettingsIds::kTabAppearance);
        for (int pass = 0; pass < 2; ++pass)
            Snap(r, theme, 750, 640, scale, base + L"_settings.png", [&](float w, float h) {
                withSnow(w, h, true, [&](float ww, float hh) {
                    SettingsViewModel svm = look.BuildModel(true, hh, ww);
                    r.DrawSettings(svm, ww, hh);
                    r.DrawFooter(look.StatusText(), look.Pills(), hh - Layout::kFooterHeight, ww);
                });
            });
        Snap(r, theme, 750, 540, scale, base + L"_chat.png", [&](float w, float h) {
            withSnow(w, h, true, [&](float ww, float hh) {
                AiViewModel avm;
                avm.messages = &chat;
                avm.input = &aiInput;
                avm.model = L"gemma4:12b";
                float scroll = 0;
                r.DrawAiView(avm, ww, hh, scroll, true);
                r.DrawFooter(L"AI can be wrong", { { L"Ctrl+N", L"New chat" }, { L"Esc", L"Back" } }, hh - Layout::kFooterHeight, ww);
            });
        });
        xcfg.christmasTheme = oldXmas;
    }

    g_wic->Release();
    CoUninitialize();
    return 0;
}
