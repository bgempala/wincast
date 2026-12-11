#include "ui/Snow.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace Wincast::UI::Snow {

namespace {
constexpr float kTau = 6.2831853f;
constexpr size_t kMaxPuffs = 260;
constexpr size_t kMaxParked = 48;
constexpr float kPointerRadius = 64.0f;
constexpr float kGustRadius = 120.0f;
constexpr float kCatch = 0.45f;   // the chance a flake crossing a surface lands on it
}

int FlakeCount(Amount amount) {
    switch (amount) {
        case Amount::Light: return 45;
        case Amount::Heavy: return 160;
        default: return 95;
    }
}

Amount AmountFromName(const std::wstring& name) {
    if (name == L"light") return Amount::Light;
    if (name == L"heavy") return Amount::Heavy;
    return Amount::Medium;
}

float Surface::MaxHeight() const {
    float m = 0;
    for (float c : cols) m = std::max(m, c);
    return m;
}

Field::Field(uint32_t seed) : m_rng(seed ? seed : 1u) {}

float Field::Rand() {   // xorshift: cheap, and the same seed gives the same snow (tests)
    m_rng ^= m_rng << 13;
    m_rng ^= m_rng >> 17;
    m_rng ^= m_rng << 5;
    return static_cast<float>(m_rng >> 8) * (1.0f / 16777216.0f);
}

float Field::Cap(int n, int i) {
    const int e = std::min(i, n - 1 - i);
    return kMaxH * std::min(1.0f, static_cast<float>(e + 1) / 6.0f);
}

const Surface* Field::Find(const std::wstring& key) const {
    for (const auto& s : m_surfaces) if (s.key == key) return &s;
    return nullptr;
}

void Field::Resample(std::vector<float>& cols, int n) {
    if (static_cast<int>(cols.size()) == n) return;
    std::vector<float> out(static_cast<size_t>(n), 0.0f);
    const int old = static_cast<int>(cols.size());
    if (old > 0) {
        for (int i = 0; i < n; ++i) out[static_cast<size_t>(i)] = std::min(Cap(n, i), cols[static_cast<size_t>(std::min(old - 1, i * old / n))]);
    }
    cols = std::move(out);
}

// ---- Layout ---------------------------------------------------------------------------------

void Field::BeginLayout(float width, float height) {
    m_w = width;
    m_h = height;
    m_layout.clear();
    m_inLayout = true;
}

void Field::AddSurface(const std::wstring& key, float left, float right, float top, const std::wstring& keyName, int state) {
    if (!m_inLayout || key.empty()) return;
    const float x0 = left + 2.0f, x1 = right - 2.0f;   // the rounded corners hold no snow
    if (x1 - x0 < 8.0f || top < 0.0f || top > m_h) return;
    for (const auto& s : m_layout) if (s.key == key) return;   // listed twice in one frame: the first wins
    Surface s;
    s.key = key;
    s.keyName = keyName;
    s.state = state;
    s.x0 = x0;
    s.x1 = x1;
    s.top = s.drawTop = top;
    const int n = std::max(3, static_cast<int>(std::lround((x1 - x0) / kColW)));
    s.colW = (x1 - x0) / static_cast<float>(n);
    s.cols.assign(static_cast<size_t>(n), -1.0f);   // -1: not known yet (filled in EndLayout)
    m_layout.push_back(std::move(s));
}

