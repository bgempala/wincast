#include "engine/ActionRunner.h"
#include "engine/Actions.h"
#include "engine/Automation.h"
#include "engine/PadEngine.h"
#include "engine/PadMacros.h"
#include "Config.h"
#include <atomic>
#include <thread>

namespace Wincast::Engine::ActionRunner {

namespace {
std::atomic<bool> g_macroRunning{ false };

void PostWincast(const std::wstring& id) {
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
} // namespace

bool RunOnce(const std::wstring& id) {
    if (id.empty()) return false;
    if (Actions::IsWincastAction(id)) {
        PostWincast(id);
        return true;
    }
    if (id.rfind(L"macro:", 0) == 0) {
        const auto macros = Pad::Macros::Parse(ConfigManager::Instance().GetConfig().controllerMacrosJson);
        const Pad::Macros::Macro* found = Pad::Macros::Find(macros, id.substr(6));
        if (!found || g_macroRunning.exchange(true)) return false;
        std::thread([macro = *found]() {
            Pad::Macros::Runner r;
            r.keys = [](const std::wstring& chord) { Actions::KeyChord(Actions::ParseChord(chord)); };
            r.type = [](const std::wstring& text) { std::wstring err; Automation::TypeText(text, err); };
            r.action = [](const std::wstring& a) {
                if (Actions::IsWincastAction(a)) { PostWincast(a); return; }
                const Actions::Action* act = Actions::Find(a);
                Actions::Perform(a, true);
                if (act && act->kind == Actions::Kind::Held) Actions::Perform(a, false);
            };
            r.cancelled = []() { return false; };
            Pad::Macros::Run(macro, r);
            g_macroRunning = false;
        }).detach();
        return true;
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

} // namespace Wincast::Engine::ActionRunner
