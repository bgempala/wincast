#pragma once

// Whether Wincast is controlling the PC with the controller right now: a pure state machine (unit-tested).
//   Off -> (controller connects) -> Prompting (the card asks) -> Active or Passive
//   Passive <-> Active with the wake combo (hold View + Menu); Active -> SteppedAside while a game is in front
// Every change that stops control asks for everything held to be let go.

#include <cstdint>
#include <string>

namespace Wincast::Engine::Pad {

enum class Mode { Ask, On, Off };        // config "controller_mode": "ask" (default), "on", "off"
Mode ModeFromId(const std::wstring& id);
const wchar_t* ModeId(Mode mode);

enum class State { Off, Prompting, Passive, Active, SteppedAside };
enum class Answer { Yes, Always, NotNow };

struct Effects {
    bool showCard = false;
    bool hideCard = false;
    bool releaseAll = false;   // let go of every key / mouse button Wincast pressed
    bool saveAlways = false;   // "Always": set controller_mode to "on"
    bool rumble = false;       // a short buzz: control changed
    std::wstring toast;        // a short message near the bottom of the screen
};

class Session {
public:
    static constexpr uint64_t kCardTimeoutMs = 12000;

    Effects Connect(Mode mode, bool gameInFront, uint64_t nowMs);
    Effects Disconnect();
    Effects AnswerCard(Answer answer);
    Effects Wake();                                   // the wake combo: take control, or hand it back
    Effects Tick(uint64_t nowMs);                     // the card counts as "Not now" after 12 s
    Effects GameInFront(bool game, const std::wstring& name, uint64_t nowMs);
    Effects Locked(bool locked);
    Effects SetMode(Mode mode);

    State Current() const { return m_state; }
    bool Controlling() const { return m_state == State::Active && !m_locked; }
    bool Connected() const { return m_connected; }
    bool CardVisible() const { return m_state == State::Prompting && !m_locked; }

private:
    State m_state = State::Off;
    Mode m_mode = Mode::Ask;
    bool m_connected = false;
    bool m_locked = false;
    bool m_game = false;
    bool m_override = false;        // the wake combo took control over a game: until that game leaves
    bool m_promptPending = false;   // a game was in front when the controller connected: ask once it leaves
    uint64_t m_cardSince = 0;
};

} // namespace Wincast::Engine::Pad