void Field::EndLayout() {
    if (!m_inLayout) return;
    m_inLayout = false;
    std::vector<Surface> next;
    next.reserve(m_layout.size());
    for (auto& fresh : m_layout) {
        const int n = static_cast<int>(fresh.cols.size());
        auto old = std::find_if(m_surfaces.begin(), m_surfaces.end(), [&](const Surface& s) { return s.key == fresh.key; });
        if (old != m_surfaces.end()) {
            Surface s = std::move(*old);
            // It moved (the selection went down a row, the list scrolled): some snow falls off, the rest rides along
            if (std::fabs(fresh.top - s.top) > 1.0f) Spill(s, fresh.top - s.top);
            // A switch flipped or a choice changed: its snow jumps off that way
            if (fresh.state != s.state) PopSurface(s, fresh.state > s.state ? 1.0f : -1.0f, 0.9f);
            Resample(s.cols, n);
            s.keyName = fresh.keyName;
            s.state = fresh.state;
            s.x0 = fresh.x0;
            s.x1 = fresh.x1;
            s.top = fresh.top;
            s.colW = fresh.colW;
            next.push_back(std::move(s));
            continue;
        }
        auto parked = std::find_if(m_parked.begin(), m_parked.end(), [&](const auto& p) { return p.first == fresh.key; });
        if (parked != m_parked.end()) {
            fresh.cols = std::move(parked->second);
            Resample(fresh.cols, n);
            m_parked.erase(parked);
        } else {
            // Never seen: it already has some snow, so the window looks wintry from the first frame
            const float k = static_cast<float>(std::hash<std::wstring>{}(fresh.key) % 997) * 0.37f;
            for (int i = 0; i < n; ++i) {
                const float shape = 0.5f + 0.2f * std::sin(static_cast<float>(i) * 0.11f + k * 1.7f) + 0.1f * std::sin(static_cast<float>(i) * 0.043f + k * 0.6f);
                fresh.cols[static_cast<size_t>(i)] = Cap(n, i) * std::max(0.0f, shape);
            }
        }
        next.push_back(std::move(fresh));
    }
    // What left the view keeps its snow for a while (Settings and back, a row scrolled away and back)
    for (auto& s : m_surfaces) {
        if (std::any_of(next.begin(), next.end(), [&](const Surface& n) { return n.key == s.key; })) continue;
        if (s.MaxHeight() < 0.05f) continue;
        m_parked.emplace_back(s.key, std::move(s.cols));
        if (m_parked.size() > kMaxParked) m_parked.erase(m_parked.begin());
    }
    m_surfaces = std::move(next);
    m_layout.clear();
}

// ---- Time -----------------------------------------------------------------------------------

Flake Field::Spawn(bool anywhere) {
    Flake f;
    const float z = Rand();
    f.layer = z < 0.35f ? 0 : (z < 0.75f ? 1 : 2);
    f.r = f.layer == 0 ? 0.7f + Rand() * 0.6f : (f.layer == 1 ? 1.2f + Rand() * 0.8f : 1.9f + Rand() * 0.9f);
    f.x = Rand() * m_w;
    f.y = anywhere ? Rand() * m_h : -4.0f - Rand() * 24.0f;
    f.vx = 0;
    f.vy = 10.0f + f.r * 8.0f;
    f.wobble = 0.6f + Rand() * 1.2f;
    f.phase = Rand() * kTau;
    f.sway = 6.0f + Rand() * 10.0f;
    return f;
}

void Field::AddPuff(float x, float y, float vx, float vy, float life) {
    if (m_puffs.size() >= kMaxPuffs) return;
    Puff p;
    p.x = x; p.y = y; p.vx = vx; p.vy = vy;
    p.r = 0.6f + Rand() * 1.2f;
    p.life = life;
    m_puffs.push_back(p);
}

