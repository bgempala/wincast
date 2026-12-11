// Background probe (unification plan, section 4, stage 1): before Wincast acts in apps that stay behind the user's own
// window, check what Chromium-based apps really do while covered. For each engine it opens a page of its own in a window
// of its own (a throwaway profile; never the user's browser, apps or windows), covers it with a topmost window it also
// owns, and then, with UI Automation patterns only (no keys, no mouse), asks:
//   - does the page still react: Invoke on a button, SetValue on a text box, Toggle on a checkbox?
//   - does a set value reach the page's own state, also through React-style value tracking, and in a rich box?
//   - does the app jump to the front by itself?
//   - does the page count as hidden while covered (document.visibilityState)?
// The page writes its state into its title ("Wincast probe|vis=hidden|clicks=2|box=hello|..."), read with GetWindowText.
//
//   wincast_background_probe [chrome] [edge] [webview2] [--now]     (no engine named: all three)
// It never moves the focus; it runs only once the user has been away from the PC for a minute (or with --now).
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomationClient.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

void Out(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string u(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), u.data(), n, nullptr, nullptr);
    fwrite(u.data(), 1, u.size(), stdout);
    fflush(stdout);
}

const char* kPage = R"HTML(<!doctype html><html><head><meta charset="utf-8"><title>Wincast probe</title>
<style>body{font:16px Segoe UI;margin:20px}input[type=text],div[contenteditable]{display:block;margin:8px 0;padding:6px;border:1px solid #888;width:300px;min-height:20px}</style>
</head><body>
<button id="b" onclick="clicks++;document.body.style.background=clicks%2?'#203040':'#ffffff';show()">Probe button</button>
<input type="text" id="box" aria-label="Probe box">
<input type="text" id="tracked" aria-label="Tracked box">
<div id="rich" contenteditable="true" role="textbox" aria-label="Rich box"></div>
<label><input type="checkbox" id="chk" aria-label="Probe check"> check</label>
<script>
var clicks=0, trackedSeen='';
function show(){document.title='Wincast probe|vis='+document.visibilityState+'|clicks='+clicks+'|box='+box.value+'|tracked='+trackedSeen+'|rich='+rich.textContent+'|chk='+chk.checked;}
// React's value tracking: an input event counts only when the value differs from the last one the page itself set
(function(node){var d=Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value');var cur=node.value;
Object.defineProperty(node,'value',{configurable:true,get:function(){return d.get.call(this)},set:function(v){cur=''+v;d.set.call(this,v)}});
node.addEventListener('input',function(){var now=d.get.call(node);if(now!==cur){cur=now;trackedSeen=now;show();}});})(tracked);
box.addEventListener('input',show);rich.addEventListener('input',show);chk.addEventListener('change',show);
document.addEventListener('visibilitychange',show);setInterval(show,500);show();
</script></body></html>)HTML";

const char* kWebView2Host = R"PS(param([string]$Url, [string]$DataDir, [string]$Bin)
Add-Type -AssemblyName System.Windows.Forms
$env:PATH = "$Bin;$env:PATH"
Add-Type -Path (Join-Path $Bin 'Microsoft.Web.WebView2.Core.dll')
Add-Type -Path (Join-Path $Bin 'Microsoft.Web.WebView2.WinForms.dll')
$form = New-Object System.Windows.Forms.Form
$form.Text = 'Wincast probe host'
$form.StartPosition = 'Manual'; $form.Left = 140; $form.Top = 140; $form.Width = 640; $form.Height = 460
$wv = New-Object Microsoft.Web.WebView2.WinForms.WebView2
$wv.Dock = 'Fill'
$props = New-Object Microsoft.Web.WebView2.WinForms.CoreWebView2CreationProperties
$props.UserDataFolder = $DataDir
$wv.CreationProperties = $props
$form.Controls.Add($wv)
$wv.add_CoreWebView2InitializationCompleted({ $wv.CoreWebView2.add_DocumentTitleChanged({ $form.Text = $wv.CoreWebView2.DocumentTitle }) })
$form.add_Shown({ $wv.Source = [Uri]$Url })
[System.Windows.Forms.Application]::Run($form)
)PS";

std::wstring TitleOf(HWND h) {
    wchar_t buf[1024] = {};
    GetWindowTextW(h, buf, ARRAYSIZE(buf));
    return buf;
}

