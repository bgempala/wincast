#pragma once

// The controller's vibration vocabulary: one short pattern per meaning, so a buzz always says the same thing
// (Apple's and Meta's guidance: a clear cause and effect, small events get small buzzes, adjustable strength).
// Only what you just did is felt: a crisp tap on the light motor when a slice, a button or a shortcut is picked.
// Things that happen on their own (an edge, a layer opening, the card, a game taking over) are silent.
// Xbox-style pads have two motors: a heavy low-frequency one (left grip) and a light high-frequency one (right).
// The table and the scaling are pure (tested); the Player turns a pattern into motor values over time.

#include <cstdint>
#include <vector>

namespace Wincast::Engine::Pad::Haptics {

enum class Cue {
    ControlOn, ControlOff,      // taking / handing back control
    Card,                       // the connect card appeared
    LayerGo, LayerEdit, LayerControl, LayerWheel, LayerPaddle,   // a layer opened (each its own length)
    Detent,                     // a wheel slice, a switcher step, a keyboard group
    Choose,                     // a wheel slice / window chosen on release
    Cancel,                     // the switcher closed without switching
    HopLand, HopNone,           // a hop found a button / nothing that way
    Edge,                       // the pointer reached a screen edge
    Precision,                  // half-press precision started
    Jog, JogSpeed,              // Resolve: a frame step / a shuttle speed change
    Step, StepLimit,            // a volume / brightness step / its end
    MacroStart, MacroEnd,
    Captured,                   // the paddle wizard recorded a press
    Refused,                    // something a button may not do
    ConfirmRamp, Confirmed,     // hold-to-confirm rising / done
    VoiceStart, VoiceStop,
    AnswerReady,                // the AI answered after hold-to-talk
    KeyType, KeyAccept,         // on-screen keyboard: a letter / a suggestion taken
    SteppedAside,               // a game in front: then silence
    Battery,                    // the battery is nearly empty
    PracticeStep,               // a practice step done
    Shortcut,                   // a button ran a shortcut / action
    Count
};

struct Step {
    uint16_t low = 0;     // left, heavy motor 0..65535
    uint16_t high = 0;    // right, light motor
    uint16_t ms = 0;
};

const std::vector<Step>& Pattern(Cue cue);
// strength: 0 off, 1 low, 2 normal, 3 strong. Never full power except taking / handing back control.
std::vector<Step> Scaled(Cue cue, int strength);
uint32_t Duration(Cue cue);   // ms

// Plays one pattern at a time (a newer cue replaces an older one); Tick says what the motors should do now
class Player {
public:
    void Play(Cue cue, int strength, uint64_t nowMs);
    void Stop() { m_steps.clear(); }
    // true when the motor values changed since the last call (then send them)
    bool Tick(uint64_t nowMs, uint16_t& low, uint16_t& high);
    bool Busy() const { return !m_steps.empty(); }
    // ms until the motors change next (the loop wakes then, so a 16 ms tap really lasts 16 ms); 0 when idle
    uint32_t MsToNextChange(uint64_t nowMs) const;
private:
    std::vector<Step> m_steps;
    uint64_t m_start = 0;
    uint16_t m_lastLow = 0, m_lastHigh = 0;
};

} // namespace Wincast::Engine::Pad::Haptics
