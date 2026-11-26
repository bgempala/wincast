#include "engine/SystemCommands.h"
#include "engine/FileOps.h"
#include "engine/Media.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>

namespace Wincast::Engine::SystemCommands {

namespace {

struct Action {
    enum Kind { Uri, Exec, Builtin } kind = Uri;
    const wchar_t* file = L"";    // URI, program or ms-settings page
    const wchar_t* args = L"";
};

struct Row {
    Entry entry;
    Action action;
};

Row Settings(const wchar_t* key, const wchar_t* title, const wchar_t* subtitle, const wchar_t* glyph,
             std::vector<std::wstring> aliases, const wchar_t* uri) {
    Row r;
    r.entry = { std::wstring(L"settings:") + key, title, subtitle, glyph, L"Settings", std::move(aliases), false };
    r.action = { Action::Uri, uri, L"" };
    return r;
}

Row Tool(const wchar_t* key, const wchar_t* title, const wchar_t* subtitle, const wchar_t* glyph,
         std::vector<std::wstring> aliases, const wchar_t* file, const wchar_t* args = L"") {
    Row r;
    r.entry = { std::wstring(L"tool:") + key, title, subtitle, glyph, L"Tool", std::move(aliases), false };
    r.action = { Action::Exec, file, args };
    return r;
}

Row System(const wchar_t* key, const wchar_t* title, const wchar_t* subtitle, const wchar_t* glyph,
           std::vector<std::wstring> aliases, bool confirm, Action action) {
    Row r;
    r.entry = { key, title, subtitle, glyph, L"System", std::move(aliases), confirm };
    r.action = action;
    return r;
}

const std::vector<Row>& Table() {
    static const std::vector<Row> rows = [] {
        std::vector<Row> t;
        // ---- System actions
        t.push_back(System(L"lock", L"Lock", L"Lock this PC", L"\U0001F512", { L"lock screen", L"lock pc", L"lock computer" }, false, { Action::Builtin }));
        t.push_back(System(L"sleep", L"Sleep", L"Put the PC to sleep", L"\U0001F634", { L"suspend" }, true, { Action::Builtin }));
        t.push_back(System(L"restart", L"Restart", L"Restart this PC", L"\U0001F504", { L"reboot" }, true, { Action::Builtin }));
        t.push_back(System(L"shutdown", L"Shut down", L"Turn this PC off", L"⏻️", { L"power off", L"turn off", L"shutdown" }, true, { Action::Builtin }));
        t.push_back(System(L"signout", L"Sign out", L"Sign out of Windows", L"\U0001F6AA", { L"log out", L"logoff", L"log off", L"logout" }, true, { Action::Builtin }));
        t.push_back(System(L"recycle", L"Empty Recycle Bin", L"Permanently delete what's in the bin", L"\U0001F5D1️", { L"trash", L"clean bin", L"empty trash" }, false, { Action::Builtin }));
        t.push_back(System(L"playpause", L"Play / pause", L"Music or video playing now", L"⏯️", { L"play", L"pause", L"play pause", L"resume music" }, false, { Action::Builtin }));
        t.push_back(System(L"nexttrack", L"Next track", L"Skip to the next song or video", L"⏭️", { L"next song", L"skip song", L"next track" }, false, { Action::Builtin }));
        t.push_back(System(L"prevtrack", L"Previous track", L"Back to the previous song", L"⏮️", { L"previous song", L"previous track", L"last song" }, false, { Action::Builtin }));
        t.push_back(System(L"mute", L"Toggle mute", L"Mute or unmute the speakers", L"🔇", { L"mute", L"unmute", L"silence" }, false, { Action::Builtin }));
        t.push_back(System(L"volup", L"Volume up", L"Speakers 10% louder", L"🔊", { L"volume up", L"louder", L"increase volume" }, false, { Action::Builtin }));
        t.push_back(System(L"voldown", L"Volume down", L"Speakers 10% quieter", L"🔉", { L"volume down", L"quieter", L"lower volume" }, false, { Action::Builtin }));
        t.push_back(System(L"undoai", L"Undo the AI's last file change", L"Moves and renames go back (the AI never deletes)", L"↩️", { L"undo ai", L"undo file change", L"undo sort" }, false, { Action::Builtin }));
        t.push_back(System(L"darkmode", L"Toggle dark mode", L"Switch Windows and apps between dark and light", L"\U0001F319", { L"dark mode", L"light mode", L"theme", L"night mode" }, false, { Action::Builtin }));

        // ---- Settings pages
        t.push_back(Settings(L"bluetooth", L"Bluetooth settings", L"Pair and manage devices", L"\U0001F4F6", { L"bluetooth", L"pair", L"devices" }, L"ms-settings:bluetooth"));
        t.push_back(Settings(L"wifi", L"Wi-Fi settings", L"Wireless networks", L"\U0001F4F6", { L"wifi", L"wi-fi", L"wireless" }, L"ms-settings:network-wifi"));
        t.push_back(Settings(L"network", L"Network settings", L"Status, Ethernet, proxy", L"\U0001F310", { L"network", L"internet", L"ethernet", L"proxy" }, L"ms-settings:network"));
        t.push_back(Settings(L"vpn", L"VPN settings", L"Virtual private networks", L"\U0001F6E1️", { L"vpn" }, L"ms-settings:network-vpn"));
        t.push_back(Settings(L"display", L"Display settings", L"Resolution, scaling, brightness, night light", L"\U0001F5A5️", { L"display", L"screen", L"resolution", L"brightness", L"scaling", L"monitor" }, L"ms-settings:display"));
        t.push_back(Settings(L"nightlight", L"Night light", L"Warmer screen colours in the evening", L"\U0001F319", { L"night light", L"blue light" }, L"ms-settings:nightlight"));
        t.push_back(Settings(L"sound", L"Sound settings", L"Volume, input and output devices", L"\U0001F50A", { L"sound", L"volume", L"audio", L"speaker", L"microphone" }, L"ms-settings:sound"));
        t.push_back(Settings(L"battery", L"Battery settings", L"Battery saver and usage", L"\U0001F50B", { L"battery", L"battery saver" }, L"ms-settings:batterysaver"));
        t.push_back(Settings(L"power", L"Power & sleep settings", L"When the screen and PC sleep", L"⚡", { L"power", L"power and sleep", L"sleep settings" }, L"ms-settings:powersleep"));
        t.push_back(Settings(L"storage", L"Storage settings", L"Disk space and Storage Sense", L"\U0001F4BE", { L"storage", L"disk space", L"free space", L"storage sense" }, L"ms-settings:storagesense"));
        t.push_back(Settings(L"apps", L"Installed apps", L"Uninstall and manage apps", L"\U0001F4E6", { L"apps", L"uninstall", L"installed apps", L"apps and features", L"programs" }, L"ms-settings:appsfeatures"));
        t.push_back(Settings(L"defaultapps", L"Default apps", L"Which app opens which file", L"\U0001F4C2", { L"default apps", L"default browser", L"file associations" }, L"ms-settings:defaultapps"));
        t.push_back(Settings(L"startupapps", L"Startup apps", L"What runs when you sign in", L"\U0001F680", { L"startup", L"startup apps", L"autostart" }, L"ms-settings:startupapps"));
        t.push_back(Settings(L"update", L"Windows Update", L"Check for updates", L"⬆️", { L"windows update", L"updates", L"update" }, L"ms-settings:windowsupdate"));
        t.push_back(Settings(L"privacy", L"Privacy settings", L"Permissions for apps", L"\U0001F512", { L"privacy", L"permissions" }, L"ms-settings:privacy"));
        t.push_back(Settings(L"camera", L"Camera privacy", L"Which apps may use the camera", L"\U0001F4F7", { L"camera", L"webcam" }, L"ms-settings:privacy-webcam"));
        t.push_back(Settings(L"micprivacy", L"Microphone privacy", L"Which apps may use the microphone", L"\U0001F3A4", { L"microphone", L"mic" }, L"ms-settings:privacy-microphone"));
        t.push_back(Settings(L"personalization", L"Personalization", L"Background, colours, themes", L"\U0001F3A8", { L"personalization", L"wallpaper", L"background", L"themes", L"colors", L"colours" }, L"ms-settings:personalization"));
        t.push_back(Settings(L"taskbar", L"Taskbar settings", L"Taskbar behaviour and icons", L"▬", { L"taskbar" }, L"ms-settings:taskbar"));
        t.push_back(Settings(L"notifications", L"Notification settings", L"Which apps may notify you", L"\U0001F514", { L"notifications", L"focus assist", L"do not disturb" }, L"ms-settings:notifications"));
        t.push_back(Settings(L"mouse", L"Mouse settings", L"Pointer speed and buttons", L"\U0001F5B1️", { L"mouse", L"touchpad", L"pointer", L"cursor" }, L"ms-settings:mousetouchpad"));
        t.push_back(Settings(L"typing", L"Typing settings", L"Autocorrect and text suggestions", L"⌨️", { L"typing", L"keyboard", L"autocorrect" }, L"ms-settings:typing"));
        t.push_back(Settings(L"datetime", L"Date & time settings", L"Time zone and clock", L"\U0001F552", { L"date and time", L"time zone", L"clock settings" }, L"ms-settings:dateandtime"));
        t.push_back(Settings(L"language", L"Language & region", L"Display language and keyboards", L"\U0001F310", { L"language", L"region", L"keyboard layout" }, L"ms-settings:regionlanguage"));
        t.push_back(Settings(L"accounts", L"Your account", L"Account info and sign-in options", L"\U0001F464", { L"account", L"accounts", L"sign-in", L"password" }, L"ms-settings:yourinfo"));
        t.push_back(Settings(L"about", L"About this PC", L"Device name, specs, Windows version", L"ℹ️", { L"about", L"pc name", L"specs", L"system info", L"windows version" }, L"ms-settings:about"));
        t.push_back(Settings(L"multitasking", L"Multitasking settings", L"Snap windows and virtual desktops", L"\U0001FA9F", { L"multitasking", L"snap", L"virtual desktops" }, L"ms-settings:multitasking"));
        t.push_back(Settings(L"optionalfeatures", L"Optional features", L"Add or remove Windows features", L"\U0001F9E9", { L"optional features", L"windows features" }, L"ms-settings:optionalfeatures"));
        t.push_back(Settings(L"security", L"Windows Security", L"Antivirus, firewall, protection", L"\U0001F6E1️", { L"security", L"defender", L"antivirus", L"firewall", L"virus" }, L"windowsdefender:"));

        // ---- Admin tools
        t.push_back(Tool(L"taskmgr", L"Task Manager", L"Processes, performance, startup", L"\U0001F4CA", { L"task manager", L"processes", L"end task" }, L"taskmgr.exe"));
        t.push_back(Tool(L"devmgmt", L"Device Manager", L"Hardware and drivers", L"\U0001F527", { L"device manager", L"drivers", L"hardware" }, L"devmgmt.msc"));
        t.push_back(Tool(L"services", L"Services", L"Start and stop Windows services", L"⚙️", { L"services", L"windows services" }, L"services.msc"));
        t.push_back(Tool(L"diskmgmt", L"Disk Management", L"Partitions and drives", L"\U0001F4BD", { L"disk management", L"partitions", L"drives" }, L"diskmgmt.msc"));
        t.push_back(Tool(L"eventvwr", L"Event Viewer", L"System and application logs", L"\U0001F4DC", { L"event viewer", L"logs" }, L"eventvwr.msc"));
        t.push_back(Tool(L"control", L"Control Panel", L"The classic settings", L"\U0001F39B️", { L"control panel" }, L"control.exe"));
        t.push_back(Tool(L"envvars", L"Environment variables", L"Edit PATH and other variables", L"\U0001F9EE", { L"environment variables", L"env vars", L"path variable" }, L"rundll32.exe", L"sysdm.cpl,EditEnvironmentVariables"));
        t.push_back(Tool(L"resmon", L"Resource Monitor", L"CPU, memory, disk and network use", L"\U0001F4C8", { L"resource monitor", L"resmon" }, L"resmon.exe"));
        t.push_back(Tool(L"msinfo", L"System Information", L"Detailed hardware and software report", L"\U0001F5A5️", { L"system information", L"msinfo" }, L"msinfo32.exe"));
        t.push_back(Tool(L"regedit", L"Registry Editor", L"Needs administrator approval", L"\U0001F5C4️", { L"registry", L"regedit" }, L"regedit.exe"));
        return t;
    }();
    return rows;
}

bool ShellOpen(const wchar_t* file, const wchar_t* args, std::wstring& error) {
    HINSTANCE r = ShellExecuteW(nullptr, L"open", file, args && *args ? args : nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) {
        error = L"Windows couldn't open it";
        return false;
    }
    return true;
}

bool ToggleDarkMode(std::wstring& error) {
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    DWORD value = 1, size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, key, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    const DWORD next = value ? 0 : 1; // light -> dark and back

    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_SET_VALUE, &h) != ERROR_SUCCESS) {
        error = L"Couldn't change the theme";
        return false;
    }
    RegSetValueExW(h, L"AppsUseLightTheme", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&next), sizeof(next));
    RegSetValueExW(h, L"SystemUsesLightTheme", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&next), sizeof(next));
    RegCloseKey(h);

    DWORD_PTR result = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 1000, &result);
    return true;
}

} // namespace