void Field::Step(double now, int flakes, bool settle) {
    const float dt = m_last < 0 ? 0.0f : static_cast<float>(std::clamp(now - m_last, 0.0, 0.1));   // 20 fps timers arrive up to ~65 ms apart
    m_last = now;
    m_time += dt;
    if (m_w <= 0 || m_h <= 0) return;

    flakes = std::max(0, flakes);
    while (static_cast<int>(m_flakes.size()) < flakes) m_flakes.push_back(Spawn(!m_started));
    m_started = true;

    if (m_ptr.on) {
        // the pointer stopped: its push fades (the same per second at any frame rate)
        if (now - m_ptr.t > 0.05) {
            const float k = std::pow(0.86f, dt * 60.0f);
            m_ptr.vx *= k;
            m_ptr.vy *= k;
        }
        m_ptr.speed = std::hypot(m_ptr.vx, m_ptr.vy);
    }
    for (auto& s : m_surfaces) s.drawTop += (s.top - s.drawTop) * std::min(1.0f, dt * 16.0f);

    const float wind = 5.0f * std::sin(m_time * 0.15f) + m_stickX * 70.0f;
    int extra = static_cast<int>(m_flakes.size()) - flakes;
    for (auto it = m_flakes.begin(); it != m_flakes.end();) {
        Flake& f = *it;
        f.vy += (14.0f + f.r * 12.0f + m_stickY * 30.0f - f.vy) * 1.6f * dt;
        f.vx += (std::sin(m_time * f.wobble + f.phase) * f.sway + wind - f.vx) * 1.1f * dt;
        if (m_ptr.on) Push(f, dt);
        const float prevY = f.y;
        f.x += f.vx * dt;
        f.y += f.vy * dt;
        const bool landed = settle && f.layer > 0 && f.vy > 0 && Land(f, prevY);
        if (landed || f.y > m_h + 6.0f || f.y < -60.0f || f.x < -20.0f || f.x > m_w + 20.0f) {
            if (extra > 0) {   // fewer wanted now: this one just goes
                --extra;
                it = m_flakes.erase(it);
                continue;
            }
            f = Spawn(false);
        }
        ++it;
    }

    if (settle && m_ptr.on && m_ptr.speed > 90.0f) Brush(dt);

    // Settled snow melts, slowly: a full cap lasts about ten minutes untouched
    const float melt = 0.012f * dt;
    for (auto& s : m_surfaces) for (float& c : s.cols) if (c > 0) c = std::max(0.0f, c - melt);

    for (size_t i = m_puffs.size(); i-- > 0;) {
        Puff& q = m_puffs[i];
        q.vy += 260.0f * dt;
        q.vx *= 1.0f - 1.2f * dt;
        q.x += q.vx * dt;
        q.y += q.vy * dt;
        q.life -= dt;
        if (q.life <= 0 || q.y > m_h) m_puffs.erase(m_puffs.begin() + static_cast<long long>(i));
    }
}

void Field::Push(Flake& f, float dt) {
    const float dx = f.x - m_ptr.x, dy = f.y - m_ptr.y, d2 = dx * dx + dy * dy;
    if (d2 > kPointerRadius * kPointerRadius || d2 < 1.0f) return;
    const float d = std::sqrt(d2);
    const float k = (1.0f - d / kPointerRadius) * (f.layer == 0 ? 0.4f : 1.0f);
    f.vx += ((dx / d) * 240.0f * k + m_ptr.vx * 2.4f * k) * dt;
    f.vy += ((dy / d) * 240.0f * k + m_ptr.vy * 2.4f * k) * dt;
    f.vx = std::clamp(f.vx, -420.0f, 420.0f);
    f.vy = std::clamp(f.vy, -300.0f, 420.0f);
}

bool Field::Land(const Flake& f, float prevY) {
    static constexpr float kSpread[5] = { 0.12f, 0.22f, 0.32f, 0.22f, 0.12f };
    for (auto& s : m_surfaces) {
        if (f.x < s.x0 || f.x >= s.x1) continue;
        const int n = static_cast<int>(s.cols.size());
        const int i = std::clamp(static_cast<int>((f.x - s.x0) / s.colW), 0, n - 1);
        const float y = s.drawTop - s.cols[static_cast<size_t>(i)];
        if (prevY < y && f.y >= y) {   // crossed the snow line this frame
            // The window is flat but the snow isn't: a flake passes in front of or behind most things, so only some
            // land. Otherwise the line under the search bar would catch everything and the rows below would get none.
            if (Rand() >= kCatch) continue;
            const float add = 0.5f + f.r * 0.45f;
            for (int j = -2; j <= 2; ++j) {
                const int q = i + j;
                if (q >= 0 && q < n) s.cols[static_cast<size_t>(q)] = std::min(Cap(n, q), s.cols[static_cast<size_t>(q)] + add * kSpread[j + 2]);
            }
            Relax(s, i);
            return true;
        }
    }
    return false;
}

// Snow can't stand in steep steps: like sand, the excess slides to the neighbour
void Field::Relax(Surface& s, int i) {
    const int n = static_cast<int>(s.cols.size());
    if (n < 2) return;
    const int a = std::max(0, i - 8), b = std::min(n - 2, i + 8);
    for (int pass = 0; pass < 3; ++pass) {
        for (int j = a; j <= b; ++j) {
            float& l = s.cols[static_cast<size_t>(j)];
            float& r = s.cols[static_cast<size_t>(j + 1)];
            const float d = l - r;
            if (d > 0.8f) { const float m = (d - 0.8f) * 0.5f; l -= m; r += m; }
            else if (d < -0.8f) { const float m = (-d - 0.8f) * 0.5f; l += m; r -= m; }
        }
    }
    for (int j = a; j <= b + 1; ++j) s.cols[static_cast<size_t>(j)] = std::min(s.cols[static_cast<size_t>(j)], Cap(n, j));
}

