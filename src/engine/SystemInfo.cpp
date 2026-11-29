#include "engine/SystemInfo.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <dxgi.h>
#include <psapi.h>
#include <wlanapi.h>
#include <algorithm>
#include <cstdio>
#include <map>

namespace Wincast::Engine::SystemInfo {

namespace {

std::wstring Fixed(double v, int decimals) {
    wchar_t buf[32];
    swprintf_s(buf, decimals == 0 ? L"%.0f" : L"%.1f", v);
    return buf;
}

double FileTimeToDouble(const FILETIME& ft) {
    return static_cast<double>((static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime);
}

} // namespace

Battery GetBattery() {
    Battery b;
    SYSTEM_POWER_STATUS s = {};
    if (!GetSystemPowerStatus(&s)) return b;
    b.present = s.BatteryFlag != 128 && s.BatteryFlag != 255 && s.BatteryLifePercent != 255;
    b.percent = s.BatteryLifePercent == 255 ? -1 : s.BatteryLifePercent;
    b.onAc = s.ACLineStatus == 1;
    b.charging = (s.BatteryFlag & 8) != 0;
    b.minutesLeft = s.BatteryLifeTime == static_cast<DWORD>(-1) ? -1 : static_cast<int>(s.BatteryLifeTime / 60);
    b.saver = s.SystemStatusFlag == 1;
    return b;
}

std::vector<Disk> GetDisks() {
    std::vector<Disk> out;
    wchar_t drives[256] = {};
    DWORD len = GetLogicalDriveStringsW(255, drives);
    for (const wchar_t* d = drives; d < drives + len && *d; d += wcslen(d) + 1) {
        if (GetDriveTypeW(d) != DRIVE_FIXED) continue;
        ULARGE_INTEGER freeToCaller = {}, total = {}, totalFree = {};
        if (!GetDiskFreeSpaceExW(d, &freeToCaller, &total, &totalFree)) continue;
        Disk disk;
        disk.root = d;
        wchar_t label[MAX_PATH + 1] = {};
        if (GetVolumeInformationW(d, label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0)) disk.label = label;
        disk.freeGb = static_cast<double>(freeToCaller.QuadPart) / (1024.0 * 1024 * 1024);
        disk.totalGb = static_cast<double>(total.QuadPart) / (1024.0 * 1024 * 1024);
        out.push_back(std::move(disk));
    }
    return out;
}

Memory GetMemory() {
    Memory m;
    MEMORYSTATUSEX ms = { sizeof(ms) };
    if (!GlobalMemoryStatusEx(&ms)) return m;
    m.totalGb = static_cast<double>(ms.ullTotalPhys) / (1024.0 * 1024 * 1024);
    m.usedGb = static_cast<double>(ms.ullTotalPhys - ms.ullAvailPhys) / (1024.0 * 1024 * 1024);
    m.percent = static_cast<int>(ms.dwMemoryLoad);
    return m;
}

int CpuPercent(int sampleMs) {
    FILETIME idle1, kernel1, user1, idle2, kernel2, user2;
    if (!GetSystemTimes(&idle1, &kernel1, &user1)) return -1;
    Sleep(static_cast<DWORD>(std::clamp(sampleMs, 50, 1000)));
    if (!GetSystemTimes(&idle2, &kernel2, &user2)) return -1;
    const double idle = FileTimeToDouble(idle2) - FileTimeToDouble(idle1);
    const double total = (FileTimeToDouble(kernel2) - FileTimeToDouble(kernel1)) + (FileTimeToDouble(user2) - FileTimeToDouble(user1));
    if (total <= 0) return -1;
    return std::clamp(static_cast<int>((1.0 - idle / total) * 100.0 + 0.5), 0, 100);
}

std::vector<ProcessUse> TopProcesses(size_t count) {
    std::vector<DWORD> pids(4096);
    DWORD bytes = 0;
    if (!K32EnumProcesses(pids.data(), static_cast<DWORD>(pids.size() * sizeof(DWORD)), &bytes)) return {};
    pids.resize(bytes / sizeof(DWORD));

    std::map<std::wstring, ProcessUse> byName;
    for (DWORD pid : pids) {
        if (pid == 0) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!h) continue;
        wchar_t path[MAX_PATH * 2] = {};
        DWORD len = ARRAYSIZE(path);
        PROCESS_MEMORY_COUNTERS pmc = { sizeof(pmc) };
        if (QueryFullProcessImageNameW(h, 0, path, &len) && K32GetProcessMemoryInfo(h, &pmc, sizeof(pmc))) {
            std::wstring name = path;
            const size_t slash = name.find_last_of(L"\\/");
            if (slash != std::wstring::npos) name.erase(0, slash + 1);
            auto& use = byName[Util::ToLowerW(name)];
            use.name = name;
            use.mb += static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024);
            ++use.count;
        }
        CloseHandle(h);
    }
    std::vector<ProcessUse> out;
    for (auto& [_, use] : byName) out.push_back(std::move(use));
    std::sort(out.begin(), out.end(), [](const ProcessUse& a, const ProcessUse& b) { return a.mb > b.mb; });
    if (out.size() > count) out.resize(count);
    return out;
}

