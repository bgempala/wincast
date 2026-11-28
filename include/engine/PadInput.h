#pragma once

// Controller input as events: pure logic (time and frames are passed in), so every rule is unit-tested.
// Buttons become press / release / tap / hold; triggers become buttons with hysteresis; sticks are shaped with a
// radial dead zone and a response curve and turned into pointer pixels, scroll steps or flick directions.

#include <cstdint>
#include <string>
#include <vector>

namespace Wincast::Engine::Pad {

// XInput's button bits, plus the two triggers as buttons of their own
enum Button : uint32_t {
    Up = 0x0001, Down = 0x0002, Left = 0x0004, Right = 0x0008,
    Menu = 0x0010, View = 0x0020, L3 = 0x0040, R3 = 0x0080,
    LB = 0x0100, RB = 0x0200, Home = 0x0400,
    A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000,
    LT = 0x10000, RT = 0x20000,
    // The back paddles as buttons of their own: a paddle programmed to press a combination nobody presses by hand
    // (several buttons in the very same reading) is recognised and reported as P1 / P2 instead
    P1 = 0x40000, P2 = 0x80000,
};
constexpr uint32_t kAllButtons = 0xFF7FF;
constexpr int kButtonBits = 20;
constexpr uint32_t kDpad = Up | Down | Left | Right;

// Stable names used in config.json and Settings ("a", "lb", "dpad_left"...) and labels for people ("A", "LB", "◀")
const wchar_t* ButtonId(uint32_t button);
const wchar_t* ButtonLabel(uint32_t button);
uint32_t ButtonFromId(const std::wstring& id);   // 0 when unknown
std::vector<uint32_t> AllButtonList();           // every single button, in a fixed order
std::wstring ButtonsText(uint32_t mask);         // "A + LB", "" for none
uint32_t ButtonsFromIds(const std::wstring& ids); // "l3+r3+a" -> L3 | R3 | A (unknown parts ignored)
std::wstring IdsFromButtons(uint32_t mask);       // L3 | R3 -> "l3+r3"

// One reading of the controller (XInput's numbers, triggers 0-255, sticks -32768..32767)
struct Frame {
    uint32_t buttons = 0;      // Button bits; LT / RT are filled in by the Processor from the trigger values
    uint8_t lt = 0, rt = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};

enum class Gesture { Press, Release, Tap, Hold, Wake };

struct Event {
    Gesture gesture = Gesture::Press;
    uint32_t button = 0;       // the button (for Wake: View | Menu)
    uint32_t held = 0;         // every button down at that moment (after this event)
    uint32_t durationMs = 0;   // Release / Tap: how long it was down
};

struct InputSettings {
    uint32_t holdMs = 450;          // a press this long is a hold (and no tap follows)
    uint32_t wakeMs = 1000;         // View + Menu held this long = take / hand back control
    uint8_t triggerOn = 90;         // trigger travel that counts as pressed...
    uint8_t triggerOff = 50;        // ...and released (hysteresis, so a resting finger doesn't chatter)
    bool dpadLockout = true;        // while one D-pad direction is held, the others are ignored (pads that rock
                                    // into a diagonal: pressing down shouldn't also press left)
    // What each back paddle sends (XInput button bits; 0 = not set up). One button: that button counts as the paddle.
    // Several: they count as the paddle only when they all go down in the same reading (a paddle macro does that).
    uint32_t paddle[2] = { 0, 0 };
};

// Turns frames into events. A button that another button was pressed under (LB while the D-pad moves, View
// while the wheel is used) is a modifier: it gives no tap and no hold when it comes up.
class Processor {
public:
    explicit Processor(InputSettings settings = {}) : m_settings(settings) {}
    void SetSettings(const InputSettings& s) { m_settings = s; }

