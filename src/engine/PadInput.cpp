#include "engine/PadInput.h"
#include <algorithm>
#include <cmath>

namespace Wincast::Engine::Pad {

namespace {

struct ButtonInfo { uint32_t bit; const wchar_t* id; const wchar_t* label; };
const ButtonInfo kButtons[] = {
    { A, L"a", L"A" }, { B, L"b", L"B" }, { X, L"x", L"X" }, { Y, L"y", L"Y" },
    { LB, L"lb", L"LB" }, { RB, L"rb", L"RB" }, { LT, L"lt", L"LT" }, { RT, L"rt", L"RT" },
    { Up, L"dpad_up", L"▲" }, { Down, L"dpad_down", L"▼" }, { Left, L"dpad_left", L"◀" }, { Right, L"dpad_right", L"▶" },
    { View, L"view", L"View" }, { Menu, L"menu", L"Menu" }, { L3, L"l3", L"L3" }, { R3, L"r3", L"R3" }, { Home, L"home", L"Home" },
    { P1, L"paddle1", L"P1" }, { P2, L"paddle2", L"P2" },
};

int BitIndex(uint32_t bit) {
    for (int i = 0; i < kButtonBits; ++i) if (bit == (1u << i)) return i;
    return 0;
}

} // namespace

const wchar_t* ButtonId(uint32_t button) {
    for (const auto& b : kButtons) if (b.bit == button) return b.id;
    return L"";
}

const wchar_t* ButtonLabel(uint32_t button) {
    for (const auto& b : kButtons) if (b.bit == button) return b.label;
    return L"";
}

uint32_t ButtonFromId(const std::wstring& id) {
    for (const auto& b : kButtons) if (id == b.id) return b.bit;
    return 0;
}

std::vector<uint32_t> AllButtonList() {
    std::vector<uint32_t> out;
    for (const auto& b : kButtons) out.push_back(b.bit);
    return out;
}

std::wstring ButtonsText(uint32_t mask) {
    std::wstring out;
    for (const auto& b : kButtons) {
        if (!(mask & b.bit)) continue;
        if (!out.empty()) out += L" + ";
        out += b.label;
    }
    return out;
}

uint32_t ButtonsFromIds(const std::wstring& ids) {
    uint32_t mask = 0;
    size_t start = 0;
    while (start <= ids.size()) {
        const size_t plus = ids.find(L'+', start);
        const std::wstring part = ids.substr(start, plus == std::wstring::npos ? std::wstring::npos : plus - start);
        mask |= ButtonFromId(part);
        if (plus == std::wstring::npos) break;
        start = plus + 1;
    }
    return mask;
}

std::wstring IdsFromButtons(uint32_t mask) {
    std::wstring out;
    for (const auto& b : kButtons) {
        if (!(mask & b.bit)) continue;
        if (!out.empty()) out += L"+";
        out += b.id;
    }
    return out;
}

void Processor::Reset() {
    m_held = m_used = m_holdFired = 0;
    m_wakeFired = false;
    m_ltOn = m_rtOn = false;
    m_dpadOwner = 0;
    m_prevRaw = 0;
    m_chordOn[0] = m_chordOn[1] = false;
}

uint32_t MapPaddles(uint32_t raw, uint32_t prevRaw, const uint32_t paddle[2], bool chordOn[2]) {
    uint32_t mapped = raw;
    const uint32_t rose = raw & ~prevRaw;
    for (int k = 0; k < 2; ++k) {
        const uint32_t c = paddle[k] & 0xFFFF;
        const uint32_t pk = k == 0 ? P1 : P2;
        if (!c) { chordOn[k] = false; continue; }
        if ((c & (c - 1)) == 0) {   // one button: it is the paddle
            if (mapped & c) mapped = (mapped & ~c) | pk;
            continue;
        }
        // a combination: only when every button of it went down in this same reading
        if (!chordOn[k] && (raw & c) == c && (rose & c) == c) chordOn[k] = true;
        if (chordOn[k]) {
            if (raw & c) mapped = (mapped & ~c) | pk;   // until all of them are up again
            else chordOn[k] = false;
        }
    }
    return mapped;
}

std::vector<Event> Processor::Update(const Frame& frame, uint64_t nowMs) {
    std::vector<Event> out;

    // Triggers become buttons, with hysteresis
    m_ltOn = m_ltOn ? frame.lt > m_settings.triggerOff : frame.lt >= m_settings.triggerOn;
    m_rtOn = m_rtOn ? frame.rt > m_settings.triggerOff : frame.rt >= m_settings.triggerOn;
    const uint32_t raw = frame.buttons & 0xFFFF & kAllButtons;
    const uint32_t mapped = MapPaddles(raw, m_prevRaw, m_settings.paddle, m_chordOn);
    m_prevRaw = raw;
    uint32_t now = mapped | (m_ltOn ? LT : 0) | (m_rtOn ? RT : 0);

    // D-pad lockout: the first direction pressed owns the pad until it is let go; a direction rocked into beside it
    // (a diagonal) is ignored. A direction already counted as held keeps counting (no flicker on a release).
    if (m_settings.dpadLockout) {
        const uint32_t dpad = now & kDpad;
        if (m_dpadOwner && !(dpad & m_dpadOwner)) m_dpadOwner = 0;
        if (!m_dpadOwner && dpad) {
            uint32_t keep = dpad & m_held;
            if (!keep) keep = dpad;
            m_dpadOwner = keep & (~keep + 1);   // lowest bit: one direction only
        }
        now = (now & ~kDpad) | (dpad & m_dpadOwner);
    }

    const uint32_t pressed = now & ~m_held;
    const uint32_t released = m_held & ~now;

    // Releases first (a button let go and another pressed in the same frame: the release belongs to before)
    for (const auto& info : kButtons) {
        if (!(released & info.bit)) continue;
        const int i = BitIndex(info.bit);
        const uint32_t duration = static_cast<uint32_t>(nowMs - m_downAt[i]);
        m_held &= ~info.bit;
        Event release{ Gesture::Release, info.bit, m_held, duration };
        out.push_back(release);
        const bool wasUsed = (m_used & info.bit) != 0, wasHold = (m_holdFired & info.bit) != 0;
        if (!wasUsed && !wasHold && duration < m_settings.holdMs) out.push_back({ Gesture::Tap, info.bit, m_held, duration });
        m_used &= ~info.bit;
        m_holdFired &= ~info.bit;
    }
    if ((m_held & (View | Menu)) != (View | Menu)) m_wakeFired = false;

    // Presses: anything already held becomes a modifier
    for (const auto& info : kButtons) {
        if (!(pressed & info.bit)) continue;
        const int i = BitIndex(info.bit);
        m_used |= m_held;
        m_held |= info.bit;
        m_downAt[i] = nowMs;
        out.push_back({ Gesture::Press, info.bit, m_held, 0 });
    }

    // The wake combo: View + Menu (and nothing else) held long enough
    if ((m_held & (View | Menu)) == (View | Menu) && !m_wakeFired) {
        const uint64_t since = std::max(m_downAt[BitIndex(View)], m_downAt[BitIndex(Menu)]);
        if (nowMs - since >= m_settings.wakeMs) {
            m_wakeFired = true;
            m_used |= View | Menu;
            m_holdFired |= View | Menu;
            out.push_back({ Gesture::Wake, View | Menu, m_held, static_cast<uint32_t>(nowMs - since) });
        }
    }

    // Holds: a button down long enough that wasn't used as a modifier
    for (const auto& info : kButtons) {
        if (!(m_held & info.bit) || (m_used & info.bit) || (m_holdFired & info.bit)) continue;
        if ((info.bit == View || info.bit == Menu) && (m_held & (View | Menu)) == (View | Menu)) continue;
        const int i = BitIndex(info.bit);
        if (nowMs - m_downAt[i] >= m_settings.holdMs) {
            m_holdFired |= info.bit;
            out.push_back({ Gesture::Hold, info.bit, m_held, static_cast<uint32_t>(nowMs - m_downAt[i]) });
        }
    }
    return out;
}

Vec ShapeStick(int16_t x, int16_t y, double deadzone, double curve) {
    const double fx = std::max(-1.0, x / 32767.0), fy = std::max(-1.0, y / 32767.0);
    const double mag = std::sqrt(fx * fx + fy * fy);
    deadzone = std::clamp(deadzone, 0.0, 0.9);
    if (mag <= deadzone || mag <= 0.0) return {};
    double t = std::min(1.0, (mag - deadzone) / (1.0 - deadzone));
    t = std::pow(t, std::max(1.0, curve));
    return { fx / mag * t, fy / mag * t };
}

Vec StickAim(int16_t x, int16_t y, double deadzone, double reach) {
    const double fx = std::max(-1.0, x / 32767.0), fy = std::max(-1.0, y / 32767.0);
    const double mag = std::sqrt(fx * fx + fy * fy);
    deadzone = std::clamp(deadzone, 0.0, 0.9);
    if (mag <= deadzone || mag <= 0.0) return {};
    const double full = std::max(deadzone + 0.1, std::clamp(reach, 0.0, 1.0));
    const double t = std::min(1.0, (mag - deadzone) / (full - deadzone));
    return { fx / mag * t, fy / mag * t };
}

void ReachMeter::Add(int16_t x, int16_t y) {
    const double fx = std::max(-1.0, x / 32767.0), fy = std::max(-1.0, y / 32767.0);
    m_max = std::max(m_max, std::min(1.0, std::sqrt(fx * fx + fy * fy)));
}

double ReachMeter::Reach() const { return std::clamp(m_max, 0.7, 1.0); }

void PointerStep(const Vec& v, double pxPerSecond, double dtSeconds, Carry& carry, int& dx, int& dy) {
    carry.x += v.x * pxPerSecond * dtSeconds;
    carry.y += -v.y * pxPerSecond * dtSeconds;
    dx = static_cast<int>(carry.x);
    dy = static_cast<int>(carry.y);
    carry.x -= dx;
    carry.y -= dy;
}

void ScrollStep(const Vec& v, double notchesPerSecond, double dtSeconds, Carry& carry, int& wheelX, int& wheelY) {
    carry.x += v.x * notchesPerSecond * 120.0 * dtSeconds;
    carry.y += v.y * notchesPerSecond * 120.0 * dtSeconds;
    // Hand out whole tenths of a notch: smooth in apps with high-resolution scrolling, still adds up in others
    wheelX = static_cast<int>(carry.x / 12.0) * 12;
    wheelY = static_cast<int>(carry.y / 12.0) * 12;
    carry.x -= wheelX;
    carry.y -= wheelY;
}

uint32_t StickDirection(const Vec& v, double threshold) {
    const double mag = std::sqrt(v.x * v.x + v.y * v.y);
    if (mag < threshold) return 0;
    if (std::fabs(v.x) > std::fabs(v.y)) return v.x > 0 ? Right : Left;
    return v.y > 0 ? Up : Down;
}

int StickSector(const Vec& v, double threshold, int slices) {
    const double mag = std::sqrt(v.x * v.x + v.y * v.y);
    if (mag < threshold || slices < 1) return -1;
    // angle clockwise from up, in degrees 0..360
    double deg = std::atan2(v.x, v.y) * 180.0 / 3.14159265358979323846;
    if (deg < 0) deg += 360.0;
    const double size = 360.0 / slices;
    return static_cast<int>(std::floor((deg + size / 2) / size)) % slices;
}

void RestCalibrator::Reset() {
    m_count = 0;
    m_min = 1.0;
    m_max = 0.0;
    m_ready = false;
    m_deadzone = 0.0;
}

void RestCalibrator::Add(int16_t x, int16_t y, bool idle) {
    const double fx = std::max(-1.0, x / 32767.0), fy = std::max(-1.0, y / 32767.0);
    const double mag = std::sqrt(fx * fx + fy * fy);
    // a resting stick: nothing pressed, near the centre, and barely moving (a thumb on the stick wobbles more)
    if (!idle || mag > 0.4) { m_count = 0; m_min = 1.0; m_max = 0.0; return; }
    m_min = std::min(m_min, mag);
    m_max = std::max(m_max, mag);
    if (m_max - m_min > 0.06) { m_count = 0; m_min = mag; m_max = mag; return; }
    if (++m_count < m_window) return;
    const double suggested = std::clamp(m_max * 1.2 + 0.02, 0.05, 0.40);
    // drift only grows the dead zone during a session; a quieter window never shrinks it below what was seen
    if (!m_ready || suggested > m_deadzone) m_deadzone = suggested;
    m_ready = true;
    m_count = 0;
    m_min = 1.0;
    m_max = 0.0;
}

double PrecisionScale(uint8_t trigger, uint8_t clickPoint, double slowest) {
    constexpr double kStart = 26.0;   // about 10 % of travel: a resting finger doesn't slow anything
    const double full = std::max<double>(kStart + 10.0, clickPoint * 0.66);
    if (trigger < kStart || trigger >= clickPoint) return 1.0;
    const double t = std::clamp((trigger - kStart) / (full - kStart), 0.0, 1.0);
    return 1.0 - t * (1.0 - slowest);
}

double RampFactor(uint64_t fullTiltMs, double boost) {
    if (fullTiltMs <= 300 || boost <= 0.0) return 1.0;
    const double t = std::min(1.0, (fullTiltMs - 300) / 600.0);
    return 1.0 + t * boost;
}

Vec Coast(const Vec& v, double dtSeconds) {
    const double k = std::pow(0.92, dtSeconds / 0.016);
    Vec out{ v.x * k, v.y * k };
    if (std::sqrt(out.x * out.x + out.y * out.y) < 0.25) return {};
    return out;
}

} // namespace Wincast::Engine::Pad
