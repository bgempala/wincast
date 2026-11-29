#pragma once

#include <string>
#include <vector>

namespace Wincast::Engine::SystemInfo {

// Answers "how much battery / disk / memory is left, what's slowing my PC down" for the AI. Only plain Win32 calls
// that are already in memory; Wi-Fi details load wlanapi.dll the first time they are asked for.

struct Battery {
    bool present = false;       // false on desktops
    int percent = -1;
    bool onAc = false;
    bool charging = false;
    int minutesLeft = -1;       // -1: Windows doesn't know (charging, or still estimating)
    bool saver = false;
};
Battery GetBattery();

struct Disk {
    std::wstring root;          // "C:\"
    std::wstring label;
    double freeGb = 0, totalGb = 0;
};
std::vector<Disk> GetDisks();   // fixed drives only

struct Memory {
    double usedGb = 0, totalGb = 0;
    int percent = 0;
};
Memory GetMemory();

// Whole-PC CPU use over a short sample (blocks for sampleMs).
int CpuPercent(int sampleMs = 250);

struct ProcessUse {
    std::wstring name;          // "chrome.exe"
    double mb = 0;              // working set of all its processes together
    int count = 0;
};
// Programs using the most memory, grouped by program (Chrome's many processes count as one).
std::vector<ProcessUse> TopProcesses(size_t count);

struct Wifi {
    bool adapter = false;       // a Wi-Fi adapter exists
    bool connected = false;
    std::wstring ssid;
    int signalPercent = -1;
};
Wifi GetWifi();

// Text for the AI. `what`: pc, battery, wifi, disk, memory, cpu, top_processes or all.
std::wstring Describe(const std::wstring& what);

// The PC itself: processor model and threads, each graphics card with its own memory, total RAM, Windows edition,
// version and build, maker and model. Registry and DXGI only.
struct Hardware {
    std::wstring cpu;
    int threads = 0;
    std::vector<std::pair<std::wstring, unsigned long long>> gpus;   // name, dedicated video memory in bytes
    double ramGb = 0;
    std::wstring windows;      // "Windows 11 Home Single Language 25H2 (build 26300.1234)"
    std::wstring maker, model;
};
Hardware GetHardware();
std::wstring FormatHardware(const Hardware& h);
// "Windows 11 Home" from the registry's ProductName, which still says "Windows 10" on Windows 11 (build 22000 and up)
std::wstring WindowsName(const std::wstring& productName, int build);

// Formatting, exposed for tests.
std::wstring FormatBattery(const Battery& b);
std::wstring FormatDisks(const std::vector<Disk>& disks);
std::wstring FormatTop(const std::vector<ProcessUse>& top);

} // namespace Wincast::Engine::SystemInfo