    std::vector<Event> Update(const Frame& frame, uint64_t nowMs);
    uint32_t Held() const { return m_held; }
    // Marks the buttons as used (no tap / hold from them), e.g. when a stick was used while a layer was held
    void MarkUsed(uint32_t buttons) { m_used |= buttons & m_held; }
    // Forgets everything (after a disconnect or a mode change): no release events for what was held
    void Reset();

private:
    InputSettings m_settings;
    uint32_t m_held = 0;
    uint32_t m_used = 0;         // pressed together with another button
    uint32_t m_holdFired = 0;
    uint64_t m_downAt[kButtonBits] = {};
    bool m_wakeFired = false;
    bool m_ltOn = false, m_rtOn = false;
    uint32_t m_dpadOwner = 0;    // the D-pad direction that counts while the lockout is on
    uint32_t m_prevRaw = 0;      // the buttons as read last time (before paddles), to see what went down together
    bool m_chordOn[2] = { false, false };
};

// Turns the XInput buttons read into the buttons Wincast works with: the paddles' combinations become P1 / P2.
// `prevRaw` is what was read last time; `chordOn` remembers a paddle combination being held. Pure, for tests.
uint32_t MapPaddles(uint32_t raw, uint32_t prevRaw, const uint32_t paddle[2], bool chordOn[2]);

// ---- Sticks ----

struct Vec { double x = 0, y = 0; };

// Radial dead zone (fraction 0..1 of full travel) and a power curve: 0 inside the dead zone, then 0..1 along the
// same direction. y is up-positive as XInput reports it.
Vec ShapeStick(int16_t x, int16_t y, double deadzone, double curve);

// For picking a direction (wheel slices, hops, flicks, the keyboard): straight, without the pointer's curve, and
// measured against how far this stick really reaches. Many sticks stop well short of full scale, and through a curve
// a decided push could then never count.
Vec StickAim(int16_t x, int16_t y, double deadzone, double reach);

// How far a stick reaches when pushed all the way (the largest distance seen), 0.7..1.0
class ReachMeter {
public:
    void Add(int16_t x, int16_t y);
    double Reach() const;
    void Reset() { m_max = 0.0; }
private:
    double m_max = 0.0;
};

// Fractional accumulators so slow movement still moves (sub-pixel / sub-notch carry-over)
struct Carry {
    double x = 0, y = 0;
    void Clear() { x = y = 0; }
};

// Pointer movement for one tick: pixels per second at full tilt, times dt. Screen y grows downward.
void PointerStep(const Vec& v, double pxPerSecond, double dtSeconds, Carry& carry, int& dx, int& dy);

// Scrolling for one tick in wheel units (120 = one notch). Positive dy = scroll up (wheel away from you).
void ScrollStep(const Vec& v, double notchesPerSecond, double dtSeconds, Carry& carry, int& wheelX, int& wheelY);

// 4-way direction of a stick pushed past `threshold` (0..1): 0 none, else Up / Down / Left / Right (Button bits)
uint32_t StickDirection(const Vec& v, double threshold);
// The wheel's slice a stick points at: -1 none, else 0 = up, then clockwise (with 8: 1 up-right, 2 right ... 7 up-left)
int StickSector(const Vec& v, double threshold, int slices = 8);

// ---- Feel ----

// Measures how much a resting stick wobbles (worn or cheap sticks drift) and suggests a dead zone just above it.
// Feed raw readings with `idle` = no buttons held; a window of `windowSize` steady readings gives a value.
class RestCalibrator {
public:
    explicit RestCalibrator(size_t windowSize = 30) : m_window(windowSize) {}
    void Add(int16_t x, int16_t y, bool idle);
    bool Ready() const { return m_ready; }
    double Deadzone() const { return m_deadzone; }   // 0.05..0.40 once ready
    void Reset();
private:
    size_t m_window;
    size_t m_count = 0;
    double m_min = 1.0, m_max = 0.0;
    bool m_ready = false;
    double m_deadzone = 0.0;
};

// Half-pressing a trigger (below its click point) slows the pointer for precise aiming: 1 when the trigger is
// untouched or fully pressed, down to `slowest` across the half-press range.
double PrecisionScale(uint8_t trigger, uint8_t clickPoint, double slowest = 0.3);

// After the stick has been at full tilt for a while the pointer speeds up (crossing a big screen):
// 1 for the first 300 ms, then rising to 1 + boost over the next 600 ms.
double RampFactor(uint64_t fullTiltMs, double boost);

// Kinetic scrolling: the scroll speed (notches per second) after a flick is let go decays smoothly; returns the
// speed for the next tick, 0 once it is too slow to notice.
Vec Coast(const Vec& v, double dtSeconds);

} // namespace Wincast::Engine::Pad
