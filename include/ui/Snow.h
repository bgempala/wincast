#pragma once

// Snow for the Christmas themes: flakes fall over the window, settle on the tops of rows, keycaps, switches and cards,
// and answer the mouse, typing and moving between options (most people never touch the mouse in a launcher).
// This is the physics only, in window DIPs, with no drawing and no Windows calls: it is unit-tested and costs nothing
// while a Christmas theme isn't showing. The Renderer lists the surfaces while it draws and draws the result;
// MainWindow feeds the time and the input.
//
// Footprint: a few hundred flakes and puffs and one float per 3 DIPs of surface, about 20 KB in all.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace Wincast::UI::Snow {

enum class Amount { Light, Medium, Heavy };
int FlakeCount(Amount amount);                       // 45 / 95 / 160
Amount AmountFromName(const std::wstring& name);     // "light" / "medium" / "heavy" (anything else: medium)

struct Flake {
    float x = 0, y = 0, vx = 0, vy = 0;
    float r = 1;            // radius
    float wobble = 1;       // sway speed
    float phase = 0;
    float sway = 8;         // sway strength
    uint8_t layer = 1;      // 0 far (never settles, faint), 1 middle, 2 near
};

struct Puff {               // a bit of settled snow knocked loose: flies off and falls
    float x = 0, y = 0, vx = 0, vy = 0, r = 1, life = 1;
};

struct Surface {
    std::wstring key;       // the same key from one layout to the next carries the snow: "sel" moves with the selection
    std::wstring keyName;   // a keycap's key ("↵", "Tab", "K"): pressing that key knocks its snow off
    int state = 0;          // a control's value: when it changes (a switch flips, a choice moves) the snow jumps off
    float x0 = 0, x1 = 0;   // the span snow can lie on
    float top = 0;          // where the surface is now
    float drawTop = 0;      // where its snow is drawn: eases after the surface when it moves, so the snow rides along
    float colW = 3;
    std::vector<float> cols;   // snow height per column
    float MaxHeight() const;
};

class Field {
public:
    static constexpr float kColW = 3.0f;    // DIPs per snow column
    static constexpr float kMaxH = 7.0f;    // the deepest snow gets on a surface

    explicit Field(uint32_t seed = 0x5EED1234u);

    // ---- Layout: between these two calls the Renderer lists everything snow can sit on, as it draws it
    void BeginLayout(float width, float height);
    void AddSurface(const std::wstring& key, float left, float right, float top, const std::wstring& keyName = {}, int state = 0);
    void EndLayout();
    bool InLayout() const { return m_inLayout; }
    void SetCaret(float x, float y) { m_caretX = x; m_caretY = y; m_hasCaret = true; }   // where typing happens

    // ---- Time: now in seconds (any clock); flakes: how many should be falling; settle: snow may land
    void Step(double now, int flakes, bool settle);

    // ---- Input
    void PointerMove(float x, float y, double now);
    void PointerLeave();
    void Typed(int dir, double now);                                        // +1 a character, -1 Backspace: wind from the caret
    void PressKey(const std::wstring& keyName, float dirx = 0.0f, float power = 1.0f);   // keycaps showing this key shake off their snow
    void Pop(const std::wstring& key, float dirx, float power);           // one surface's snow jumps off
    void Sweep();                                                          // Esc cleared the search: wind along the search line
    void Stick(float x, float y);                                          // a controller stick (-1..1): steady wind while held
    void DropAll();                                                        // snow turned off: everything slides off
    void StopMotion();                                                     // hidden or no animation: flakes and puffs go, settled snow stays
    void Clear();                                                          // forget everything (a theme without snow)

    // ---- For drawing and tests
    const std::vector<Flake>& Flakes() const { return m_flakes; }
    const std::vector<Puff>& Puffs() const { return m_puffs; }
    const std::vector<Surface>& Surfaces() const { return m_surfaces; }
    const Surface* Find(const std::wstring& key) const;
    float Time() const { return m_time; }
    float Width() const { return m_w; }
    float Height() const { return m_h; }

    static float Cap(int n, int i);   // how deep snow can get at column i of n (rounded ends)

private:
    struct Pointer { bool on = false; float x = 0, y = 0, vx = 0, vy = 0, speed = 0; double t = 0; };

    float Rand();
    Flake Spawn(bool anywhere);
    void AddPuff(float x, float y, float vx, float vy, float life);
    void Push(Flake& f, float dt);
    bool Land(const Flake& f, float prevY);
    void Relax(Surface& s, int i);
    void Brush(float dt);
    void Spill(Surface& s, float dy);
    void PopSurface(Surface& s, float dirx, float power);
    void Gust(float x, float y, float dirx, float power);
    static void Resample(std::vector<float>& cols, int n);

    uint32_t m_rng;
    float m_w = 0, m_h = 0;
    float m_time = 0;
    double m_last = -1;
    bool m_started = false;
    bool m_inLayout = false;
    float m_caretX = 0, m_caretY = 0;
    bool m_hasCaret = false;
    float m_combo = 1;
    double m_lastKey = -10;
    float m_stickX = 0, m_stickY = 0;
    Pointer m_ptr;
    std::vector<Flake> m_flakes;
    std::vector<Puff> m_puffs;
    std::vector<Surface> m_surfaces;
    std::vector<Surface> m_layout;                                    // being listed
    std::vector<std::pair<std::wstring, std::vector<float>>> m_parked; // surfaces out of view keep their snow for when they're back
};

} // namespace Wincast::UI::Snow