// The window whose title starts with "Wincast probe|" (the page has loaded)
HWND FindProbeWindow() {
    struct S { HWND hit = nullptr; } s;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (!IsWindowVisible(h)) return TRUE;
        if (TitleOf(h).rfind(L"Wincast probe|", 0) == 0) { reinterpret_cast<S*>(lp)->hit = h; return FALSE; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&s));
    return s.hit;
}

bool WaitTitle(HWND h, const std::wstring& token, int ms) {
    const ULONGLONG start = GetTickCount64();
    do {
        if (TitleOf(h).find(token) != std::wstring::npos) return true;
        Sleep(50);
    } while (GetTickCount64() - start < static_cast<ULONGLONG>(ms));
    return TitleOf(h).find(token) != std::wstring::npos;
}

LRESULT CALLBACK CoverProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        FillRect(dc, &r, reinterpret_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, L"Wincast background probe: covering a test window", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// A topmost window of the probe's own over `target` (a little larger, so nothing of it shows)
HWND Cover(HWND target) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = CoverProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WincastProbeCover";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        registered = true;
    }
    RECT r;
    GetWindowRect(target, &r);
    InflateRect(&r, 30, 30);
    // A normal titled window (Chromium leaves pop-ups and tool windows out when it works out what is covered), on top, never activated
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"WincastProbeCover", L"Wincast probe cover", WS_OVERLAPPED | WS_CAPTION | WS_VISIBLE,
                             r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    UpdateWindow(h);
    return h;
}

void Pump(int ms) {   // the cover window is the probe's own: keep it answering while waiting
    const ULONGLONG start = GetTickCount64();
    do {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(20);
    } while (GetTickCount64() - start < static_cast<ULONGLONG>(ms));
}

IUIAutomationElement* FindByName(IUIAutomation* uia, HWND hwnd, const wchar_t* name, int ms) {
    const ULONGLONG start = GetTickCount64();
    do {
        IUIAutomationElement* root = nullptr;
        if (SUCCEEDED(uia->ElementFromHandle(hwnd, &root)) && root) {
            VARIANT v;
            v.vt = VT_BSTR;
            v.bstrVal = SysAllocString(name);
            IUIAutomationCondition* cond = nullptr;
            IUIAutomationElement* el = nullptr;
            if (SUCCEEDED(uia->CreatePropertyCondition(UIA_NamePropertyId, v, &cond)) && cond) {
                root->FindFirst(TreeScope_Descendants, cond, &el);
                cond->Release();
            }
            VariantClear(&v);
            root->Release();
            if (el) return el;
        }
        Pump(200);
    } while (GetTickCount64() - start < static_cast<ULONGLONG>(ms));
    return nullptr;
}

struct Row {
    std::wstring engine, step, result;
};
std::vector<Row> g_rows;

void Note(const std::wstring& engine, const std::wstring& step, const std::wstring& result) {
    g_rows.push_back({ engine, step, result });
    Out(L"  " + step + L": " + result + L"\n");
}

bool SameRoot(HWND a, HWND b) { return a && b && GetAncestor(a, GA_ROOT) == GetAncestor(b, GA_ROOT); }

// The window's picture as Wincast's step checks take it when the window is covered (PrintWindow with
// PW_RENDERFULLCONTENT), boiled down to a 16 x 10 grid of grey levels; empty when it couldn't be taken
std::vector<int> Picture(HWND h) {
    RECT r{};
    if (!GetWindowRect(h, &r)) return {};
    const int w = r.right - r.left, ht = r.bottom - r.top;
    if (w < 16 || ht < 10) return {};
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -ht;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::vector<int> grid;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(dc, bmp);
        if (PrintWindow(h, dc, 2)) {
            GdiFlush();
            const auto* px = static_cast<const uint8_t*>(bits);
            grid.assign(160, 0);
            std::vector<int> count(160, 0);
            for (int y = 0; y < ht; y += 2)
                for (int x = 0; x < w; x += 2) {
                    const uint8_t* p = px + (static_cast<size_t>(y) * w + x) * 4;
                    const int cell = (y * 10 / ht) * 16 + (x * 16 / w);
                    grid[cell] += (p[0] + p[1] + p[2]) / 3;
                    ++count[cell];
                }
            for (int i = 0; i < 160; ++i) grid[i] = count[i] ? grid[i] / count[i] : 0;
        }
        SelectObject(dc, old);
        DeleteObject(bmp);
    }
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return grid;
}

std::wstring PictureChange(const std::vector<int>& a, const std::vector<int>& b) {
    if (a.empty() || b.empty()) return L"COULDN'T CAPTURE";
    int changed = 0;
    for (size_t i = 0; i < a.size(); ++i) if (std::abs(a[i] - b[i]) > 12) ++changed;
    return std::to_wstring(changed * 100 / static_cast<int>(a.size())) + L"% of the picture changed";
}

