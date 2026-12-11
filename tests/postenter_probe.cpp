// Post-Enter probe (0.9.4, "wait less"): can Wincast press Enter in an app without taking the screen, by posting the key
// messages straight to the window (PostMessage) instead of real input (SendInput, which needs the window in front)?
// Everything happens in windows this probe creates itself, off-screen and never activated; it sends no real input at all,
// so the user's typing elsewhere is never touched.
//   Part A (always): classic Win32 controls in the probe's own windows: a multi-line Edit, a RichEdit, and a dialog
//     with a default button (the probe's message loop calls IsDialogMessage, as real dialog apps do).
//   Part B (--chromium): a page in Microsoft Edge with a throwaway profile (an app window of its own, off-screen, in a job
//     object so only what it started is closed): does a posted Enter reach a focused text box in a page?
//     It starts only once the user has been away for a minute (waits up to --wait seconds, default 0 = skip).
// Prints one line per check. Nothing is installed or changed.
#include <windows.h>
#include <richedit.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

void Out(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string u(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), u.data(), n, nullptr, nullptr);
    fwrite(u.data(), 1, u.size(), stdout);
    fwrite("\n", 1, 1, stdout);
    fflush(stdout);
}

bool OursInFront() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

void Pump(DWORD ms, HWND dialog) {
    const ULONGLONG until = GetTickCount64() + ms;
    MSG msg;
    while (GetTickCount64() < until) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (dialog && IsDialogMessageW(dialog, &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

// Enter as a key press would bring it (scan code 0x1C). `how`: 0 = key down + up only (the app's own TranslateMessage
// makes the character), 1 = the character only, 2 = all three (doubles Enter in apps whose loop translates keys)
void PostEnter(HWND to, int how = 0) {
    if (how != 1) PostMessageW(to, WM_KEYDOWN, VK_RETURN, 0x001C0001);
    if (how != 0) PostMessageW(to, WM_CHAR, L'\r', 0x001C0001);
    if (how != 1) PostMessageW(to, WM_KEYUP, VK_RETURN, 0xC01C0001);
}

int NewLines(const std::wstring& s) {
    int n = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') { ++n; if (i + 1 < s.size() && s[i + 1] == L'\n') ++i; }
        else if (s[i] == L'\n') ++n;
    }
    return n;
}

std::wstring TextOf(HWND w) {
    std::wstring s(static_cast<size_t>(GetWindowTextLengthW(w)) + 1, L'\0');
    GetWindowTextW(w, s.data(), static_cast<int>(s.size()));
    s.resize(wcslen(s.c_str()));
    return s;
}

bool g_dialogOk = false;
INT_PTR CALLBACK ProbeDialog(HWND, UINT msg, WPARAM wp, LPARAM) {
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) { g_dialogOk = true; return TRUE; }
    return FALSE;
}

void PartA() {
    Out(L"== Part A: classic Win32 controls in the probe's own windows ==");
    HINSTANCE inst = GetModuleHandleW(nullptr);
    LoadLibraryW(L"Msftedit.dll");
    // An off-screen host that is shown without activation: never the foreground window
    HWND host = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"Wincast post-enter probe", WS_POPUP | WS_VISIBLE, -4000, -4000, 600, 400,
                                nullptr, nullptr, inst, nullptr);
    const bool frontBefore = OursInFront();
    const wchar_t* ways[] = { L"key down+up", L"WM_CHAR only", L"down+char+up" };
    for (int how = 0; how < 3; ++how) {
        HWND edit = CreateWindowExW(0, L"EDIT", L"hello", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_WANTRETURN, 0, 0, 300, 100, host, nullptr, inst, nullptr);
        HWND rich = CreateWindowExW(0, MSFTEDIT_CLASS, L"hello", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_WANTRETURN, 0, 110, 300, 100, host, nullptr, inst, nullptr);
        SendMessageW(edit, EM_SETSEL, 5, 5);
        SendMessageW(rich, EM_SETSEL, 5, 5);
        PostEnter(edit, how);
        PostEnter(rich, how);
        Pump(400, nullptr);
        Out(std::wstring(L"Not focused, ") + ways[how] + L": Edit got " + std::to_wstring(NewLines(TextOf(edit))) + L" new line(s), RichEdit got " +
            std::to_wstring(NewLines(TextOf(rich))) + L" (1 = one Enter, as wanted)");
        DestroyWindow(edit);
        DestroyWindow(rich);
    }

    // A dialog with a default button: Enter in its text box should press OK (IsDialogMessage in the app's own loop)
    HWND dlg = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT, L"#32770", L"Wincast post-enter probe dialog", WS_POPUP | WS_VISIBLE,
                               -4000, -3000, 400, 200, nullptr, nullptr, inst, nullptr);
    SetWindowLongPtrW(dlg, DWLP_DLGPROC, reinterpret_cast<LONG_PTR>(&ProbeDialog));
    HWND box = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 10, 10, 200, 24, dlg, reinterpret_cast<HMENU>(100), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 10, 50, 80, 24, dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);
    SendMessageW(dlg, DM_SETDEFID, IDOK, 0);
    PostEnter(box);
    Pump(400, dlg);
    Out(std::wstring(L"Dialog default button, Enter posted to its text box: ") + (g_dialogOk ? L"OK pressed" : L"not pressed"));
    Out(std::wstring(L"Focus: probe windows in front before/after: ") + (frontBefore ? L"yes" : L"no") + L"/" + (OursInFront() ? L"yes" : L"no") +
        L" (no means the user's window kept the focus)");
    DestroyWindow(dlg);
    DestroyWindow(host);
}

