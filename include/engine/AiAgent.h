#pragma once

#include "engine/AiActions.h"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace Wincast::Engine::Ai {

// Carries out the steps the model asked for on a worker thread: launching and focusing apps, waiting
// for them, reading their controls, clicking and typing. Callbacks are invoked on that worker thread.
class AgentRunner {
public:
    struct Callbacks {
        // After every executed step
        std::function<void(const Action&, const ActionResult&)> onStep;
        // An inspect_app step finished: the model should now be shown what is on screen
        std::function<void(const std::wstring& controls, const std::wstring& appTitle)> onObservation;
        // The next step controls another app and the user hasn't agreed yet; these steps are still pending
        std::function<void(std::vector<Action> pending)> onNeedConfirm;
        // Every step ran
        std::function<void()> onFinished;
    };

    static AgentRunner& Instance();

    // askBeforeAutomation: stop at the first click/type/key step and hand the rest to onNeedConfirm.
    void Start(std::vector<Action> steps, bool askBeforeAutomation, Callbacks callbacks);
    void Cancel();
    bool IsRunning() const { return m_running; }

private:
    AgentRunner() = default;

    std::mutex m_mutex;
    std::shared_ptr<std::atomic<bool>> m_cancel;
    Automation::Target m_target;     // app window the current task is working in
    std::atomic<bool> m_running{false};
};

} // namespace Wincast::Engine::Ai