// Runs the checks on a loaded probe window
void Probe(IUIAutomation* uia, const std::wstring& engine, HWND target) {
    auto vis = [&] {
        const std::wstring t = TitleOf(target);
        const size_t at = t.find(L"vis=");
        return at == std::wstring::npos ? std::wstring(L"?") : t.substr(at + 4, t.find(L'|', at) - at - 4);
    };
    // Whether the page came to the front since the last look (it may have had the focus already: the probe never moves it)
    bool wasFront = SameRoot(GetForegroundWindow(), target);
    auto frontNow = [&] {
        const bool now = SameRoot(GetForegroundWindow(), target);
        const std::wstring said = now && !wasFront ? L"YES, came to the front" : now ? L"no (it had the focus already)" : L"no";
        wasFront = now;
        return said;
    };

    // 0. Opened behind the windows already on screen (as an app opened without taking focus would be)
    Note(engine, L"took the focus when it opened", SameRoot(GetForegroundWindow(), target) ? L"YES (the app ignores being opened without it)" : L"no");
    Note(engine, L"opened behind other windows: page visibility", vis());
    if (IUIAutomationElement* early = FindByName(uia, target, L"Probe button", 6000)) {
        Note(engine, L"opened behind other windows: page controls readable", L"yes");
        early->Release();
    } else {
        Note(engine, L"opened behind other windows: page controls readable", L"NO (only the window frame)");
    }
    // 1. Shown (on top for a moment, without taking focus): the page reacts at all
    SetWindowPos(target, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Note(engine, L"shown: page visibility", WaitTitle(target, L"vis=visible", 5000) ? L"visible" : vis());
    IUIAutomationElement* button = FindByName(uia, target, L"Probe button", 10000);
    if (!button) {
        // What the tree does show (diagnostic)
        std::wstring seen;
        IUIAutomationElement* root = nullptr;
        IUIAutomationCondition* all = nullptr;
        IUIAutomationElementArray* found = nullptr;
        if (SUCCEEDED(uia->ElementFromHandle(target, &root)) && root && SUCCEEDED(uia->CreateTrueCondition(&all)) && all &&
            SUCCEEDED(root->FindAll(TreeScope_Descendants, all, &found)) && found) {
            int n = 0;
            found->get_Length(&n);
            seen = std::to_wstring(n) + L" elements:";
            for (int i = 0; i < n && i < 25; ++i) {
                IUIAutomationElement* el = nullptr;
                if (FAILED(found->GetElement(i, &el)) || !el) continue;
                BSTR name = nullptr, cls = nullptr;
                CONTROLTYPEID type = 0;
                el->get_CurrentName(&name);
                el->get_CurrentClassName(&cls);
                el->get_CurrentControlType(&type);
                seen += L" [" + std::to_wstring(type) + L" " + (cls ? std::wstring(cls) : L"") + L" “" + (name ? std::wstring(name).substr(0, 30) : L"") + L"”]";
                if (name) SysFreeString(name);
                if (cls) SysFreeString(cls);
                el->Release();
            }
        }
        if (found) found->Release();
        if (all) all->Release();
        if (root) root->Release();
        Note(engine, L"find the button", L"NOT FOUND; the tree shows " + seen);
        return;
    }
    IUIAutomationInvokePattern* invoke = nullptr;
    button->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke));
    if (!invoke) { Note(engine, L"Invoke pattern", L"MISSING"); button->Release(); return; }
    std::vector<int> pictureBefore = Picture(target);
    invoke->Invoke();
    Note(engine, L"uncovered: Invoke the button", WaitTitle(target, L"clicks=1|", 2000) ? L"page reacted" : L"NO REACTION");
    Pump(400);
    Note(engine, L"uncovered: the picture shows the click", PictureChange(pictureBefore, Picture(target)));

    // 2. Covered by a topmost window of the probe's own, which is put in front
    SetWindowPos(target, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    HWND cover = Cover(target);
    Pump(300);
    // Covered by geometry only (Chromium's covered-window check looks at what is on top, not at the focus): the probe
    // never moves the focus, so whatever the user is doing keeps it
    Note(engine, L"page in front (has the focus)", SameRoot(GetForegroundWindow(), target) ? L"yes" : L"no");
    Pump(3500);   // Chromium checks for covered windows every second or so
    Note(engine, L"page visibility while covered", vis());
    wasFront = SameRoot(GetForegroundWindow(), target);

    pictureBefore = Picture(target);
    invoke->Invoke();
    Note(engine, L"covered: Invoke the button", WaitTitle(target, L"clicks=2|", 3000) ? L"page reacted" : L"NO REACTION");
    Pump(400);
    Note(engine, L"covered: the picture (PrintWindow) shows the click", PictureChange(pictureBefore, Picture(target)));
    Note(engine, L"covered: app came to the front after Invoke", frontNow());

    auto setValue = [&](const wchar_t* name, const wchar_t* value, const std::wstring& token, const std::wstring& label) {
        IUIAutomationElement* el = FindByName(uia, target, name, 4000);
        if (!el) { Note(engine, label, L"NOT FOUND"); return; }
        IUIAutomationValuePattern* vp = nullptr;
        el->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&vp));
        if (!vp) { Note(engine, label, L"no Value pattern"); el->Release(); return; }
        BSTR b = SysAllocString(value);
        const HRESULT hr = vp->SetValue(b);
        SysFreeString(b);
        const bool reached = SUCCEEDED(hr) && WaitTitle(target, token, 3000);
        BSTR back = nullptr;
        vp->get_CurrentValue(&back);
        const std::wstring readBack = back ? std::wstring(back, SysStringLen(back)) : std::wstring();
        if (back) SysFreeString(back);
        Note(engine, label, std::wstring(FAILED(hr) ? L"SetValue FAILED" : reached ? L"page state has it" : L"NOT in the page state") +
                                L" (reads back “" + readBack + L"”)");
        vp->Release();
        el->Release();
    };
    setValue(L"Probe box", L"hello", L"|box=hello|", L"covered: SetValue on a text box");
    setValue(L"Tracked box", L"hello", L"|tracked=hello|", L"covered: SetValue on a React-style box");
    setValue(L"Rich box", L"hello", L"|rich=hello|", L"covered: SetValue on a rich (contenteditable) box");
    Note(engine, L"covered: app came to the front after typing", frontNow());

    if (IUIAutomationElement* chk = FindByName(uia, target, L"Probe check", 4000)) {
        IUIAutomationTogglePattern* tp = nullptr;
        chk->GetCurrentPatternAs(UIA_TogglePatternId, IID_PPV_ARGS(&tp));
        if (tp) {
            tp->Toggle();
            Note(engine, L"covered: Toggle a checkbox", WaitTitle(target, L"|chk=true", 3000) ? L"page reacted" : L"NO REACTION");
            tp->Release();
        } else {
            Note(engine, L"covered: Toggle a checkbox", L"no Toggle pattern");
        }
        chk->Release();
    }
    Note(engine, L"covered: app came to the front at the end", frontNow());
    Note(engine, L"page visibility at the end", vis());

    invoke->Release();
    button->Release();
    DestroyWindow(cover);
    Pump(100);
}