DWORD IdleMs() {
    LASTINPUTINFO li = { sizeof(li) };
    return GetLastInputInfo(&li) ? GetTickCount() - li.dwTime : 0;
}

struct Found { HANDLE job; HWND top; HWND render; };
BOOL CALLBACK FindRender(HWND w, LPARAM lp) {
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 64);
    if (wcscmp(cls, L"Chrome_RenderWidgetHostHWND") == 0) { reinterpret_cast<Found*>(lp)->render = w; return FALSE; }
    return TRUE;
}
BOOL CALLBACK FindTop(HWND w, LPARAM lp) {
    auto* f = reinterpret_cast<Found*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (TextOf(w).rfind(L"Wincast post-enter page", 0) == 0) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        BOOL inJob = FALSE;
        if (p) { IsProcessInJob(p, f->job, &inJob); CloseHandle(p); }
        if (inJob) { f->top = w; return FALSE; }
    }
    return TRUE;
}

void PartB(int waitSeconds) {
    Out(L"== Part B: a page in Edge (throwaway profile, off-screen) ==");
    if (waitSeconds <= 0) { Out(L"Skipped (pass --chromium --wait N)."); return; }
    const ULONGLONG giveUp = GetTickCount64() + static_cast<ULONGLONG>(waitSeconds) * 1000;
    while (IdleMs() < 60000 && GetTickCount64() < giveUp) Sleep(1000);
    if (IdleMs() < 60000) { Out(L"Skipped: the user wasn't away for a minute within the wait (nothing was started)."); return; }
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / L"wincast_postenter_probe";
    std::error_code ec;
    fs::create_directories(dir / L"profile", ec);
    const fs::path page = dir / L"page.html";
    {
        std::ofstream f(page, std::ios::binary | std::ios::trunc);
        f << R"(<!doctype html><html><head><meta charset="utf-8"><title>Wincast post-enter page</title></head><body>
<textarea id="t" autofocus aria-label="Probe box"></textarea>
<script>var keys='';t.addEventListener('keydown',function(e){keys+=e.key+',';show();});
function show(){document.title='Wincast post-enter page|keys='+keys+'|value='+JSON.stringify(t.value)+'|focus='+document.hasFocus();}
setInterval(show,300);t.focus();show();</script></body></html>)";
    }
    std::wstring exe;
    for (const wchar_t* p : { L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe", L"C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe" })
        if (fs::exists(p)) exe = p;
    if (exe.empty()) { Out(L"Skipped: Edge not found."); return; }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = {};
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));
    std::wstring cmd = L"\"" + exe + L"\" --user-data-dir=\"" + (dir / L"profile").wstring() + L"\" --no-first-run --no-default-browser-check "
                       L"--window-position=-4000,-4000 --window-size=500,300 --app=\"file:///" + page.generic_wstring() + L"\"";
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNOACTIVATE;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) { Out(L"Couldn't start Edge."); return; }
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    Found f = { job, nullptr, nullptr };
    for (int i = 0; i < 100 && !f.top; ++i) { Sleep(150); EnumWindows(FindTop, reinterpret_cast<LPARAM>(&f)); }
    if (f.top) for (int i = 0; i < 40 && !f.render; ++i) { Sleep(150); EnumChildWindows(f.top, FindRender, reinterpret_cast<LPARAM>(&f)); }
    DWORD fgPid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &fgPid);
    HANDLE fgProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, fgPid);
    BOOL stole = FALSE;
    if (fgProc) { IsProcessInJob(fgProc, job, &stole); CloseHandle(fgProc); }
    Out(std::wstring(L"Edge page window: ") + (f.top ? L"found" : L"not found") + L", page view: " + (f.render ? L"found" : L"not found") +
        L", took the focus when it opened: " + (stole ? L"YES" : L"no"));
    // Current Chromium draws the page in the top-level window itself (no child view window unless accessibility asks for
    // one): then the keys go to the top-level window, which hands them to the focused view
    if (!f.render && f.top) {
        f.render = f.top;
        Out(L"(no child page view: posting to the top-level window)");
    }
    if (f.render && !stole) {
        Sleep(800);
        Out(L"Before: " + TextOf(f.top).substr(0, 120));
        // "a" as key down + up (the app's own loop would make the character), then "b" as a bare WM_CHAR, then Enter
        PostMessageW(f.render, WM_KEYDOWN, 'A', 0x001E0001);
        PostMessageW(f.render, WM_KEYUP, 'A', 0xC01E0001);
        PostMessageW(f.render, WM_CHAR, L'b', 0x00300001);
        PostEnter(f.render);
        Sleep(1200);
        Out(L"After posting a (keys), b (char) and Enter (keys) to the page view: " + TextOf(f.top).substr(0, 160));
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(job);   // closes everything this probe started (and nothing else)
    Sleep(500);
    fs::remove_all(dir, ec);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    bool chromium = false;
    int wait = 0;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--chromium") == 0) chromium = true;
        if (wcscmp(argv[i], L"--wait") == 0 && i + 1 < argc) wait = _wtoi(argv[++i]);
    }
    PartA();
    PartB(chromium ? wait : 0);
    return 0;
}
