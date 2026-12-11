#include "engine/ScreenBorrow.h"
#include "engine/Automation.h"
#include <algorithm>

namespace Wincast::Engine::ScreenBorrow {

float WaitProgress(DWORD idleMs) { return std::clamp(static_cast<float>(idleMs) / static_cast<float>(kPauseMs), 0.0f, 1.0f); }

bool ActsInApp(const std::wstring& t) {
    // The steps that press real keys or use the mouse in the app (the ones that may need the screen; AiTools' kActsInApp)
    return t == L"type_text" || t == L"press_keys" || t == L"click_control" || t == L"click_at" || t == L"click_text" || t == L"scroll" ||
           t == L"drag";
}

bool KeepForNext(const std::vector<std::wstring>& steps, size_t i) { return i + 1 < steps.size() && ActsInApp(steps[i + 1]); }

bool ShouldSwallow(bool keyDown, ULONGLONG heartbeat, ULONGLONG now) { return keyDown && heartbeat != 0 && now - heartbeat <= kHeartbeatMs; }

DWORD LastInputTick() {
    LASTINPUTINFO li = { sizeof(li) };
    return GetLastInputInfo(&li) ? li.dwTime : 0;
}

DWORD IdleMs() {
    LASTINPUTINFO li = { sizeof(li) };
    if (!GetLastInputInfo(&li)) return kPauseMs;   // can't tell: don't hold the task up
    return GetTickCount() - li.dwTime;
}

namespace {
std::atomic<DWORD> g_userKey{0};          // the tick of the user's last own key (down or up)
std::atomic<ULONGLONG> g_holdBeat{0};     // a group holds the screen: the step thread's last beat (0 = no hold)
std::atomic<int> g_swallowed{0};          // keys kept from the borrowed app during this hold
// The last moment the input was known not to be the user being busy (their answer to Wincast, or Wincast's own last
// action), for a gate that hasn't acted yet: each round of steps gets a fresh gate
std::atomic<DWORD> g_quietMark{0};
std::atomic<DWORD> g_quietKeyMark{0};

bool OwnWindow(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid == GetCurrentProcessId();
}

void Mark(Gate& g) {
    g.inputMark = LastInputTick();
    g.keyMark = LastUserKeyTick();
    g_quietMark = g.inputMark.load();
    g_quietKeyMark = g.keyMark.load();
}

// Nothing from the user since the gate's mark, or (a fresh gate) since Wincast or the user's answer last marked it
bool QuietNow(const Gate& g) {
    if (g.Quiet()) return true;
    if (g.inputMark != 0) return false;
    const DWORD mark = g_quietMark;
    return mark != 0 && !InputSince(mark, LastInputTick()) && LastUserKeyTick() == g_quietKeyMark;
}

// Where the user is when the screen is taken: what Release gives back. Wincast's own window isn't given back that way
// (it shows itself when the user opens it)
void NoteUser(Gate& g) {
    HWND fg = GetForegroundWindow();
    HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
    g.userWindow = root && !OwnWindow(root) ? root : nullptr;
    g.userFocus = nullptr;
    if (g.userWindow) {
        GUITHREADINFO gi = { sizeof(gi) };
        if (GetGUIThreadInfo(GetWindowThreadProcessId(g.userWindow, nullptr), &gi) && gi.hwndFocus && IsChild(g.userWindow, gi.hwndFocus))
            g.userFocus = gi.hwndFocus;
    }
    GetCursorPos(&g.cursor);
}

// The keyboard focus back in the box the user was typing in (a classic window keeps its caret in the box; a reactivated
// window doesn't always put the focus back by itself). Not for a window that doesn't answer: attaching to it could hang.
void RestoreFocus(HWND user, HWND focus) {
    if (!focus || !IsWindow(focus) || !IsChild(user, focus) || IsHungAppWindow(user)) return;
    const DWORD thread = GetWindowThreadProcessId(user, nullptr);
    GUITHREADINFO gi = { sizeof(gi) };
    if (!GetGUIThreadInfo(thread, &gi) || gi.hwndFocus == focus) return;
    const DWORD self = GetCurrentThreadId();
    if (thread == self || !AttachThreadInput(self, thread, TRUE)) return;
    SetFocus(focus);
    AttachThreadInput(self, thread, FALSE);
}
} // namespace

DWORD LastUserKeyTick() { return g_userKey; }

bool OnUserKey(bool keyDown) {
    g_userKey = GetTickCount();
    if (!ShouldSwallow(keyDown, g_holdBeat, GetTickCount64())) return false;
    ++g_swallowed;   // it would land in the app Wincast borrowed, not in the user's window
    return true;
}

void MarkQuiet(Gate* g) {
    g_quietMark = LastInputTick();
    g_quietKeyMark = LastUserKeyTick();
    if (g && !g->taken) Mark(*g);
}

bool Acquire(Gate& g, const std::wstring& app, const std::atomic<bool>* cancel, const std::function<void(Phase)>& notify) {
    if (g.Held()) {   // still Wincast's: the user hasn't touched anything since its last step
        g_holdBeat = GetTickCount64();
        return true;
    }
    {
        std::lock_guard<std::mutex> lock(g.m);
        g.app = app;
    }
    g.goNow = false;
    // Untouched since Wincast last acted (or since the user's answer): no reason to wait
    const bool quiet = QuietNow(g);
    bool shown = false;
    while (!quiet && IdleMs() < kPauseMs && !g.goNow) {
        if (cancel && *cancel) break;
        // The user is busy: the card says Wincast is waiting for them (not for a wait too short to read)
        if (!shown && kPauseMs - std::min<DWORD>(IdleMs(), kPauseMs) >= kQuietCardMs) {
            shown = true;
            g.waiting = true;
            if (notify) notify(Phase::Waiting);
        }
        Sleep(50);
    }
    if (cancel && *cancel) {
        g.waiting = false;
        if (shown && notify) notify(Phase::Gave);
        return false;
    }
    // Where the user is: noted when the group starts, and again when they took over during it and went somewhere else
    // (still in the app Wincast uses, they only pressed keys: the window they came from is still theirs)
    HWND fg = GetForegroundWindow();
    HWND fgRoot = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
    if (!g.taken || !(fgRoot == g.workRoot || (fgRoot && OwnWindow(fgRoot)))) NoteUser(g);
    GetCursorPos(&g.cursorAfter);
    Mark(g);   // a click on the card's Go now isn't the user taking over
    g_swallowed = 0;
    g.taken = true;
    g_holdBeat = GetTickCount64();
    g.waiting = false;
    if (notify) notify(Phase::Taken);
    return true;
}

void StepEnded(Gate& g) {
    if (!g.taken) return;
    // A key of the user's during the step: the screen is theirs again (the next step waits for a pause)
    if (LastUserKeyTick() == g.keyMark) g.inputMark = LastInputTick();
    g_holdBeat = GetTickCount64();
    GetCursorPos(&g.cursorAfter);
}

void Release(Gate& g) {
    const bool untouched = g.Quiet();
    if (!g.taken.exchange(false)) return;
    g_holdBeat = 0;   // the user's keys go where they press them again
    HWND user = g.userWindow;
    HWND focus = g.userFocus;
    g.userWindow = g.userFocus = nullptr;
    // Their window comes back unless they went somewhere themselves: they touched nothing, or only pressed keys (kept from
    // the app above) without moving the mouse, and the app Wincast used (or Wincast) is still in front. Leaving them in the
    // app Wincast used would send their next keys into it.
    POINT now{};
    GetCursorPos(&now);
    const bool mouseStill = now.x == g.cursorAfter.x && now.y == g.cursorAfter.y;
    if (user && IsWindow(user) && IsWindowVisible(user) && (untouched || mouseStill)) {
        HWND fg = GetForegroundWindow();
        HWND fgRoot = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
        if (fgRoot != user && (untouched || !fgRoot || fgRoot == g.workRoot || OwnWindow(fgRoot))) {
            Automation::BringToForeground(user);
            RestoreFocus(user, focus);
        } else if (fgRoot == user && untouched) {
            RestoreFocus(user, focus);
        }
    }
    if (untouched && (now.x != g.cursor.x || now.y != g.cursor.y)) SetCursorPos(g.cursor.x, g.cursor.y);
    g_swallowed = 0;
    // Bringing their window back is Wincast's input, not theirs. After input of theirs the marks stay as they were, so the
    // next step waits for a real pause (they may be in the middle of typing)
    if (untouched) Mark(g);
}

} // namespace Wincast::Engine::ScreenBorrow