// A quick swipe of the pointer through settled snow brushes it off
void Field::Brush(float dt) {
    for (auto& s : m_surfaces) {
        if (m_ptr.x < s.x0 - 16.0f || m_ptr.x > s.x1 + 16.0f) continue;
        const int n = static_cast<int>(s.cols.size());
        const int i0 = std::max(0, static_cast<int>(std::floor((m_ptr.x - 16.0f - s.x0) / s.colW)));
        const int i1 = std::min(n - 1, static_cast<int>(std::floor((m_ptr.x + 16.0f - s.x0) / s.colW)));
        for (int i = i0; i <= i1; ++i) {
            float& c = s.cols[static_cast<size_t>(i)];
            const float top = s.drawTop - c;
            if (std::fabs(m_ptr.y - top) > 12.0f) continue;
            // strong enough that a swipe or two clears a row (a scrape that only thins it reads as nothing happening)
            const float take = std::min(c, std::min(1.0f, m_ptr.speed / 600.0f) * 36.0f * dt);
            if (take < 0.02f) continue;
            c -= take;
            if (Rand() < 0.55f) {
                AddPuff(s.x0 + (static_cast<float>(i) + 0.5f) * s.colW, top - 1.0f, m_ptr.vx * 0.3f + (Rand() - 0.5f) * 50.0f,
                        -50.0f - Rand() * 80.0f + m_ptr.vy * 0.15f, 0.9f + Rand() * 0.7f);
            }
        }
    }
}

void Field::Spill(Surface& s, float dy) {
    const float frac = std::min(0.4f, std::fabs(dy) / 260.0f + 0.06f);
    const bool rising = dy < 0;
    for (size_t i = 0; i < s.cols.size(); ++i) {
        const float take = s.cols[i] * frac;
        if (take <= 0.05f) continue;
        s.cols[i] -= take;
        if (Rand() < take * 0.9f) {
            AddPuff(s.x0 + (static_cast<float>(i) + 0.5f) * s.colW, s.drawTop - s.cols[i] - 1.0f, (Rand() - 0.5f) * 40.0f,
                    rising ? -20.0f - Rand() * 50.0f : Rand() * 30.0f, 0.9f + Rand() * 0.6f);
        }
    }
}

void Field::PopSurface(Surface& s, float dirx, float power) {
    for (size_t i = 0; i < s.cols.size(); ++i) {
        const float take = s.cols[i] * power;
        if (take <= 0.05f) continue;
        s.cols[i] -= take;
        const int m = std::min(3, static_cast<int>(std::ceil(take)));
        for (int j = 0; j < m; ++j) {
            AddPuff(s.x0 + (static_cast<float>(i) + Rand()) * s.colW, s.drawTop - s.cols[i] - 1.0f - Rand() * take,
                    dirx * (60.0f + Rand() * 80.0f) + (Rand() - 0.5f) * 50.0f, -70.0f - Rand() * 110.0f, 0.9f + Rand() * 0.8f);
        }
    }
}

