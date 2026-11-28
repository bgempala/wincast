#include "engine/PadHaptics.h"
#include <algorithm>
#include <array>

namespace Wincast::Engine::Pad::Haptics {

namespace {

// strengths as fractions of the motors' range. A tap is ~40 ms on the light (right) motor with some of the heavy
// one under it: the motors in most pads (and in Xbox 360-style pads behind a dongle, where the light motor is weak or
// missing) need 30-50 ms just to spin up, so the 14-24 ms taps of 0.9.0 were sent but never felt.
constexpr uint16_t Light = 16000, Medium = 22000, Tap = 30000, Firm = 38000, Full = 65535;
constexpr uint16_t Body = 14000;   // the heavy motor's share of a tap: felt, but not a rumble

std::array<std::vector<Step>, static_cast<size_t>(Cue::Count)> BuildTable() {
    std::array<std::vector<Step>, static_cast<size_t>(Cue::Count)> t;
    auto set = [&](Cue c, std::vector<Step> s) { t[static_cast<size_t>(c)] = std::move(s); };
    const std::vector<Step> tap = { { Body, Tap, 40 } };
    const std::vector<Step> twoTaps = { { Body, Light, 32 }, { 0, 0, 70 }, { Body, Light, 32 } };   // "no" / "nothing there"
    // taking / handing back control (you held View + Menu): one firm bump on, two taps off
    set(Cue::ControlOn,    { { Medium, Firm, 45 } });
    set(Cue::ControlOff,   { { Medium, Firm, 40 }, { 0, 0, 80 }, { Medium, Firm, 40 } });
    // what you pick: one tap each
    set(Cue::Detent,       { { Body, Tap, 34 } });   // every wheel slice, switcher step
    set(Cue::HopLand,      { { Body, Tap, 34 } });   // LB + right stick landed on a button
    set(Cue::Shortcut,     tap);
    set(Cue::Choose,       { { Medium, Firm, 45 } });
    set(Cue::Cancel,       { { Body, Light, 32 } });
    set(Cue::HopNone,      twoTaps);
    set(Cue::Refused,      twoTaps);
    set(Cue::StepLimit,    twoTaps);
    set(Cue::Jog,          { { Body, Tap, 30 } });
    set(Cue::JogSpeed,     tap);
    set(Cue::Step,         { { Body, Tap, 30 } });
    set(Cue::Captured,     { { Medium, Firm, 45 } });
    set(Cue::ConfirmRamp,  { { 0, Light, 70 }, { 0, Medium, 70 }, { 0, Tap, 70 } });
    set(Cue::Confirmed,    { { Medium, Firm, 50 } });
    set(Cue::VoiceStart,   tap);
    set(Cue::VoiceStop,    { { Body, Light, 32 } });
    set(Cue::AnswerReady,  tap);
    set(Cue::KeyType,      { { Body, Light, 26 } });
    set(Cue::KeyAccept,    { { Medium, Firm, 40 } });
    set(Cue::PracticeStep, { { Medium, Firm, 45 } });
    set(Cue::Battery,      { { 0, Medium, 60 }, { 0, 0, 200 }, { 0, Medium, 60 }, { 0, 0, 200 }, { 0, Medium, 60 } });
    // silent: they happen without a press of yours, so a buzz there feels random
    // (Card, LayerGo/Edit/Control/Wheel/Paddle, Edge, Precision, MacroStart/End, SteppedAside)
    return t;
}

const std::array<std::vector<Step>, static_cast<size_t>(Cue::Count)>& Table() {
    static const auto table = BuildTable();
    return table;
}

} // namespace

const std::vector<Step>& Pattern(Cue cue) {
    static const std::vector<Step> none;
    const size_t i = static_cast<size_t>(cue);
    return i < Table().size() ? Table()[i] : none;
}

std::vector<Step> Scaled(Cue cue, int strength) {
    if (strength <= 0) return {};
    static const double kScale[] = { 0.0, 0.65, 1.0, 1.35 };   // a short tap below ~0.6 isn't felt at all
    const double k = kScale[std::clamp(strength, 0, 3)];
    const bool control = cue == Cue::ControlOn || cue == Cue::ControlOff;
    const double cap = control ? 65535.0 : 52000.0;   // only taking / handing back control may use full power
    std::vector<Step> out = Pattern(cue);
    for (auto& s : out) {
        s.low = static_cast<uint16_t>(std::min(cap, s.low * k));
        s.high = static_cast<uint16_t>(std::min(cap, s.high * k));
    }
    return out;
}

uint32_t Duration(Cue cue) {
    uint32_t ms = 0;
    for (const auto& s : Pattern(cue)) ms += s.ms;
    return ms;
}

void Player::Play(Cue cue, int strength, uint64_t nowMs) {
    auto steps = Scaled(cue, strength);
    if (steps.empty()) return;
    m_steps = std::move(steps);
    m_start = nowMs;
}

uint32_t Player::MsToNextChange(uint64_t nowMs) const {
    if (m_steps.empty()) return 0;
    const uint64_t t = nowMs - m_start;
    uint64_t at = 0;
    for (const auto& s : m_steps) {
        at += s.ms;
        if (t < at) return static_cast<uint32_t>(std::max<uint64_t>(1, at - t));
    }
    return 1;   // finished: the next tick stops the motors
}

bool Player::Tick(uint64_t nowMs, uint16_t& low, uint16_t& high) {
    low = high = 0;
    if (!m_steps.empty()) {
        uint64_t t = nowMs - m_start, at = 0;
        bool found = false;
        for (const auto& s : m_steps) {
            if (t < at + s.ms) { low = s.low; high = s.high; found = true; break; }
            at += s.ms;
        }
        if (!found) m_steps.clear();
    }
    const bool changed = low != m_lastLow || high != m_lastHigh;
    m_lastLow = low;
    m_lastHigh = high;
    return changed;
}

} // namespace Wincast::Engine::Pad::Haptics
