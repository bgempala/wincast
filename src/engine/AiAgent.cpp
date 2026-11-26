#include "engine/AiAgent.h"
#include <algorithm>
#include <thread>
#include <objbase.h>

namespace Wincast::Engine::Ai {

AgentRunner& AgentRunner::Instance() {
    // Intentionally leaked: the worker may still be running while the process exits.
    static AgentRunner* s_instance = new AgentRunner();
    return *s_instance;
}

void AgentRunner::Cancel() {
    std::lock_guard lock(m_mutex);
    if (m_cancel) *m_cancel = true;
    m_running = false;
}

void AgentRunner::Start(std::vector<Action> steps, bool askBeforeAutomation, Callbacks cb) {
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    ExecContext ctx;
    {
        std::lock_guard lock(m_mutex);
        if (m_cancel) *m_cancel = true;
        m_cancel = cancel;
        ctx.target = m_target;
        m_running = true;
    }

    std::thread([this, steps = std::move(steps), askBeforeAutomation, cb = std::move(cb), cancel, ctx]() mutable {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // ShellExecute (launching apps) expects an STA
        auto saveTarget = [&] {
            std::lock_guard lock(m_mutex);
            if (m_cancel == cancel) m_target = ctx.target;
        };
        auto finish = [&] {
            std::lock_guard lock(m_mutex);
            if (m_cancel == cancel) m_running = false;
        };

        // "Open X" followed by work inside X (or on X's window) really means "bring X to the front and wait for it":
        // starting an app and immediately typing or snapping would otherwise race the app's window, and the snap
        // would move whatever window was in front before ("open notepad and snap it left" moved the wrong window).
        const bool workInsideApp = std::any_of(steps.begin(), steps.end(), [](const Action& a) {
            return IsAutomation(a) || IsObservation(a) || a.type == L"snap_window";
        });
        if (workInsideApp) {
            for (auto& s : steps) {
                if (s.type == L"open_app") s.type = L"focus_app";
            }
        }

        for (size_t i = 0; i < steps.size(); ++i) {
            if (*cancel) return;
            const Action& action = steps[i];

            if (askBeforeAutomation && IsAutomation(action)) {
                saveTarget();
                finish();
                if (cb.onNeedConfirm) cb.onNeedConfirm(std::vector<Action>(steps.begin() + static_cast<std::ptrdiff_t>(i), steps.end()));
                return;
            }

            if (IsObservation(action)) {
                if (!ctx.target.hwnd || !IsWindow(ctx.target.hwnd)) Automation::CurrentForeignWindow(ctx.target);
                int count = 0;
                std::wstring controls = ctx.target.hwnd ? Automation::InspectControls(ctx.target.hwnd, 70, &count) : std::wstring();
                if (*cancel) return;

                ActionResult result;
                result.ok = !controls.empty();
                result.message = result.ok ? L"Looked at " + (ctx.target.title.empty() ? std::wstring(L"the app") : ctx.target.title) +
                                             L" (" + std::to_wstring(count) + L" controls)"
                                           : L"Couldn't read the app's controls";
                if (cb.onStep) cb.onStep(action, result);
                saveTarget();
                finish();
                if (cb.onObservation) cb.onObservation(controls, ctx.target.title);
                return;
            }

            ActionResult result = Execute(action, ctx);
            if (*cancel) return;
            if (cb.onStep) cb.onStep(action, result);
            // Nothing sensible can follow: the app isn't there, or the control it needs never appeared
            if (!result.ok && (action.type == L"focus_app" || action.type == L"open_app" || action.type == L"wait_for")) break;
            Sleep(200);
        }

        saveTarget();
        finish();
        if (!*cancel && cb.onFinished) cb.onFinished();
    }).detach();
}

} // namespace Wincast::Engine::Ai
