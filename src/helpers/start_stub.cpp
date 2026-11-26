// WincastStart.exe: what the Store package's StartupTask runs at sign-in. A StartupTask can't pass arguments, and
// Windows only lets an app switch the startup tasks of its own entry, so the task sits on the main Wincast entry and
// points here; this starts Wincast.exe --hidden next to it (inheriting the package identity) and exits.
#include <windows.h>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (n == 0 || n >= ARRAYSIZE(path)) return 1;
    std::wstring dir(path);
    dir.resize(dir.find_last_of(L'\\'));
    std::wstring cmd = L"\"" + dir + L"\\Wincast.exe\" --hidden";
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return 2;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
