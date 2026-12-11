#include "engine/ActionRunner.h"
#include "engine/Actions.h"
#include "engine/Automation.h"
#include "engine/PadEngine.h"
#include "engine/PadMacros.h"
#include "utils/Log.h"
#include "Config.h"
#include <atomic>
#include <thread>

namespace Wincast::Engine::ActionRunner {

namespace {
std::atomic<bool> g_macroRunning{ false };

bool ModifiersDown() {
    for (int vk : { VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN })
        if (GetAsyncKeyState(vk) & 0x8000) return true;
    return false;
}
} // namespace

void PostToMainWindow(const std::wstring& id) {
    PadEngine::UiEvent press;
    press.kind = PadEngine::UiEvent::Kind::Wincast;
    press.action = id;
    press.value = 1;
    PadEngine::PostUiEvent(std::move(press));
    PadEngine::UiEvent release;
    release.kind = PadEngine::UiEvent::Kind::Wincast;
    release.action = id;
    release.value = 0;
    PadEngine::PostUiEvent(std::move(release));
}

bool MacroRunning() { return g_macroRunning.load(); }

bool StartMacro(const Pad::Macros::Macro& macro, std::function<bool()> cancelled) {
    if (g_macroRunning.exchange(true)) return false;   // one macro at a time, whatever started it
    std::thread([macro, cancelled = std::move(cancelled)]() {
        Pad::Macros::Runner r;
        r.keys = [](const std::wstring& chord) { Actions::KeyChord(Actions::ParseChord(chord)); };
        r.type = [](const std::wstring& text) { std::wstring err; Automation::TypeText(text, err); };
        r.action = [](const std::wstring& a) { if (a.rfind(L"macro:", 0) != 0) RunOnce(a); };   // never a macro inside a macro
        r.cancelled = cancelled ? cancelled : std::function<bool()>([]() { return false; });
        Pad::Macros::Run(macro, r);
        g_macroRunning = false;
    }).detach();
    return true;
}

bool RunOnce(const std::wstring& id) {
    if (id.empty()) return false;
    if (Actions::IsWincastAction(id)) {
        if (!Actions::IsKnown(id)) return false;
        PostToMainWindow(id);
        return true;
    }
    if (id.rfind(L"macro:", 0) == 0) {
        const auto macros = Pad::Macros::Parse(ConfigManager::Instance().GetConfig().controllerMacrosJson);
        const Pad::Macros::Macro* found = Pad::Macros::Find(macros, id.substr(6));
        return found && StartMacro(*found, nullptr);
    }
    if (id == L"alt_tab_next" || id == L"alt_tab_prev") {
        Actions::KeyChord({ VK_MENU, VK_TAB });   // a tap: back to the window used before
        return true;
    }
    const Actions::Action* a = Actions::Find(id);
    if (a && a->kind == Actions::Kind::Held) {
        Actions::Perform(id, true);
        Actions::Perform(id, false);
        return true;
    }
    return Actions::Perform(id, true);
}

void RunAfterKeysUp(const std::wstring& id) {
    if (id.empty()) return;
    std::thread([id]() {
        const ULONGLONG until = GetTickCount64() + 2000;
        while (ModifiersDown()) {
            if (GetTickCount64() > until) { Log::Info("actions", L"shortcut keys still held: not running " + id); return; }
            Sleep(15);
        }
        if (!RunOnce(id)) Log::Info("actions", L"nothing ran for " + id);
    }).detach();
}

} // namespace Wincast::Engine::ActionRunner