void Field::Gust(float x, float y, float dirx, float power) {
    for (auto& f : m_flakes) {
        const float dx = f.x - x, dy = f.y - y, d = std::hypot(dx, dy);
        if (d > kGustRadius || d < 0.5f) continue;
        const float k = (1.0f - d / kGustRadius) * (f.layer == 0 ? 0.4f : 1.0f) * power;
        f.vx += dirx * 140.0f * k + (dx / d) * 70.0f * k;
        f.vy += (dy / d) * 50.0f * k - 45.0f * k;
    }
    for (auto& s : m_surfaces) {
        if (std::fabs(s.drawTop - y) > 70.0f || x < s.x0 - 30.0f || x > s.x1 + 30.0f) continue;
        const int n = static_cast<int>(s.cols.size());
        const int i0 = std::max(0, static_cast<int>(std::floor((x - 30.0f - s.x0) / s.colW)));
        const int i1 = std::min(n - 1, static_cast<int>(std::floor((x + 30.0f - s.x0) / s.colW)));
        for (int i = i0; i <= i1; ++i) {
            const float k = 1.0f - std::fabs(s.x0 + (static_cast<float>(i) + 0.5f) * s.colW - x) / 30.0f;
            float& c = s.cols[static_cast<size_t>(i)];
            const float take = c * 0.22f * std::max(0.0f, k) * power;
            if (take < 0.03f) continue;
            c -= take;
            if (Rand() < take * 1.6f) {
                AddPuff(s.x0 + (static_cast<float>(i) + 0.5f) * s.colW, s.drawTop - c - 1.0f, dirx * (50.0f + Rand() * 70.0f),
                        -40.0f - Rand() * 70.0f, 0.7f + Rand() * 0.6f);
            }
        }
    }
}

// ---- Input ----------------------------------------------------------------------------------

void Field::PointerMove(float x, float y, double now) {
    if (m_ptr.on) {
        const float d = static_cast<float>(std::max(0.008, now - m_ptr.t));
        m_ptr.vx = std::clamp(m_ptr.vx * 0.5f + ((x - m_ptr.x) / d) * 0.5f, -2500.0f, 2500.0f);
        m_ptr.vy = std::clamp(m_ptr.vy * 0.5f + ((y - m_ptr.y) / d) * 0.5f, -2500.0f, 2500.0f);
    } else {
        m_ptr = {};
        m_ptr.on = true;
    }
    m_ptr.x = x;
    m_ptr.y = y;
    m_ptr.t = now;
}

void Field::PointerLeave() { m_ptr.on = false; }

void Field::Typed(int dir, double now) {
    // Fast typing builds up: keys under 160 ms apart blow harder, up to 2.2x
    m_combo = now - m_lastKey < 0.16 ? std::min(2.2f, m_combo + 0.25f) : 1.0f;
    m_lastKey = now;
    const float x = m_hasCaret ? m_caretX : m_w * 0.3f, y = m_hasCaret ? m_caretY : 30.0f;
    const float d = dir < 0 ? -1.0f : 1.0f;
    Gust(x + 6.0f * d, y, d, m_combo);
}

static bool SameKey(const std::wstring& cap, const std::wstring& key) {
    if (cap == key) return true;
    // "↵ / yes", "Esc / no": a keycap may carry a word after the key
    return cap.size() > key.size() + 1 && cap.compare(0, key.size(), key) == 0 && cap[key.size()] == L' ';
}

void Field::PressKey(const std::wstring& keyName, float dirx, float power) {
    if (keyName.empty()) return;
    for (auto& s : m_surfaces) if (!s.keyName.empty() && SameKey(s.keyName, keyName)) PopSurface(s, dirx, power);
}

void Field::Pop(const std::wstring& key, float dirx, float power) {
    for (auto& s : m_surfaces) if (s.key == key) PopSurface(s, dirx, power);
}

void Field::Sweep() {
    const float x0 = m_hasCaret ? m_caretX : m_w * 0.5f, y = m_hasCaret ? m_caretY : 30.0f;
    for (float x = x0; x > 80.0f; x -= 40.0f) Gust(x, y, -1.0f, 1.2f);
}

void Field::Stick(float x, float y) {
    m_stickX = std::clamp(x, -1.0f, 1.0f);
    m_stickY = std::clamp(y, -1.0f, 1.0f);
}

void Field::DropAll() {
    for (auto& s : m_surfaces) PopSurface(s, (Rand() - 0.5f) * 2.0f, 1.0f);
    m_parked.clear();
}

void Field::StopMotion() {
    m_flakes.clear();
    m_puffs.clear();
    m_started = false;   // the next start fills the window at once instead of waiting for flakes from the top
    m_ptr = {};
    m_last = -1;
}

void Field::Clear() {
    m_flakes.clear();
    m_puffs.clear();
    m_surfaces.clear();
    m_layout.clear();
    m_parked.clear();
    m_started = false;
    m_ptr = {};
    m_stickX = m_stickY = 0;
}

} // namespace Wincast::UI::Snow
