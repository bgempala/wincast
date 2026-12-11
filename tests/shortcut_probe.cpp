// Shortcut probe: runs Wincast's real shortcut readers and reports what each one finds, how long it takes, and whether
// every shortcut can be pressed. Read-only: it never focuses, clicks or types in any window.
//
//   wincast_shortcut_probe --builtin            every built-in list: counts, keys that don't parse or aren't written
//                                               the one way, clashes in the same context, destructive keys
//   wincast_shortcut_probe --windows [out.tsv]  every open app window: settings file + built-in, menus, UI Automation
//                                               harvest (timed), and what AppKnowledge puts together (nothing saved)
#include "engine/AppKnowledge.h"
#include "engine/AppShortcuts.h"
#include "engine/Automation.h"
#include "engine/Actions.h"
#include "hotkey/HotkeyRules.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace Wincast;
using namespace Wincast::Engine;

namespace {

double Ms(LARGE_INTEGER a, LARGE_INTEGER b) {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}
LARGE_INTEGER Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t; }

void Out(const std::wstring& s) {
    const std::string u = Util::ToUtf8(s);
    fwrite(u.data(), 1, u.size(), stdout);
}

// Both parsers that press keys: the AI's press_keys / keyboard hotkeys (Hotkey::ParseChord, one chord) and the
// controller's keys: actions (Actions::ParseChord)
struct Parse { bool hotkey = false, actions = false; };
Parse CanPress(const std::wstring& keys) {
    Parse p;
    UINT mods = 0, vk = 0;
    p.hotkey = Hotkey::ParseChord(keys, mods, vk);
    p.actions = !Actions::ParseChord(keys).empty();
    return p;
}

int Builtin() {
    int total = 0, bad = 0, clashes = 0, destructive = 0;
    // entries the tables write in a way Wincast can't read are dropped from the lists: report them first
    for (const auto& b : AppShortcuts::UnreadableBuiltIns()) { ++bad; Out(L"  UNREADABLE   " + b + L"\n"); }
    for (const auto& app : AppShortcuts::KnownApps()) {
        const std::wstring exe = app.exes.empty() ? std::wstring() : app.exes.front();
        const auto list = AppShortcuts::BuiltIn(exe);
        std::map<std::wstring, std::vector<const AppShortcuts::Shortcut*>> byKeys;
        int appBad = 0;
        for (const auto& s : list) {
            ++total;
            const Parse p = CanPress(s.keys);
            if (!p.hotkey || !p.actions || AppShortcuts::CanonicalChord(s.keys) != s.keys) {
                ++bad; ++appBad;
                Out(L"  CAN'T PRESS  " + app.title + L": " + s.name + L" = " + s.keys + L"  (press_keys " + (p.hotkey ? L"ok" : L"NO") +
                    L", controller " + (p.actions ? L"ok" : L"NO") + L", written as " + AppShortcuts::CanonicalChord(s.keys) + L")\n");
            }
            if (Actions::IsDestructive(L"keys:" + s.keys)) { ++destructive; Out(L"  DESTRUCTIVE  " + app.title + L": " + s.name + L" = " + s.keys + L"\n"); }
            byKeys[s.keys].push_back(&s);
        }
        for (const auto& [keys, list2] : byKeys) {
            // the same key twice is fine on different pages or modes ("Inspector" and "Timeline")
            for (size_t i = 0; i < list2.size(); ++i)
                for (size_t j = i + 1; j < list2.size(); ++j) {
                    const auto& a = list2[i]->context;
                    const auto& b = list2[j]->context;
                    if (!a.empty() && !b.empty() && a != b) continue;
                    ++clashes;
                    Out(L"  SAME KEYS    " + app.title + L": " + keys + L" -> " + list2[i]->name + L" / " + list2[j]->name + L"\n");
                }
        }
        wchar_t line[256];
        swprintf_s(line, L"%-24s %3zu shortcuts, %d can't be pressed\n", app.title.c_str(), list.size(), appBad);
        Out(line);
    }
    wchar_t sum[200];
    swprintf_s(sum, L"\nTOTAL %d built-in shortcuts in %zu apps; %d can't be pressed; %d same-key pairs; %d destructive\n", total,
               AppShortcuts::KnownApps().size(), bad, clashes, destructive);
    Out(sum);
    return bad == 0 && clashes == 0 && destructive == 0 ? 0 : 1;
}

