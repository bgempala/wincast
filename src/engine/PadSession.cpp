#include "engine/PadSession.h"

namespace Wincast::Engine::Pad {

Mode ModeFromId(const std::wstring& id) {
    if (id == L"on") return Mode::On;
    if (id == L"off") return Mode::Off;
    return Mode::Ask;
}

const wchar_t* ModeId(Mode mode) {
    return mode == Mode::On ? L"on" : mode == Mode::Off ? L"off" : L"ask";
}

Effects Session::Connect(Mode mode, bool gameInFront, uint64_t nowMs) {
    Effects e;
    m_mode = mode;
    m_connected = true;
    m_game = gameInFront;
    m_override = false;
    m_promptPending = false;
    if (mode == Mode::Off) { m_state = State::Off; return e; }
    if (mode == Mode::On) {
        if (gameInFront) { m_state = State::SteppedAside; return e; }
        m_state = State::Active;
        e.toast = L"Controller on · hold View + Menu to hand it back";
        e.rumble = true;
        return e;
    }
    if (gameInFront) { m_state = State::Passive; m_promptPending = true; return e; }
    m_state = State::Prompting;
    m_cardSince = nowMs;
    e.showCard = !m_locked;
    return e;
}

Effects Session::Disconnect() {
    Effects e;
    if (m_state == State::Prompting) e.hideCard = true;
    if (m_state == State::Active) e.toast = L"Controller disconnected";
    e.releaseAll = true;
    m_state = State::Off;
    m_connected = false;
    m_override = m_promptPending = false;
    return e;
}

Effects Session::AnswerCard(Answer answer) {
    Effects e;
    if (m_state != State::Prompting) return e;
    e.hideCard = true;
    if (answer == Answer::NotNow) {
        m_state = State::Passive;
        e.toast = L"Hold View + Menu any time to use the controller";
        return e;
    }
    if (answer == Answer::Always) {
        e.saveAlways = true;
        m_mode = Mode::On;
    }
    m_state = m_game ? State::SteppedAside : State::Active;
    e.rumble = true;
    e.toast = L"Controller on · hold View + Menu to hand it back";
    return e;
}

Effects Session::Wake() {
    Effects e;
    if (!m_connected || m_locked) return e;
    switch (m_state) {
        case State::Prompting:
            return AnswerCard(Answer::Yes);
        case State::Passive:
        case State::Off:
            m_state = State::Active;
            if (m_game) m_override = true;
            m_promptPending = false;
            e.rumble = true;
            e.toast = L"Controller on";
            break;
        case State::SteppedAside:
            m_state = State::Active;
            m_override = true;
            e.rumble = true;
            e.toast = L"Controller on over this app";
            break;
        case State::Active:
            m_state = State::Passive;
            e.releaseAll = true;
            e.rumble = true;
            e.toast = L"Controller off · hold View + Menu to take it back";
            break;
    }
    return e;
}

Effects Session::Tick(uint64_t nowMs) {
    if (m_state == State::Prompting && !m_locked && nowMs - m_cardSince >= kCardTimeoutMs) return AnswerCard(Answer::NotNow);
    return {};
}

Effects Session::GameInFront(bool game, const std::wstring& name, uint64_t nowMs) {
    Effects e;
    if (game == m_game) return e;
    m_game = game;
    if (!game) {
        m_override = false;
        if (m_state == State::SteppedAside) m_state = State::Active;
        else if (m_state == State::Passive && m_promptPending && m_mode == Mode::Ask) {
            m_promptPending = false;
            m_state = State::Prompting;
            m_cardSince = nowMs;
            e.showCard = !m_locked;
        }
        return e;
    }
    if (m_state == State::Prompting) {
        // never over a game: ask again once it leaves
        e.hideCard = true;
        m_state = State::Passive;
        m_promptPending = true;
    } else if (m_state == State::Active && !m_override) {
        m_state = State::SteppedAside;
        e.releaseAll = true;
        e.toast = name.empty() ? L"Stepped aside for the game" : L"Stepped aside for " + name;
    }
    return e;
}

Effects Session::Locked(bool locked) {
    Effects e;
    if (locked == m_locked) return e;
    m_locked = locked;
    if (locked) {
        e.releaseAll = true;
        if (m_state == State::Prompting) e.hideCard = true;
    } else if (m_state == State::Prompting) {
        e.showCard = true;
    }
    return e;
}

Effects Session::SetMode(Mode mode) {
    Effects e;
    m_mode = mode;
    if (!m_connected) return e;
    if (mode == Mode::Off && m_state != State::Off) {
        if (m_state == State::Prompting) e.hideCard = true;
        e.releaseAll = true;
        m_state = State::Off;
    } else if (mode != Mode::Off && m_state == State::Off) {
        m_state = State::Passive;
    }
    return e;
}

} // namespace Wincast::Engine::Pad
