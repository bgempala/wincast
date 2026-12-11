#pragma once

// Background mode, stage 3 (unification plan 4.3; shortened in 0.9.4): the screen is the user's. Steps that truly need
// it (real keys, Enter, the mouse) borrow it per group: consecutive steps of one answer that act inside the app wait
// once for the user to pause, check the app is in front before each step, act, and give the screen back right after the
// group: the user's window comes to the front again with its keyboard focus, and the pointer goes back where it was.
// Between groups (and during the model's rounds) the screen stays the user's.
//
// Touching a key or the mouse while Wincast has the screen hands it back to them: the next step waits for the next
// pause, and nothing is put back (they're already where they want to be). Wincast's keyboard hook tells the user's own
// key presses apart from the keys Wincast sends; while a group runs, a key the user presses is kept from the app Wincast
// borrowed (it would land there, not in their window) and ends the group.

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::ScreenBorrow {

// How long the user has to be still before Wincast takes the screen. Short, because it is now held only for one group of
// steps (well under a second to a few seconds) and given straight back: gaps inside a burst of typing are mostly under
// half a second, and a pause of more than a second marks the end of one (the keystroke-level model allows 1.35 s for
// "thinking what to do next"). The old 3 s was chosen for holding the screen for a whole task.
constexpr DWORD kPauseMs = 1200;
// A wait shorter than this isn't shown on the task card (it would only flash)
constexpr DWORD kQuietCardMs = 400;
// The hook keeps the user's keys from the borrowed app only while the step thread is plainly alive (it beats after
// every step): a stuck hold can never eat their typing for longer than this
constexpr ULONGLONG kHeartbeatMs = 4000;

// ---- Pure (unit tested) ----
// How far along the wait is: 0 (just typed) .. 1 (still for long enough)
float WaitProgress(DWORD idleMs);
// Input since `mark` (a GetLastInputInfo tick): any change counts (the tick wraps after 49 days)
inline bool InputSince(DWORD mark, DWORD now) { return now != mark; }
// After step i of an answer (tool names), whether the screen stays Wincast's for the next step: only when that step also
// acts inside the app, so a group of key, typing and mouse steps waits once instead of once per step
bool KeepForNext(const std::vector<std::wstring>& steps, size_t i);
bool ActsInApp(const std::wstring& tool);
// Whether the hook should keep a key from the borrowed app: a key going down while a fresh hold runs (key-ups always
// pass, so no key is ever left held down)
bool ShouldSwallow(bool keyDown, ULONGLONG heartbeat, ULONGLONG now);

// ---- The user's input (keys, clicks, mouse moves; a controller's too) ----
DWORD LastInputTick();
DWORD IdleMs();
// The user's own key presses, as Wincast's keyboard hook sees them (0 until the first; stays 0 without the hook)
DWORD LastUserKeyTick();
// From the keyboard hook, for every key that isn't Wincast's own: true = keep it from the app (a group is running)
bool OnUserKey(bool keyDown);

// One task's hold on the screen, shared by the step thread and the UI (the task card)
struct Gate {
    std::atomic<bool> goNow{false};        // the card's Go now: don't wait for the pause
    std::atomic<bool> waiting{false};      // a step is waiting for the pause (the card says so)
    std::atomic<bool> taken{false};        // Wincast has the screen (during a group of steps)
    std::atomic<int> stepThreads{0};       // step threads of this task still running
    std::atomic<bool> stopped{false};      // the task is over or stopped: the step thread gives the screen back as it ends
    // The input ticks when Wincast last acted (took the screen, ended a step, gave it back, or the user answered it):
    // nothing since = the user hasn't touched anything. 0 = not known (the next group waits for a pause)
    std::atomic<DWORD> inputMark{0};
    std::atomic<DWORD> keyMark{0};         // LastUserKeyTick at that moment
    mutable std::mutex m;
    std::wstring app;                      // the app it needs the screen for (the card names it)
    HWND userWindow = nullptr;             // the window the user was in when the screen was taken (step thread)
    HWND userFocus = nullptr;              // the control with their keyboard focus in it (classic windows)
    POINT cursor{};
    POINT cursorAfter{};                   // where Wincast's last step left the pointer (moved since = the user's mouse)
    std::atomic<HWND> workRoot{nullptr};   // the app window the steps act in (the step thread keeps it current)

    std::wstring App() const { std::lock_guard<std::mutex> lock(m); return app; }
    // Nothing from the user since Wincast last acted: no key of theirs, and no input at all
    bool Quiet() const { return inputMark != 0 && !InputSince(inputMark, LastInputTick()) && LastUserKeyTick() == keyMark; }
    // Wincast has the screen and the user hasn't touched anything since its last step
    bool Held() const { return taken && Quiet(); }
};

enum class Phase { Waiting, Taken, Gave };

// Before a step that needs the screen (step thread). Held already: true at once. The user hasn't touched anything since
// Wincast last acted: taken at once. Otherwise it waits for them to be still for kPauseMs (or for Go now), notes the window
// they're in, its focus and the pointer, and takes the screen. `notify` tells the UI: Waiting when the wait is long enough
// to show, Taken once it goes (the card must be out of the way before this returns), Gave when it stopped waiting without
// taking it. False: `cancel` was set.
bool Acquire(Gate& gate, const std::wstring& app, const std::atomic<bool>* cancel, const std::function<void(Phase)>& notify);
// After each step (step thread): the input until now was Wincast's own, unless the user pressed a key during the step
void StepEnded(Gate& gate);
// The group is over (or the task, or it was stopped) and no step runs: the user's window to the front again with its
// focus, and the pointer where it was, unless they've touched a key or the mouse since Wincast's last step. Any thread.
void Release(Gate& gate);
// The user's last input was their answer to Wincast (sending the request, approving a step): not a sign they're busy.
// Kept for the next gate too (a task's first gate is made after the model's first round)
void MarkQuiet(Gate* gate = nullptr);

} // namespace Wincast::Engine::ScreenBorrow