int Windows(const std::wstring& tsvPath) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wofstream tsv;
    if (!tsvPath.empty()) {
        tsv.open(tsvPath);
        tsv << L"app\tsource\tgroup\tname\tkeys\tpress_keys\tcontroller\n";
    }
    std::set<std::wstring> seen;
    Out(L"app                      settings+built-in   menus raw/kept (ms)   UIA raw/kept (ms)      together   window\n");
    for (const auto& w : Automation::ListWindows()) {
        if (w.app.empty() || !seen.insert(w.app).second) continue;   // one window per program
        std::wstring source;
        bool fromSettings = false;
        auto t0 = Now();
        const auto known = AppShortcuts::ForApp(w.app, &source, &fromSettings);
        auto t1 = Now();
        const auto menuRaw = Automation::MenuShortcuts(w.hwnd);
        const auto menus = AppKnowledge::FromMenus(menuRaw);
        auto t2 = Now();
        const auto raw = Automation::HarvestShortcuts(w.hwnd, 4000);
        const auto window = AppKnowledge::FromHarvest(raw);
        auto t3 = Now();
        const auto all = AppKnowledge::Combine(w.app, known, fromSettings, source, menus, window);

        wchar_t line[512];
        std::wstring title = w.title.substr(0, 40);
        swprintf_s(line, L"%-24s %4zu (%5.1f ms)   %4zu/%-4zu (%6.1f)    %5zu/%-4zu (%7.1f)   %5zu      %s\n", w.app.c_str(), known.size(),
                   Ms(t0, t1), menuRaw.size(), menus.size(), Ms(t1, t2), raw.size(), window.size(), Ms(t2, t3), all.shortcuts.size(), title.c_str());
        Out(line);
        if (!all.source.empty()) Out(L"                         from " + all.source + L"\n");
        if (tsv.is_open()) {
            auto row = [&](const wchar_t* src, const std::wstring& group, const std::wstring& name, const std::wstring& keys) {
                const Parse p = CanPress(keys);
                std::wstring n = name, g = group;
                for (auto* x : { &n, &g }) for (auto& c : *x) if (c == L'\t' || c == L'\n' || c == L'\r') c = L' ';
                tsv << w.app << L'\t' << src << L'\t' << g << L'\t' << n << L'\t' << keys << L'\t' << (p.hotkey ? L"ok" : L"NO") << L'\t'
                    << (p.actions ? L"ok" : L"NO") << L'\n';
            };
            for (const auto& x : known) row(L"settings/built-in", x.group, x.name, x.keys);
            for (const auto& m : menuRaw) row(L"menu-raw", m.group, m.name, m.accel);
            for (const auto& k : raw) row(k.fromAccelerator ? L"uia-accelerator" : L"uia-label", L"", k.name, k.text);
            for (const auto& x : all.shortcuts) row(L"together", x.group, x.name, x.keys);
        }
    }
    CoUninitialize();
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring mode = argc > 1 ? argv[1] : L"--builtin";
    if (mode == L"--builtin") return Builtin();
    if (mode == L"--windows") return Windows(argc > 2 ? argv[2] : L"");
    if (mode == L"--qt" && argc > 2) {   // Qt key codes (one hex per line, "id<TAB>0x...") -> Wincast's chord, "" = dropped
        std::wifstream f(argv[2]);
        std::wstring line;
        while (std::getline(f, line)) {
            const size_t tab = line.find(L'\t');
            const uint32_t code = static_cast<uint32_t>(wcstoul(line.substr(tab + 1).c_str(), nullptr, 16));
            Out(line + L"\t" + AppShortcuts::QtKeyToChord(code) + L"\n");
        }
        return 0;
    }
    if (mode == L"--resolve" && argc > 2) {   // the Resolve parser alone, on a preset file
        std::ifstream f(argv[2], std::ios::binary);
        const std::string xml((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const auto list = AppShortcuts::ParseResolvePreset(xml);
        Out(L"parsed " + std::to_wstring(list.size()) + L" shortcuts\n");
        for (const auto& s : list) Out(s.group + L"\t" + s.name + L"\t" + s.keys + L"\n");
        return 0;
    }
    Out(L"usage: wincast_shortcut_probe --builtin | --windows [out.tsv]\n");
    return 2;
}
