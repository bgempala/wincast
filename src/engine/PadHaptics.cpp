#include "engine/PadHaptics.h"
#include <algorithm>
#include <array>

namespace Wincast::Engine::Pad::Haptics {

namespace {

// strengths as fractions of the motors' range: "faint", "light", "medium"...
constexpr uint16_t Faint = 6000, Light = 12000, Medium = 22000, Firm = 32000, Full = 65535;

std::array<std::vector<Step>, static_cast<size_t>(Cue::Count)> BuildTable() {
    std::array<std::vector<Step>, static_cast<size_t>(Cue::Count)> t;
    auto set = [&](Cue c, std::vector<Step> s) { t[static_cast<size_t>(c)] = std::move(s); };
    set(Cue::ControlOn,    { { Full / 3, Full / 3, 90 } });
    set(Cue::ControlOff,   { { Full / 3, Full / 3, 70 }, { 0, 0, 60 }, { Medium, Medium, 50 } });
    set(Cue::Card,         { { Light, 0, 80 } });
    set(Cue::LayerGo,      { { 0, Light, 18 } });
    set(Cue::LayerEdit,    { { 0, Light, 30 } });
    set(Cue::LayerControl, { { 0, Light, 18 }, { 0, 0, 30 }, { 0, Light, 18 } });
    set(Cue::LayerWheel,   { { 0, Faint, 40 } });
    set(Cue::LayerPaddle,  { { Faint, Light, 26 } });
    set(Cue::Detent,       { { 0, Light, 14 } });
    set(Cue::Choose,       { { Light, Medium, 30 } });
    set(Cue::Cancel,       { { Light, 0, 60 } });
    set(Cue::HopLand,      { { 0, Light, 16 } });
    set(Cue::HopNone,      { { Medium, 0, 35 }, { 0, 0, 45 }, { Medium, 0, 35 } });
    set(Cue::Edge,         { { Light, 0, 40 } });
    set(Cue::Precision,    { { 0, Faint, 20 } });
    set(Cue::Jog,          { { 0, Faint, 10 } });
    set(Cue::JogSpeed,     { { 0, Light, 24 } });
    set(Cue::Step,         { { 0, Faint, 10 } });
    set(Cue::StepLimit,    { { Light, 0, 30 }, { 0, 0, 40 }, { Light, 0, 30 } });
    set(Cue::MacroStart,   { { 0, Light, 20 } });
    set(Cue::MacroEnd,     { { 0, Light, 16 }, { 0, 0, 40 }, { 0, Light, 16 } });
    set(Cue::Captured,     { { Light, Light, 40 } });
    set(Cue::Refused,      { { Medium, 0, 35 }, { 0, 0, 45 }, { Medium, 0, 35 } });
    set(Cue::ConfirmRamp,  { { 0, Faint, 80 }, { 0, Light, 80 }, { 0, Medium, 80 } });
    set(Cue::Confirmed,    { { Medium, Medium, 40 } });
    set(Cue::VoiceStart,   { { 0, Faint, 25 }, { 0, Light, 25 } });
    set(Cue::VoiceStop,    { { 0, Light, 25 }, { 0, Faint, 25 } });
    set(Cue::AnswerReady,  { { Light, 0, 60 } });
    set(Cue::KeyType,      { { 0, Faint, 8 } });
    set(Cue::KeyAccept,    { { 0, Medium, 25 } });
    set(Cue::SteppedAside, { { Light, 0, 400 } });
    set(Cue::Battery,      { { Light, 0, 150 }, { 0, 0, 250 }, { Light, 0, 150 }, { 0, 0, 250 }, { Light, 0, 150 } });
    set(Cue::PracticeStep, { { Light, Medium, 35 } });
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
    static const double kScale[] = { 0.0, 0.5, 1.0, 1.35 };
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