// Starts a program, waits for the probe page's window; closes and stops only what it started
void RunEngine(IUIAutomation* uia, const std::wstring& engine, const std::wstring& exe, const std::wstring& args) {
    Out(L"\n== " + engine + L" ==\n");
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) { Note(engine, L"start", L"not installed: " + exe); return; }
    if (FindProbeWindow()) { Note(engine, L"start", L"a probe window is already open; close it first"); return; }
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNOACTIVATE;   // its window opens without taking the focus (where the app honours it)
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        Note(engine, L"start", L"couldn't start");
        return;
    }
    CloseHandle(pi.hThread);
    HWND target = nullptr;
    for (int i = 0; i < 150 && !target; ++i) { Pump(200); target = FindProbeWindow(); }
    if (!target) {
        Note(engine, L"start", L"no probe window within 30 s");
    } else {
        Probe(uia, engine, target);
        PostMessageW(target, WM_CLOSE, 0, 0);
    }
    if (WaitForSingleObject(pi.hProcess, 8000) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 0);   // the one it started
    CloseHandle(pi.hProcess);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bool chrome = false, edge = false, webview2 = false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        chrome = chrome || a == L"chrome";
        edge = edge || a == L"edge";
        webview2 = webview2 || a == L"webview2";
    }
    const bool named = chrome || edge || webview2 || (argc > 1 && std::wstring(argv[1]) == L"none");
    if (!named) chrome = edge = webview2 = true;
    // Locked: Chromium counts every window as covered (the page is "hidden" and its controls aren't offered), so its rows
    // say nothing about covered windows on an unlocked screen
    {
        bool locked = false;
        HDESK input = OpenInputDesktop(0, FALSE, GENERIC_READ);
        wchar_t name[64] = {};
        DWORD needed = 0;
        if (!input || !GetUserObjectInformationW(input, UOI_NAME, name, sizeof(name), &needed) || _wcsicmp(name, L"Default") != 0) locked = true;
        if (input) CloseDesktop(input);
        if (HWND fg = GetForegroundWindow()) {
            DWORD pid = 0;
            GetWindowThreadProcessId(fg, &pid);
            if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
                wchar_t path[MAX_PATH] = {};
                DWORD n = MAX_PATH;
                if (QueryFullProcessImageNameW(p, 0, path, &n) && (wcsstr(path, L"LockApp.exe") || wcsstr(path, L"LogonUI.exe"))) locked = true;
                CloseHandle(p);
            }
        }
        if (locked) Out(L"WARNING: the PC is locked. Chrome and Edge count every window as covered then, so their rows don't count; run "
                        L"this again while you're at the PC.\n");
    }
    {
        LASTINPUTINFO li = { sizeof(li) };
        const bool wantAll = chrome || edge || webview2;
        if (wantAll && GetLastInputInfo(&li) && GetTickCount() - li.dwTime < 60000 && !(argc > 1 && std::wstring(argv[argc - 1]) == L"--now")) {
            Out(L"You've used the PC in the last minute: the probe opens windows of its own on the screen, so it waits until you've been away "
                L"for a minute (add --now to run anyway).\n");
            return 2;
        }
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUIAutomation* uia = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) {
        Out(L"UI Automation isn't available\n");
        return 1;
    }

    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    const fs::path work = fs::path(tmp) / L"wincast_background_probe";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);
    const fs::path page = work / L"probe.html";
    { std::ofstream(page, std::ios::binary) << kPage; }
    std::wstring url = L"file:///" + page.wstring();
    for (auto& c : url) if (c == L'\\') c = L'/';
    const std::wstring common = L"--no-first-run --no-default-browser-check --disable-sync --window-position=120,120 --window-size=640,460 ";

    wchar_t pf[MAX_PATH] = {}, pf86[MAX_PATH] = {};
    GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH);
    GetEnvironmentVariableW(L"ProgramFiles(x86)", pf86, MAX_PATH);
    if (chrome)
        RunEngine(uia, L"Chrome", std::wstring(pf) + L"\\Google\\Chrome\\Application\\chrome.exe",
                  common + L"--user-data-dir=\"" + (work / L"chrome").wstring() + L"\" --app=\"" + url + L"\"");
    if (edge)
        RunEngine(uia, L"Edge", std::wstring(pf86) + L"\\Microsoft\\Edge\\Application\\msedge.exe",
                  common + L"--user-data-dir=\"" + (work / L"edge").wstring() + L"\" --app=\"" + url + L"\"");
    if (webview2) {
        // The WebView2 host: Microsoft's own WinForms control, as Office ships it, in a PowerShell window of the probe's own
        const fs::path bin = fs::path(pf) / L"Microsoft Office\\root\\Office16\\ADDINS\\Microsoft Power Query for Excel Integrated\\bin";
        const fs::path host = work / L"webview2_host.ps1";
        { std::ofstream(host, std::ios::binary) << kWebView2Host; }
        if (!fs::exists(bin / L"Microsoft.Web.WebView2.WinForms.dll")) {
            Out(L"\n== WebView2 ==\n");
            Note(L"WebView2", L"start", L"no WebView2 WinForms control found (looked in Office's Power Query folder)");
        } else {
            wchar_t sys[MAX_PATH] = {};
            GetSystemDirectoryW(sys, MAX_PATH);
            RunEngine(uia, L"WebView2", std::wstring(sys) + L"\\WindowsPowerShell\\v1.0\\powershell.exe",
                      L"-NoProfile -ExecutionPolicy Bypass -File \"" + host.wstring() + L"\" -Url \"" + url + L"\" -DataDir \"" +
                          (work / L"webview2").wstring() + L"\" -Bin \"" + bin.wstring() + L"\"");
        }
    }
    uia->Release();

    Out(L"\n== Summary (tab-separated) ==\n");
    for (const auto& r : g_rows) Out(r.engine + L"\t" + r.step + L"\t" + r.result + L"\n");
    Sleep(1500);
    fs::remove_all(work, ec);   // the throwaway profiles
    CoUninitialize();
    return 0;
}