Wifi GetWifi() {
    Wifi w;
    // Loaded only when asked: most launcher sessions never touch Wi-Fi details
    static HMODULE lib = LoadLibraryExW(L"wlanapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return w;
    using OpenFn = DWORD(WINAPI*)(DWORD, PVOID, PDWORD, PHANDLE);
    using CloseFn = DWORD(WINAPI*)(HANDLE, PVOID);
    using EnumFn = DWORD(WINAPI*)(HANDLE, PVOID, PWLAN_INTERFACE_INFO_LIST*);
    using QueryFn = DWORD(WINAPI*)(HANDLE, const GUID*, WLAN_INTF_OPCODE, PVOID, PDWORD, PVOID*, PWLAN_OPCODE_VALUE_TYPE);
    using FreeFn = VOID(WINAPI*)(PVOID);
    auto open = reinterpret_cast<OpenFn>(GetProcAddress(lib, "WlanOpenHandle"));
    auto close = reinterpret_cast<CloseFn>(GetProcAddress(lib, "WlanCloseHandle"));
    auto enumIf = reinterpret_cast<EnumFn>(GetProcAddress(lib, "WlanEnumInterfaces"));
    auto query = reinterpret_cast<QueryFn>(GetProcAddress(lib, "WlanQueryInterface"));
    auto freeMem = reinterpret_cast<FreeFn>(GetProcAddress(lib, "WlanFreeMemory"));
    if (!open || !close || !enumIf || !query || !freeMem) return w;

    DWORD version = 0;
    HANDLE client = nullptr;
    if (open(2, nullptr, &version, &client) != ERROR_SUCCESS) return w;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (enumIf(client, nullptr, &list) == ERROR_SUCCESS && list) {
        w.adapter = list->dwNumberOfItems > 0;
        for (DWORD i = 0; i < list->dwNumberOfItems && !w.connected; ++i) {
            const auto& info = list->InterfaceInfo[i];
            if (info.isState != wlan_interface_state_connected) continue;
            DWORD size = 0;
            PWLAN_CONNECTION_ATTRIBUTES attrs = nullptr;
            if (query(client, &info.InterfaceGuid, wlan_intf_opcode_current_connection, nullptr, &size,
                      reinterpret_cast<PVOID*>(&attrs), nullptr) == ERROR_SUCCESS && attrs) {
                w.connected = true;
                const auto& ssid = attrs->wlanAssociationAttributes.dot11Ssid;
                std::string raw(reinterpret_cast<const char*>(ssid.ucSSID), std::min<ULONG>(ssid.uSSIDLength, 32));
                w.ssid = Util::ToWide(raw);
                w.signalPercent = static_cast<int>(attrs->wlanAssociationAttributes.wlanSignalQuality);
                freeMem(attrs);
            }
        }
        freeMem(list);
    }
    close(client, nullptr);
    return w;
}

std::wstring FormatBattery(const Battery& b) {
    if (!b.present) return L"Battery: none (a desktop PC, or Windows can't see one).";
    std::wstring s = L"Battery: " + std::to_wstring(b.percent) + L"%";
    if (b.charging) s += L", charging";
    else if (b.onAc) s += L", plugged in";
    else s += L", on battery";
    if (!b.onAc && b.minutesLeft > 0) s += L", about " + std::to_wstring(b.minutesLeft / 60) + L" h " + std::to_wstring(b.minutesLeft % 60) + L" min left";
    if (b.saver) s += L", battery saver on";
    return s + L".";
}

std::wstring FormatDisks(const std::vector<Disk>& disks) {
    if (disks.empty()) return L"Disks: none found.";
    std::wstring s = L"Disks:";
    for (const auto& d : disks) {
        std::wstring name = d.root.substr(0, 2);
        if (!d.label.empty()) name += L" (" + d.label + L")";
        s += L" " + name + L" " + Fixed(d.freeGb, 0) + L" GB free of " + Fixed(d.totalGb, 0) + L" GB;";
    }
    s.back() = L'.';
    return s;
}

std::wstring FormatTop(const std::vector<ProcessUse>& top) {
    if (top.empty()) return L"Programs using the most memory: unknown.";
    std::wstring s = L"Programs using the most memory:";
    for (const auto& p : top) {
        s += L" " + p.name + L" " + (p.mb >= 1024 ? Fixed(p.mb / 1024, 1) + L" GB" : Fixed(p.mb, 0) + L" MB");
        if (p.count > 1) s += L" (" + std::to_wstring(p.count) + L" processes)";
        s += L";";
    }
    s.back() = L'.';
    return s;
}

namespace {
std::wstring RegText(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t buf[512];
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return Util::TrimW(buf);
}
DWORD RegNumber(HKEY root, const wchar_t* key, const wchar_t* value) {
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(root, key, value, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS) return 0;
    return v;
}
} // namespace

std::wstring WindowsName(const std::wstring& productName, int build) {
    std::wstring name = productName.empty() ? std::wstring(L"Windows") : productName;
    if (build >= 22000) {
        if (const size_t at = name.find(L"Windows 10"); at != std::wstring::npos) name.replace(at, 10, L"Windows 11");
    }
    return name;
}

Hardware GetHardware() {
    Hardware h;
    h.cpu = RegText(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
    h.threads = static_cast<int>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    MEMORYSTATUSEX ms = { sizeof(ms) };
    if (GlobalMemoryStatusEx(&ms)) h.ramGb = static_cast<double>(ms.ullTotalPhys) / (1024.0 * 1024 * 1024);
    // Graphics cards through DXGI (loaded only when asked), skipping Microsoft's software renderer
    if (HMODULE dxgi = LoadLibraryW(L"dxgi.dll")) {
        using Create = HRESULT(WINAPI*)(REFIID, void**);
        if (auto create = reinterpret_cast<Create>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) {
            IDXGIFactory1* factory = nullptr;
            if (SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory) {
                IDXGIAdapter1* adapter = nullptr;
                for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND && i < 8; ++i) {
                    DXGI_ADAPTER_DESC1 d{};
                    if (SUCCEEDED(adapter->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                        const std::wstring name = Util::TrimW(d.Description);
                        const bool seen = std::any_of(h.gpus.begin(), h.gpus.end(), [&](const auto& g) { return g.first == name; });
                        if (!seen) h.gpus.push_back({ name, static_cast<unsigned long long>(d.DedicatedVideoMemory) });
                    }
                    adapter->Release();
                }
                factory->Release();
            }
        }
        FreeLibrary(dxgi);
    }
    const wchar_t* nt = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    const std::wstring buildText = RegText(HKEY_LOCAL_MACHINE, nt, L"CurrentBuild");
    const int build = _wtoi(buildText.c_str());
    const DWORD ubr = RegNumber(HKEY_LOCAL_MACHINE, nt, L"UBR");
    const std::wstring display = RegText(HKEY_LOCAL_MACHINE, nt, L"DisplayVersion");
    h.windows = WindowsName(RegText(HKEY_LOCAL_MACHINE, nt, L"ProductName"), build) + (display.empty() ? L"" : L" " + display) +
                (buildText.empty() ? L"" : L" (build " + buildText + (ubr ? L"." + std::to_wstring(ubr) : L"") + L")");
    h.maker = RegText(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemManufacturer");
    h.model = RegText(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemProductName");
    return h;
}

std::wstring FormatHardware(const Hardware& h) {
    std::wstring out = L"Processor: " + (h.cpu.empty() ? std::wstring(L"unknown") : h.cpu) +
                       (h.threads > 0 ? L" (" + std::to_wstring(h.threads) + L" threads)" : L"") + L".";
    if (h.gpus.empty()) out += L"\nGraphics: none found.";
    for (const auto& [name, vram] : h.gpus) {
        out += L"\nGraphics: " + name;
        if (vram >= 512ull * 1024 * 1024) out += L" (" + Fixed(static_cast<double>(vram) / (1024.0 * 1024 * 1024), 0) + L" GB of its own memory)";
        else out += L" (shares the PC's memory)";
        out += L".";
    }
    if (h.ramGb > 0) out += L"\nRAM: " + Fixed(h.ramGb, 0) + L" GB.";
    if (!h.windows.empty()) out += L"\nWindows: " + h.windows + L".";
    if (!h.maker.empty() || !h.model.empty()) out += L"\nDevice: " + Util::TrimW(h.maker + L" " + h.model) + L".";
    return out;
}

std::wstring Describe(const std::wstring& whatIn) {
    const std::wstring what = Util::ToLowerW(Util::TrimW(whatIn));
    const bool all = what.empty() || what == L"all";
    std::wstring out;
    auto add = [&](const std::wstring& line) { out += (out.empty() ? L"" : L"\n") + line; };
    if (all || what == L"pc" || what == L"hardware" || what == L"gpu" || what == L"graphics" || what == L"specs" || what == L"device" ||
        what == L"os" || what == L"windows" || what == L"system")
        add(FormatHardware(GetHardware()));

    if (all || what == L"battery" || what == L"power") add(FormatBattery(GetBattery()));
    if (all || what == L"wifi" || what == L"network" || what == L"internet") {
        Wifi w = GetWifi();
        if (!w.adapter) add(L"Wi-Fi: no Wi-Fi adapter (the PC may use a cable).");
        else if (!w.connected) add(L"Wi-Fi: not connected.");
        else add(L"Wi-Fi: connected to \"" + w.ssid + L"\", signal " + std::to_wstring(w.signalPercent) + L"%.");
    }
    if (all || what == L"disk" || what == L"storage" || what == L"space") add(FormatDisks(GetDisks()));
    if (all || what == L"memory" || what == L"ram" || what == L"top_processes" || what == L"processes") {
        Memory m = GetMemory();
        add(L"Memory: " + Fixed(m.usedGb, 1) + L" of " + Fixed(m.totalGb, 1) + L" GB in use (" + std::to_wstring(m.percent) + L"%).");
    }
    if (all || what == L"cpu" || what == L"processor") add(L"CPU: " + std::to_wstring(CpuPercent()) + L"% busy right now.");
    if (all || what == L"memory" || what == L"ram" || what == L"top_processes" || what == L"processes" || what == L"cpu") {
        add(FormatTop(TopProcesses(5)));
    }
    if (out.empty()) out = L"Unknown status \"" + whatIn + L"\". Use pc, battery, wifi, disk, memory, cpu, top_processes or all.";
    return out;
}

} // namespace Wincast::Engine::SystemInfo