const std::vector<Entry>& All() {
    static const std::vector<Entry> entries = [] {
        std::vector<Entry> e;
        for (const auto& row : Table()) e.push_back(row.entry);
        return e;
    }();
    return entries;
}

const Entry* Find(const std::wstring& id) {
    for (const auto& e : All()) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

std::vector<SearchResultItem> Match(const std::wstring& query, size_t maxResults) {
    std::vector<SearchResultItem> out;
    const std::wstring q = Util::ToLowerW(Util::TrimW(query));
    // Three letters or more: two letters ("lo") must never put Lock or Sign out above the app you meant
    if (q.size() < 3) return out;

    for (const auto& e : All()) {
        int best = Util::FuzzyScoreLower(q, Util::ToLowerW(e.title));
        for (const auto& alias : e.aliases) best = std::max(best, Util::FuzzyScoreLower(q, alias));
        if (best < 650) continue; // a prefix or a whole-word / substring match, not a loose subsequence

        SearchResultItem item;
        item.id = L"sys:" + e.id;
        item.type = ItemType::SystemCommand;
        item.title = e.title;
        item.subtitle = e.subtitle;
        item.accessory = e.group;
        item.iconGlyph = e.glyph;
        item.score = best >= 800 ? best - 30 : best - 120; // slightly below an equally good app match
        out.push_back(std::move(item));
    }
    std::stable_sort(out.begin(), out.end());
    if (out.size() > maxResults) out.resize(maxResults);
    return out;
}

bool Run(const std::wstring& id, std::wstring& error) {
    for (const auto& row : Table()) {
        if (row.entry.id != id) continue;

        switch (row.action.kind) {
            case Action::Uri:
            case Action::Exec:
                return ShellOpen(row.action.file, row.action.args, error);

            case Action::Builtin:
                if (id == L"lock") {
                    if (!LockWorkStation()) { error = L"Windows refused to lock"; return false; }
                    return true;
                }
                if (id == L"sleep") return ShellOpen(L"rundll32.exe", L"powrprof.dll,SetSuspendState 0,1,0", error);
                if (id == L"restart") return ShellOpen(L"shutdown.exe", L"/r /t 0", error);
                if (id == L"shutdown") return ShellOpen(L"shutdown.exe", L"/s /t 0", error);
                if (id == L"signout") return ShellOpen(L"shutdown.exe", L"/l", error);
                if (id == L"recycle") {
                    HRESULT hr = SHEmptyRecycleBinW(nullptr, nullptr, 0); // Windows asks for confirmation itself
                    return SUCCEEDED(hr) || hr == S_FALSE;
                }
                if (id == L"darkmode") return ToggleDarkMode(error);
                if (id == L"playpause" || id == L"nexttrack" || id == L"prevtrack" || id == L"volup" || id == L"voldown") {
                    std::wstring message;
                    const wchar_t* action = id == L"playpause" ? L"play_pause" : id == L"nexttrack" ? L"next" : id == L"prevtrack" ? L"previous"
                                          : id == L"volup" ? L"volume_up" : L"volume_down";
                    if (!Media::Control(action, 10, error)) return false;
                    return true;
                }
                if (id == L"mute") {
                    INPUT in[2] = {};
                    in[0].type = in[1].type = INPUT_KEYBOARD;
                    in[0].ki.wVk = in[1].ki.wVk = VK_VOLUME_MUTE;
                    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                    SendInput(2, in, sizeof(INPUT));   // Windows shows its volume flyout
                    return true;
                }
                if (id == L"undoai") {
                    const auto undone = FileOps::UndoLast();
                    if (!undone.ok) error = undone.message;
                    return undone.ok;
                }
                break;
        }
        error = L"Not supported";
        return false;
    }
    error = L"Unknown command";
    return false;
}

} // namespace Wincast::Engine::SystemCommands
