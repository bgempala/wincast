#include "engine/PadEngine.h"
#include "engine/Actions.h"
#include "engine/GameDetect.h"
#include "engine/PadInput.h"
#include "engine/PadMacros.h"
#include "engine/PadHop.h"
#include "engine/PadHaptics.h"
#include "engine/PadKeyboard.h"
#include "engine/PadHid.h"
#include "engine/Automation.h"
#include "Config.h"
#include "utils/Log.h"
#include "utils/StringUtil.h"
#include <cfgmgr32.h>
#include <initguid.h>
#include <algorithm>
#include <cmath>
#include <atomic>
#include <array>
#include "utils/JsonUtil.h"
#include <deque>
#include <mutex>
#include <thread>

#pragma comment(lib, "cfgmgr32.lib")

namespace Wincast::Engine::PadEngine {

namespace {

// {EC87F1E3-C13B-4100-B5F7-8B84D54260CB}: the XUSB interface every Xbox-style (XInput) controller exposes
DEFINE_GUID(kXusbInterface, 0xEC87F1E3, 0xC13B, 0x4100, 0xB5, 0xF7, 0x8B, 0x84, 0xD5, 0x42, 0x60, 0xCB);

// ---- XInput, loaded only while a controller is connected ----
struct XGamepad { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
struct XState { DWORD packet; XGamepad pad; };
struct XVibration { WORD left, right; };
struct XBattery { BYTE type, level; };
using GetStateFn = DWORD(WINAPI*)(DWORD, XState*);
using SetStateFn = DWORD(WINAPI*)(DWORD, XVibration*);
using BatteryFn = DWORD(WINAPI*)(DWORD, BYTE, XBattery*);

struct XInput {
    HMODULE dll = nullptr;
    GetStateFn getState = nullptr;
    SetStateFn setState = nullptr;
    BatteryFn battery = nullptr;
    bool Load() {
        if (dll) return true;
        dll = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return false;
        // ordinal 100 is XInputGetStateEx, which also reports the Home button
        getState = reinterpret_cast<GetStateFn>(GetProcAddress(dll, reinterpret_cast<LPCSTR>(100)));
        if (!getState) getState = reinterpret_cast<GetStateFn>(GetProcAddress(dll, "XInputGetState"));
        setState = reinterpret_cast<SetStateFn>(GetProcAddress(dll, "XInputSetState"));
        battery = reinterpret_cast<BatteryFn>(GetProcAddress(dll, "XInputGetBatteryInformation"));
        if (!getState) { Unload(); return false; }
        return true;
    }
    void Unload() {
        if (dll) FreeLibrary(dll);
        dll = nullptr;
        getState = nullptr;
        setState = nullptr;
        battery = nullptr;
    }
};

struct Settings {
    Pad::Mode mode = Pad::Mode::Ask;
    bool gameAside = true;
    GameDetect::Lists lists;
    double pointerPxPerSec = 1320;
    double curve = 2.0;
    double scrollNotchesPerSec = 10;
    double deadzone = 0.18;
    uint32_t holdMs = 450;
    uint32_t hintMs = 300;
    bool rumble = true;
    int haptics = 2;
    int idleMinutes = 10;
    bool practiceDone = true;
    std::array<int, Pad::kLayerCount> layerUses{};
    bool dpadLockout = true;
    bool deadzoneAuto = true;
    bool kinetic = true;
    double rampBoost = 1.0;
    uint32_t paddle[2] = { 0, 0 };
    std::vector<Pad::Macros::Macro> macros;
    int wheelSlices = 8;
    std::vector<Pad::Profile> customProfiles;
    Pad::Overrides overrides;
    Pad::MapChoice mapChoice;             // the full or basic map, and the video remote / slide clicker
    uint32_t wheelButton = Pad::View;     // held to show the wheel
    bool wheelPickA = false;              // A runs the slice (else letting go of the wheel button)
    bool hintsAlways = true;              // the layer card shows after the delay even with other buttons down
};

enum class Command { AnswerYes, AnswerAlways, AnswerNotNow, Lock, Unlock, Wake, Config };

HWND g_notify = nullptr;
UINT g_message = 0;
std::mutex g_lock;                  // guards g_settings, g_commands, g_thread
Settings g_settings;
std::deque<Command> g_commands;
std::thread g_thread;
std::atomic<bool> g_running{ false };
std::atomic<bool> g_stop{ false };
std::atomic<bool> g_capture{ false };
std::atomic<bool> g_live{ false };
std::atomic<bool> g_rawCapture{ false };
std::atomic<bool> g_macroRunning{ false };
std::atomic<bool> g_macroCancel{ false };
std::atomic<int> g_extCue{ -1 };
std::atomic<bool> g_hid{ false };          // the pad in use is read over HID
std::atomic<bool> g_hidBluetooth{ false };
std::atomic<int> g_hidKind{ 0 };          // a cue asked for from another thread
std::atomic<bool> g_practiceRequest{ false };
std::atomic<bool> g_confirmPending{ false };
std::atomic<bool> g_locked{ false };
std::atomic<uint64_t> g_lastInput{ 0 };
std::atomic<int> g_slot{ -1 };
std::atomic<int> g_batteryType{ 0 };
std::atomic<int> g_batteryLevel{ 0 };
std::atomic<int> g_state{ 0 };
std::atomic<uint32_t> g_held{ 0 };
std::atomic<int> g_reachLeft{ 0 }, g_reachRight{ 0 };   // how far each stick reaches, in % (diagnostics)
std::atomic<int> g_autoDeadzone{ 0 };   // the measured dead zone in %, 0 = not measured yet
HANDLE g_wakeEvent = nullptr;
std::mutex g_diagLock;
std::wstring g_diag;                // "in front resolve, profile resolve, game no, elevated no"

void Post(UiEvent ev) {
    if (!g_notify) return;
    auto* heap = new UiEvent(std::move(ev));
    if (!PostMessageW(g_notify, g_message, reinterpret_cast<WPARAM>(heap), 0)) delete heap;
}

void PostToast(const std::wstring& text) {
    if (text.empty()) return;
    UiEvent ev;
    ev.kind = UiEvent::Kind::Toast;
    ev.text = text;
    Post(std::move(ev));
}

Settings ReadSettings() {
    const auto& c = ConfigManager::Instance().GetConfig();
    Settings s;
    s.mode = Pad::ModeFromId(c.controllerMode);
    s.gameAside = c.controllerGameAside;
    s.lists.never = c.controllerNeverApps;
    s.pointerPxPerSec = 300.0 + std::clamp(c.controllerPointerSpeed, 1, 10) * 170.0;
    s.curve = 1.0 + std::clamp(c.controllerAccel, 1, 10) * 0.2;
    s.scrollNotchesPerSec = std::clamp(c.controllerScrollSpeed, 1, 10) * 2.5;
    s.deadzone = std::clamp(c.controllerDeadzone, 5, 40) / 100.0;
    s.holdMs = static_cast<uint32_t>(std::clamp(c.controllerHoldMs, 250, 1000));
    s.hintMs = static_cast<uint32_t>(std::clamp(c.controllerHintMs, 0, 2000));
    s.rumble = c.controllerHaptics > 0;
    s.haptics = c.controllerHaptics;
    s.idleMinutes = c.controllerIdleMinutes;
    s.practiceDone = c.controllerPracticeDone;
    s.lists.always = c.controllerAlwaysApps;
    if (auto st = Util::JsonValue::parse(c.controllerStatsJson); st && st->is_object()) {
        for (int l = 0; l < Pad::kLayerCount; ++l) {
            const std::string key = Util::ToUtf8(Pad::LayerId(static_cast<Pad::Layer>(l)));
            if (st->contains(key) && (*st)[key].is_number()) s.layerUses[static_cast<size_t>(l)] = (*st)[key].as_int(0);
        }
    }
    s.dpadLockout = c.controllerDpadLockout;
    s.deadzoneAuto = c.controllerDeadzoneAuto;
    s.kinetic = c.controllerKinetic;
    s.rampBoost = std::clamp(c.controllerAccel, 1, 10) / 10.0;   // Accel 10 = up to twice as fast after a moment
    s.overrides = Pad::ParseOverrides(c.controllerBindingsJson);
    s.paddle[0] = Pad::ButtonsFromIds(c.controllerPaddleLeft) & 0xFFFF;
    s.paddle[1] = Pad::ButtonsFromIds(c.controllerPaddleRight) & 0xFFFF;
    s.macros = Pad::Macros::Parse(c.controllerMacrosJson);
    s.wheelSlices = c.controllerWheelSlices;
    s.customProfiles = Pad::ParseCustomProfiles(c.controllerProfilesJson);
    s.mapChoice = { c.controllerFullMap, c.controllerVideoRemote, c.controllerSlideClicker };
    s.wheelButton = Pad::WheelButtonFromId(c.controllerWheelButton);
    Pad::SetWheelButton(s.wheelButton);   // also for Settings and the hint panel, before the reading thread applies it
    s.wheelPickA = c.controllerWheelPickA;
    s.hintsAlways = c.controllerHintsAlways;
    std::vector<std::pair<std::wstring, std::wstring>> names;
    for (const auto& m : s.macros) names.emplace_back(m.id, m.name);
    Actions::SetMacroNames(names);   // titles in Settings, hints and the wheel
    return s;
}

void PushCommand(Command c) {
    {
        std::lock_guard g(g_lock);
        g_commands.push_back(c);
    }
    if (g_wakeEvent) SetEvent(g_wakeEvent);
}

bool ProcessIsElevated(DWORD pid) {
    bool elevated = false;
    if (HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        HANDLE token = nullptr;
        if (OpenProcessToken(proc, TOKEN_QUERY, &token)) {
            TOKEN_ELEVATION te = {};
            DWORD len = 0;
            if (GetTokenInformation(token, TokenElevation, &te, sizeof(te), &len)) elevated = te.TokenIsElevated != 0;
            CloseHandle(token);
        } else if (GetLastError() == ERROR_ACCESS_DENIED) {
            elevated = true;   // can't even look: it runs above us
        }
        CloseHandle(proc);
    }
    return elevated;
}

// PowerPoint's slide show window
bool IsSlideShow(HWND hwnd) {
    wchar_t cls[64] = {};
    return hwnd && GetClassNameW(hwnd, cls, 64) && wcscmp(cls, L"screenClass") == 0;
}

// A video full screen: a browser or a player whose window covers its whole monitor
bool IsMediaFullScreen(HWND hwnd, const std::wstring& exe) {
    static const wchar_t* const kPlayers[] = { L"chrome", L"msedge", L"firefox", L"brave", L"opera", L"vivaldi", L"arc", L"vlc", L"mpv",
                                               L"mpc-hc64", L"mpc-hc", L"mpc-be64", L"potplayermini64", L"potplayer", L"wmplayer",
                                               L"video.ui", L"microsoft.media.player", L"applicationframehost", L"plex", L"kodi" };
    bool player = false;
    for (const wchar_t* p : kPlayers) if (exe == p) player = true;
    if (!player || !hwnd) return false;
    RECT wr;
    if (!GetWindowRect(hwnd, &wr)) return false;
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return false;
    // exactly the monitor: a maximized browser (all of the screen when the taskbar hides itself) is not a video
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const Pad::ScreenRect w{ wr.left, wr.top, wr.right, wr.bottom };
    const Pad::ScreenRect m{ mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom };
    return Pad::IsFullScreenWindow(w, m, IsZoomed(hwnd) != FALSE, (style & WS_CAPTION) == WS_CAPTION);
}

// Nothing in front: a window closed under the pointer (Explorer's close button) and Windows gave the focus to no
// one, so every key the pad sends goes nowhere until Alt+Tab. Give the focus to the window under the pointer, or the
// desktop, before the key goes out.
void EnsureForeground() {
    if (GetForegroundWindow()) return;
    POINT pt{};
    HWND w = GetCursorPos(&pt) ? WindowFromPoint(pt) : nullptr;
    if (w) w = GetAncestor(w, GA_ROOT);
    if (!w || !IsWindowVisible(w)) w = FindWindowW(L"Progman", nullptr);
    if (!w) return;
    const bool ok = Engine::Automation::BringToForeground(w);
    Log::Info("pad", std::wstring(L"nothing was in front: focus to ") + (Engine::Automation::AppOfWindow(w).empty() ? L"(unknown)" : Engine::Automation::AppOfWindow(w)) +
                         (ok ? L"" : L" (refused)"));
}

bool SelfElevated() {
    static const bool self = ProcessIsElevated(GetCurrentProcessId());
    return self;
}

// ---- The reading thread ----

class Runner {
public:
    void Run();

private:
    void ApplySettings(const Settings& s);
    void HandleCommands(uint64_t now);
    void ApplyEffects(const Pad::Effects& e);
    void CheckForeground(uint64_t now);
    void OnEvent(const Pad::Event& e, uint64_t now);
    // oneShot: the button is already up (a tap): the action runs once and lets go at once (no held keys or mouse
    // buttons, no repeating, no Alt held open)
    void RunAction(const std::wstring& id, uint32_t button, bool down, bool fromRepeat = false, bool oneShot = false);
    void ReleaseHeld(uint32_t button);
    void Sticks(const Pad::Frame& f, double dt, uint64_t now);
    void Repeats(uint64_t now);
    void Hints(uint64_t now);
    void LeaveActive();
    void HideWheel();
    void Rumble(uint16_t strength, int ms);
    void UpdateStatus();

    XInput m_x;
    Pad::Hid::Device m_hid;     // a PlayStation / Switch Pro pad (when no Xbox-style one is there)
    Settings m_s;
    Pad::Processor m_input;
    Pad::Map m_map;
    Pad::Session m_session;
    Actions::AltTabSession m_altTab;
    int m_slot = -1;
    std::wstring m_app = L"global";     // the app profile in front
    HWND m_fg = nullptr;
    bool m_fgIsWincast = false;
    bool m_elevatedNoted = false;
    uint64_t m_fgCheckedAt = 0;

    struct HeldAction { uint32_t button; std::wstring action; };
    std::vector<HeldAction> m_heldActions;     // Held actions waiting for their button to come up
    struct Repeat { uint32_t button; std::wstring action; uint64_t next; uint32_t interval; };
    std::vector<Repeat> m_repeats;

    Pad::Carry m_pointerCarry, m_scrollCarry;
    uint32_t m_leftDir = 0, m_rightDir = 0;     // stick directions acting as arrows / select / volume
    uint64_t m_leftNext = 0, m_rightNext = 0;
    bool m_throwArmed = true;
    int m_shuttle = 0;                           // Resolve: -3..3 (J / K / L presses)
    int m_wedge = -1;
    bool m_wheelShown = false;
    bool m_wheelPicked = false;                  // A ran a slice: the wheel stays closed until its key is let go
    int m_wheelPosted = -2;                      // the wedge last sent to the overlay (-2 = none sent)
    Pad::Layer m_hintLayer = Pad::Layer::Point;
    bool m_hintShown = false;
    uint64_t m_layerSince = 0;
    Pad::Layer m_lastLayer = Pad::Layer::Point;
    uint64_t m_rumbleUntil = 0;
    uint32_t m_lastLive = 0xFFFFFFFF;
    std::wstring m_lastDiag;                     // the last "in front" line written to the log
    // vibration
    Pad::Haptics::Player m_haptic;
    int m_motorOffResends = 0;
    void Cue(Pad::Haptics::Cue cue, uint64_t now = 0);
    bool m_batteryWarned = false;
    bool m_atEdge = false;
    bool m_precise = false;
    bool m_macroWasRunning = false;
    // hints learn how well you know each layer
    std::array<int, Pad::kLayerCount> m_layerUses{};
    int m_usesSinceSave = 0;
    // the one-minute practice: -1 = not running
    int m_practice = -1;
    double m_practiceAmount = 0.0;
    void PracticeShow();
    void PracticeAdvance();
    void PracticeEnd(bool done);
    // a game Wincast stepped aside for: A within 4 s says it isn't one
    std::wstring m_asideExe;
    uint64_t m_asideAt = 0;
    uint64_t m_controlSince = 0;
    // the controller keyboard
    bool m_keyboard = false;
    int m_kbGroup = 0;
    bool m_kbSymbols = false;
    bool m_kbShift = false;
    uint32_t m_kbFlick = 0;
    Pad::Keyboard::Typing m_typing;
    void KeyboardOpen();
    void KeyboardClose();
    void KeyboardPost();
    void KeyboardType(const std::wstring& text);
    bool KeyboardEvent(const Pad::Event& e, uint64_t now);
    void KeyboardSticks(const Pad::Frame& f, const Pad::Vec& left, const Pad::Vec& right, uint64_t now);
    bool m_caretSeen = false;
    std::vector<std::wstring> m_kbHinted;        // apps already told about the keyboard
    // window switcher (Wincast's own, replacing Alt+Tab) and hopping between buttons
    bool m_switcher = false;
    uint32_t m_hopDir = 0;
    void SwitcherStep(int dir);
    void SwitcherEnd(bool commit);
    // feel
    Pad::RestCalibrator m_restLeft, m_restRight;
    Pad::ReachMeter m_reachLeft, m_reachRight;
    uint64_t m_fullTiltSince = 0;                // the left stick at full tilt since (0 = not)
    Pad::Vec m_coast;                            // kinetic scrolling speed (notches/s), 0 = not coasting
    Pad::Vec m_lastScroll;                       // the right stick's scroll vector last tick
    uint64_t m_fastScrollAt = 0;                 // when it was last pushed hard
    uint32_t m_layerClickTrigger = 0;            // RT / LT when they click in the layer in front
    uint64_t m_fgStateAt = 0;
    HWND m_lastStateFg = nullptr;
    // Blender-style middle-drag with the right stick (orbit; with Shift: pan)
    bool m_dragging = false;
    bool m_dragShift = false;
    POINT m_dragOrigin = {};
    Pad::Carry m_dragCarry;
    void EndDrag();
    // Resolve: the right stick's up / down zooms the timeline
    uint32_t m_zoomDir = 0;
    uint64_t m_zoomNext = 0;
    bool m_rawActive = false;                    // paddle setup: a press is being recorded
    uint32_t m_rawFirst = 0, m_rawUnion = 0;
    double Deadzone(bool left) const;
};

void Runner::SwitcherStep(int dir) {
    Cue(Pad::Haptics::Cue::Detent);
    UiEvent ev;
    ev.kind = UiEvent::Kind::Switcher;
    ev.action = m_switcher ? L"step" : L"open";
    ev.value = dir;
    m_switcher = true;
    Post(std::move(ev));
}

void Runner::SwitcherEnd(bool commit) {
    if (!m_switcher) return;
    m_switcher = false;
    Cue(commit ? Pad::Haptics::Cue::Choose : Pad::Haptics::Cue::Cancel);
    UiEvent ev;
    ev.kind = UiEvent::Kind::Switcher;
    ev.action = commit ? L"commit" : L"cancel";
    Post(std::move(ev));
}

namespace {
const wchar_t* const kPracticeSteps[] = {
    L"Move the pointer with the left stick",
    L"Click with RT (the right trigger)",
    L"Scroll with the right stick",
    L"Hold RB: a panel shows what the buttons do",
    L"Hold View (or your wheel button), push the right stick to a slice, let go",
};
constexpr int kPracticeCount = 5;
} // namespace

void Runner::PracticeShow() {
    UiEvent ev;
    ev.kind = UiEvent::Kind::Practice;
    ev.value = m_practice;
    ev.buttons = kPracticeCount;
    ev.text = m_practice >= 0 && m_practice < kPracticeCount ? kPracticeSteps[m_practice] : L"";
    Post(std::move(ev));
}

void Runner::PracticeAdvance() {
    if (m_practice < 0) return;
    Cue(Pad::Haptics::Cue::PracticeStep);
    ++m_practice;
    m_practiceAmount = 0;
    if (m_practice >= kPracticeCount) { PracticeEnd(true); return; }
    PracticeShow();
}

void Runner::PracticeEnd(bool done) {
    if (m_practice < 0) return;
    m_practice = -1;
    m_s.practiceDone = true;
    UiEvent ev;
    ev.kind = UiEvent::Kind::Practice;
    ev.value = -1;
    Post(std::move(ev));
    UiEvent save;
    save.kind = UiEvent::Kind::Wincast;
    save.action = L"wincast_practice_done";
    save.value = 1;
    Post(std::move(save));
    PostToast(done ? L"You're set. Hold LB, RB or both any time to see what the buttons do" : L"Practice skipped: it's in Settings > Controller");
}

// ---- The controller keyboard ----

void Runner::KeyboardOpen() {
    m_keyboard = true;
    m_kbSymbols = false;
    m_kbShift = false;
    m_kbFlick = 0;
    m_typing.Clear();
    m_input.MarkUsed(m_input.Held());   // whatever opened it gives no taps
    Cue(Pad::Haptics::Cue::Choose);
    KeyboardPost();
}

void Runner::KeyboardClose() {
    if (!m_keyboard) return;
    m_keyboard = false;
    m_typing.Learn(m_typing.Word());
    m_typing.Clear();
    UiEvent ev;
    ev.kind = UiEvent::Kind::Keyboard;
    ev.action = L"hide";
    Post(std::move(ev));
}

void Runner::KeyboardPost() {
    UiEvent ev;
    ev.kind = UiEvent::Kind::Keyboard;
    ev.action = L"show";
    ev.value = m_kbGroup;
    ev.buttons = (m_kbShift ? 1u : 0u) | (m_kbSymbols ? 2u : 0u);
    for (const auto& s : m_typing.Suggest(3)) ev.text += s + L"\n";
    ev.app = m_typing.Word();
    Post(std::move(ev));
}

void Runner::KeyboardType(const std::wstring& text) {
    if (text.empty()) return;
    std::wstring err;
    Automation::TypeText(text, err);
    for (wchar_t c : text) m_typing.Typed(c);
    g_lastInput = GetTickCount64();
}

bool Runner::KeyboardEvent(const Pad::Event& e, uint64_t now) {
    using G = Pad::Gesture;
    if (e.gesture == G::Release || e.gesture == G::Tap || e.gesture == G::Hold) return true;   // presses only
    if (e.gesture != G::Press) return false;
    switch (e.button) {
        case Pad::A: KeyboardType(L" "); Cue(Pad::Haptics::Cue::KeyType, now); break;
        case Pad::B:
            Actions::KeyChord({ VK_BACK });
            m_typing.Backspace();
            Cue(Pad::Haptics::Cue::KeyType, now);
            break;
        case Pad::X: {
            const auto s = m_typing.Suggest(1);
            if (s.empty()) { Cue(Pad::Haptics::Cue::Refused, now); break; }
            const std::wstring word = m_typing.Word();
            KeyboardType(Pad::Keyboard::Completion(word, s[0]) + L" ");
            Cue(Pad::Haptics::Cue::KeyAccept, now);
            break;
        }
        case Pad::Y: m_kbSymbols = !m_kbSymbols; Cue(Pad::Haptics::Cue::Detent, now); break;
        case Pad::LB: case Pad::Left: Actions::KeyChord({ VK_LEFT }); m_typing.Clear(); break;
        case Pad::RB: case Pad::Right: Actions::KeyChord({ VK_RIGHT }); m_typing.Clear(); break;
        case Pad::Up: Actions::KeyChord({ VK_UP }); m_typing.Clear(); break;
        case Pad::Down: Actions::KeyChord({ VK_DOWN }); m_typing.Clear(); break;
        case Pad::LT: Actions::KeyChord({ VK_RETURN }); m_typing.Learn(m_typing.Word()); m_typing.Clear(); break;
        case Pad::Menu: case Pad::R3: case Pad::View: KeyboardClose(); m_input.MarkUsed(e.button); return true;
        default: break;
    }
    m_input.MarkUsed(e.button);
    KeyboardPost();
    return true;
}

void Runner::KeyboardSticks(const Pad::Frame& f, const Pad::Vec& left, const Pad::Vec& right, uint64_t now) {
    (void)left; (void)right;
    const Pad::Vec aimL = Pad::StickAim(f.lx, f.ly, Deadzone(true), m_reachLeft.Reach());
    const Pad::Vec aimR = Pad::StickAim(f.rx, f.ry, Deadzone(false), m_reachRight.Reach());
    bool changed = false;
    // RT held = capitals
    const bool shift = (m_input.Held() & Pad::RT) != 0;
    if (shift != m_kbShift) { m_kbShift = shift; changed = true; }
    // the left stick picks a group (it stays picked when the stick goes back, for one-thumb typing)
    const int sector = Pad::StickSector(aimL, 0.5);
    if (sector >= 0 && sector != m_kbGroup) {
        m_kbGroup = sector;
        Cue(Pad::Haptics::Cue::Detent, now);
        changed = true;
    }
    // a right-stick flick types that character of the group
    const uint32_t d = Pad::StickDirection(aimR, 0.6);
    if (!d) {
        if (Pad::StickDirection(aimR, 0.3) == 0) m_kbFlick = 0;
    } else if (!m_kbFlick) {
        m_kbFlick = d;
        const int dir = d == Pad::Up ? 0 : d == Pad::Right ? 1 : d == Pad::Down ? 2 : 3;
        const wchar_t c = Pad::Keyboard::Letter(m_kbGroup, dir, m_kbShift, m_kbSymbols);
        if (c) {
            KeyboardType(std::wstring(1, c));
            Cue(Pad::Haptics::Cue::KeyType, now);
            changed = true;
        }
    }
    if (changed) KeyboardPost();
}

void Runner::EndDrag() {
    if (!m_dragging) return;
    m_dragging = false;
    Actions::MouseButton(2, false);
    if (m_dragShift) Actions::KeyUp(VK_SHIFT);
    m_dragShift = false;
    SetCursorPos(m_dragOrigin.x, m_dragOrigin.y);
}

double Runner::Deadzone(bool left) const {
    if (!m_s.deadzoneAuto) return m_s.deadzone;
    const Pad::RestCalibrator& c = left ? m_restLeft : m_restRight;
    return c.Ready() ? c.Deadzone() : m_s.deadzone;
}

void Runner::ApplySettings(const Settings& s) {
    m_s = s;
    for (size_t i = 0; i < m_layerUses.size(); ++i) m_layerUses[i] = std::max(m_layerUses[i], s.layerUses[i]);
    Pad::InputSettings in;
    in.holdMs = s.holdMs;
    in.dpadLockout = s.dpadLockout;
    in.paddle[0] = s.paddle[0];
    in.paddle[1] = s.paddle[1];
    m_input.SetSettings(in);
    m_map.SetOverrides(s.overrides);
    m_map.Configure(s.customProfiles, s.mapChoice);
    Pad::SetWheelButton(s.wheelButton);
    m_fg = nullptr;   // pick the profile again (a new custom profile may apply to the app in front)
}

void Runner::Rumble(uint16_t strength, int ms) {
    (void)strength;
    (void)ms;
}

void Runner::Cue(Pad::Haptics::Cue cue, uint64_t now) {
    if (m_s.haptics <= 0) return;
    // quiet while a game has the controller (except the one cue saying so) and on a nearly empty battery
    if (m_session.Current() == Pad::State::SteppedAside && cue != Pad::Haptics::Cue::SteppedAside) return;
    if (m_batteryWarned && cue != Pad::Haptics::Cue::Battery) return;
    m_haptic.Play(cue, m_s.haptics, now ? now : GetTickCount64());
}

void Runner::UpdateStatus() {
    g_state = static_cast<int>(m_session.Current());
}

void Runner::LeaveActive() {
    for (const auto& h : m_heldActions) {
        if (Actions::IsWincastAction(h.action)) {
            UiEvent ev;
            ev.kind = UiEvent::Kind::Wincast;
            ev.action = h.action;
            ev.value = 0;
            Post(std::move(ev));
        }
    }
    m_heldActions.clear();
    m_repeats.clear();
    EndDrag();
    if (m_practice >= 0) PracticeEnd(false);
    if (m_keyboard) KeyboardClose();
    g_macroCancel = true;   // a running macro stops before its next step
    if (m_switcher) SwitcherEnd(false);
    m_altTab.End();
    Actions::ReleaseAll();
    m_input.MarkUsed(Pad::kAllButtons);
    m_pointerCarry.Clear();
    m_scrollCarry.Clear();
    m_leftDir = m_rightDir = 0;
    if (m_shuttle != 0) { Actions::KeyChord({ 'K' }); m_shuttle = 0; }
    if (m_hintShown) { m_hintShown = false; Post({ UiEvent::Kind::HideHints }); }
    if (m_wheelShown) HideWheel();
}

void Runner::ApplyEffects(const Pad::Effects& e) {
    const bool wasControlling = g_state == static_cast<int>(Pad::State::Active);
    if (e.releaseAll) LeaveActive();
    if (e.hideCard) {
        UiEvent ev;
        ev.kind = UiEvent::Kind::HideCard;
        ev.value = m_session.Current() == Pad::State::Active || m_session.Current() == Pad::State::SteppedAside ? 1 : 0;
        Post(std::move(ev));
    }
    if (e.showCard) Post({ UiEvent::Kind::ShowCard });
    if (e.saveAlways) {
        UiEvent ev;
        ev.kind = UiEvent::Kind::Wincast;
        ev.action = L"wincast_controller_always";
        ev.value = 1;
        Post(std::move(ev));
    }
    if (e.rumble) {
        const bool on = m_session.Controlling();
        Cue(on ? Pad::Haptics::Cue::ControlOn : Pad::Haptics::Cue::ControlOff);
        if (on) m_controlSince = GetTickCount64();
    }
    if (e.showCard) Cue(Pad::Haptics::Cue::Card);
    PostToast(e.toast);
    UpdateStatus();
    const bool controlling = m_session.Controlling();
    if (controlling != wasControlling) {
        Log::Info("pad", controlling ? L"controller control on" : L"controller control off");
        Post({ UiEvent::Kind::StateChanged });
    }
}

void Runner::HandleCommands(uint64_t now) {
    std::deque<Command> cmds;
    bool config = false;
    Settings s;
    {
        std::lock_guard g(g_lock);
        cmds.swap(g_commands);
        for (auto c : cmds) if (c == Command::Config) { config = true; s = g_settings; }
    }
    if (config) {
        const Pad::Mode before = m_s.mode;
        ApplySettings(s);
        if (s.mode != before) ApplyEffects(m_session.SetMode(s.mode));
    }
    for (auto c : cmds) {
        switch (c) {
            case Command::AnswerYes: ApplyEffects(m_session.AnswerCard(Pad::Answer::Yes)); if (!m_s.practiceDone && m_practice < 0) { m_practice = 0; m_practiceAmount = 0; PracticeShow(); } break;
            case Command::AnswerAlways: ApplyEffects(m_session.AnswerCard(Pad::Answer::Always)); if (!m_s.practiceDone && m_practice < 0) { m_practice = 0; m_practiceAmount = 0; PracticeShow(); } break;
            case Command::AnswerNotNow: ApplyEffects(m_session.AnswerCard(Pad::Answer::NotNow)); break;
            case Command::Lock: ApplyEffects(m_session.Locked(true)); break;
            case Command::Unlock: ApplyEffects(m_session.Locked(false)); break;
            case Command::Wake: if (m_s.mode != Pad::Mode::Off) ApplyEffects(m_session.Wake()); break;
            case Command::Config: break;
        }
    }
    (void)now;
}

void Runner::CheckForeground(uint64_t now) {
    if (now - m_fgCheckedAt < 250) return;
    m_fgCheckedAt = now;
    HWND fg = GetForegroundWindow();
    // the same window: look again once a second (a video going full screen changes the profile, not the window)
    if (fg == m_fg && now - m_fgStateAt < 1000) return;
    m_fgStateAt = now;
    m_fg = fg;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    m_fgIsWincast = pid == GetCurrentProcessId();
    auto sig = GameDetect::Gather(fg);
    std::wstring app = L"global";
    if (m_fgIsWincast) app = L"wincast";
    else if (m_map.FindProfile(L"slideshow") && IsSlideShow(fg)) app = L"slideshow";
    else if (m_map.FindProfile(L"media") && IsMediaFullScreen(fg, sig.exeName)) app = L"media";
    else if (const Pad::Profile* p = Pad::ProfileForApp(m_map.Profiles(), sig.exeName)) app = p->id;
    if (app != m_app) {
        // a different set of bindings: let go of what the old one held
        m_altTab.End();
        EndDrag();
        m_app = app;
    } else if (fg == m_lastStateFg && !m_lastDiag.empty()) {
        return;   // nothing changed for this window
    }
    m_lastStateFg = fg;
    if (m_session.Controlling() && !m_keyboard && !m_fgIsWincast) {
        GUITHREADINFO gti = { sizeof(gti) };
        const bool caret = GetGUIThreadInfo(GetWindowThreadProcessId(fg, nullptr), &gti) && gti.hwndCaret;
        if (caret && !m_caretSeen && !sig.exeName.empty() &&
            std::find(m_kbHinted.begin(), m_kbHinted.end(), sig.exeName) == m_kbHinted.end()) {
            m_kbHinted.push_back(sig.exeName);
            PostToast(L"A text box: hold R3 for the controller keyboard, or tap R3 to talk");
        }
        m_caretSeen = caret;
    }
    const bool game = m_s.gameAside && !m_fgIsWincast && GameDetect::IsGame(sig, m_s.lists);
    const bool wasAside = m_session.Current() == Pad::State::SteppedAside;
    Pad::Effects fx = m_session.GameInFront(game, game ? GameDetect::DisplayName(fg, sig) : std::wstring(), now);
    if (!wasAside && m_session.Current() == Pad::State::SteppedAside) {
        // stepped aside: one long soft buzz, then quiet; A in the next 4 s says it isn't a game
        Cue(Pad::Haptics::Cue::SteppedAside, now);
        m_asideExe = sig.exeName;
        m_asideAt = now;
        if (!fx.toast.empty()) fx.toast += L" \u00B7 not a game? Press A now";
    }
    ApplyEffects(fx);
    const bool elevated = pid && !m_fgIsWincast && !SelfElevated() && ProcessIsElevated(pid);
    // What the controller decided about the app in front: in the log when it changes (program name only), and in
    // Settings > Controller
    const std::wstring exe = m_fgIsWincast ? std::wstring(L"wincast") : (sig.exeName.empty() ? std::wstring(L"(none)") : sig.exeName);
    const std::wstring diag = L"in front " + exe + L", profile " + m_app + L", game " + (game ? L"yes" : L"no") +
                              L", elevated " + (elevated ? L"yes" : L"no");
    if (diag != m_lastDiag) {
        m_lastDiag = diag;
        Log::Info("pad", diag);
        std::lock_guard g(g_diagLock);
        g_diag = diag;
    }
    if (m_session.Controlling() && elevated) {
        if (!m_elevatedNoted) PostToast(L"Windows doesn't let Wincast control apps running as administrator");
        m_elevatedNoted = true;
    }
}

void Runner::ReleaseHeld(uint32_t button) {
    for (auto it = m_heldActions.begin(); it != m_heldActions.end();) {
        if (it->button == button) {
            const std::wstring action = it->action;
            it = m_heldActions.erase(it);
            RunAction(action, button, false);
        } else {
            ++it;
        }
    }
    m_repeats.erase(std::remove_if(m_repeats.begin(), m_repeats.end(), [button](const Repeat& r) { return r.button == button; }), m_repeats.end());
}

// Moving around rather than doing something: no tap (holding an arrow would buzz all the way)
bool IsNavigation(const std::wstring& id) {
    static const wchar_t* const kNav[] = { L"up", L"down", L"left", L"right", L"page_up", L"page_down", L"home", L"end", L"tab", L"shift_tab" };
    for (const wchar_t* n : kNav) if (id == n) return true;
    return id.rfind(L"scroll", 0) == 0 || id.rfind(L"select_", 0) == 0;
}

void Runner::RunAction(const std::wstring& id, uint32_t button, bool down, bool fromRepeat, bool oneShot) {
    if (id.empty()) return;
    g_lastInput = GetTickCount64();
    if (id == L"wincast_dwim" && !fromRepeat) Cue(down ? Pad::Haptics::Cue::VoiceStart : Pad::Haptics::Cue::VoiceStop);
    if (Actions::IsWincastAction(id)) {
        if (down && !fromRepeat && id != L"wincast_dwim") Cue(Pad::Haptics::Cue::Shortcut);   // a tap: it did something
        const Actions::Action* a = Actions::Find(id);
        if (oneShot && down && a && a->kind == Actions::Kind::Held) {
            // a Held Wincast action from a tap: press and let go
            UiEvent press;
            press.kind = UiEvent::Kind::Wincast;
            press.action = id;
            press.value = 1;
            Post(std::move(press));
            UiEvent release;
            release.kind = UiEvent::Kind::Wincast;
            release.action = id;
            release.value = 0;
            Post(std::move(release));
            return;
        }
        if (down && a && a->kind == Actions::Kind::Held && !fromRepeat) m_heldActions.push_back({ button, id });
        UiEvent ev;
        ev.kind = UiEvent::Kind::Wincast;
        ev.action = id;
        ev.value = down ? 1 : 0;
        Post(std::move(ev));
        return;
    }
    // a key with no window in front would be lost (clicks find their own window under the pointer)
    if (down && !fromRepeat && id.rfind(L"mouse_", 0) != 0 && id != L"right_click") EnsureForeground();
    if (id == L"pad_keyboard") {
        if (down) { if (m_keyboard) KeyboardClose(); else KeyboardOpen(); }
        return;
    }
    if (id.rfind(L"macro:", 0) == 0) {
        if (!down) return;
        const Pad::Macros::Macro* found = Pad::Macros::Find(m_s.macros, id.substr(6));
        if (!found || g_macroRunning.exchange(true)) return;   // one macro at a time
        g_macroCancel = false;
        Cue(Pad::Haptics::Cue::Shortcut);
        std::thread([macro = *found]() {
            Pad::Macros::Runner r;
            r.keys = [](const std::wstring& chord) { Actions::KeyChord(Actions::ParseChord(chord)); };
            r.type = [](const std::wstring& text) { std::wstring err; Automation::TypeText(text, err); };
            r.action = [](const std::wstring& a) {
                if (Actions::IsWincastAction(a)) {
                    UiEvent press;
                    press.kind = UiEvent::Kind::Wincast;
                    press.action = a;
                    press.value = 1;
                    Post(std::move(press));
                    UiEvent release = {};
                    release.kind = UiEvent::Kind::Wincast;
                    release.action = a;
                    release.value = 0;
                    Post(std::move(release));
                    return;
                }
                const Actions::Action* act = Actions::Find(a);
                Actions::Perform(a, true);
                if (act && act->kind == Actions::Kind::Held) Actions::Perform(a, false);
            };
            r.cancelled = []() { return g_macroCancel.load() || g_stop.load(); };
            Pad::Macros::Run(macro, r);
            g_macroRunning = false;
        }).detach();
        return;
    }
    if (id == L"alt_tab_next" || id == L"alt_tab_prev") {
        if (!down) return;
        if (oneShot || !(m_input.Held() & button)) {
            // nothing held to keep the switcher open: one quick Alt+Tab
            m_altTab.End();
            Actions::KeyChord({ VK_MENU, VK_TAB });   // a tap: back to the window used before (both directions)
            return;
        }
        SwitcherStep(id == L"alt_tab_next" ? 1 : -1);   // one step per press: holding doesn't spin through the windows
        return;
    }
    const Actions::Action* a = Actions::Find(id);
    if (a && a->kind == Actions::Kind::Held) {
        if (oneShot) {   // a held mouse button from a tap: a click
            if (down) { Actions::Perform(id, true); Actions::Perform(id, false); }
            return;
        }
        if (down) m_heldActions.push_back({ button, id });
        Actions::Perform(id, down);
        return;
    }
    if (!down) return;
    if (!Actions::Perform(id, true) && id.rfind(L"keys:", 0) == 0) { Cue(Pad::Haptics::Cue::Refused); return; }   // a refused chord
    if (m_app == L"resolve" && (id == L"left" || id == L"right")) Cue(Pad::Haptics::Cue::Jog);
    else if (id == L"volume_up" || id == L"volume_down" || id == L"brightness_up" || id == L"brightness_down") Cue(Pad::Haptics::Cue::Step);
    else if (!fromRepeat && !IsNavigation(id)) Cue(Pad::Haptics::Cue::Shortcut);   // a shortcut ran: one short tap (not plain arrows, scrolling or held repeats)
    if (a && a->kind == Actions::Kind::Repeat && !fromRepeat && !oneShot && (m_input.Held() & button)) {
        const uint32_t interval = (id == L"brightness_up" || id == L"brightness_down") ? 250 : (id.rfind(L"volume", 0) == 0 ? 90 : 55);
        m_repeats.push_back({ button, id, GetTickCount64() + 380, interval });
    }
}

void Runner::Repeats(uint64_t now) {
    for (auto& r : m_repeats) {
        if (now < r.next) continue;
        r.next = now + r.interval;
        RunAction(r.action, r.button, true, true);
    }
}

void Runner::OnEvent(const Pad::Event& e, uint64_t now) {
    using G = Pad::Gesture;
    if (g_rawCapture) return;   // Settings is recording what a paddle sends
    // Settings' "press a button" gets the buttons, nothing runs
    if (g_capture) {
        if (e.gesture == G::Press) {
            UiEvent ev;
            ev.kind = UiEvent::Kind::Capture;
            ev.buttons = e.button;
            Post(std::move(ev));
        }
        return;
    }
    if (e.gesture == G::Wake) {
        if (m_s.mode != Pad::Mode::Off) ApplyEffects(m_session.Wake());
        return;
    }
    if (m_session.CardVisible()) {
        if (e.gesture == G::Press) {
            if (e.button == Pad::A || e.button == Pad::Y) {
                ApplyEffects(m_session.AnswerCard(e.button == Pad::A ? Pad::Answer::Yes : Pad::Answer::Always));
                m_input.MarkUsed(e.button);
                if (!m_s.practiceDone && m_practice < 0) { m_practice = 0; m_practiceAmount = 0; PracticeShow(); }
            }
            else if (e.button == Pad::B) ApplyEffects(m_session.AnswerCard(Pad::Answer::NotNow));
        }
        return;
    }
    // "Stepped aside for X · not a game? press A": the user corrects the guess
    if (m_session.Current() == Pad::State::SteppedAside && e.gesture == G::Press && e.button == Pad::A && !m_asideExe.empty() &&
        now - m_asideAt < 4000) {
        UiEvent ev;
        ev.kind = UiEvent::Kind::Wincast;
        ev.action = L"wincast_not_a_game";
        ev.text = m_asideExe;
        ev.value = 1;
        Post(std::move(ev));
        m_asideExe.clear();
        return;
    }
    if (!m_session.Controlling()) return;

    // The controller keyboard has the buttons while it is open
    if (m_keyboard && KeyboardEvent(e, now)) return;

    // The practice: Menu skips it
    if (m_practice >= 0 && e.button == Pad::Menu && e.gesture == G::Press) { PracticeEnd(false); m_input.MarkUsed(Pad::Menu); return; }
    if (m_practice == 1 && e.gesture == G::Press && e.button == Pad::RT) PracticeAdvance();

    // An AI step waits for approval in Wincast: A must be held (a tap can't approve by accident)
    if (g_confirmPending && m_app == L"wincast" && e.button == Pad::A && Pad::LayerFor(e.held & ~Pad::A) == Pad::Layer::Point) {
        if (e.gesture == G::Press) { Cue(Pad::Haptics::Cue::ConfirmRamp, now); return; }
        if (e.gesture == G::Hold) { Actions::KeyChord({ VK_RETURN }); Cue(Pad::Haptics::Cue::Confirmed, now); return; }
        if (e.gesture == G::Tap) { PostToast(L"Hold A to approve"); Cue(Pad::Haptics::Cue::Cancel, now); return; }
        if (e.gesture == G::Release) return;
    }

    // While the window switcher is open, B closes it without switching (and does nothing else)
    if (m_switcher && e.gesture == G::Press && e.button == Pad::B) {
        SwitcherEnd(false);
        m_input.MarkUsed(Pad::B);
        return;
    }

    // Layer keys: leaving a layer ends what it held open (the window switcher), the wheel runs its wedge
    if (e.gesture == G::Release && (e.button & Pad::LayerButtons())) {
        if (e.button == Pad::LB) { m_altTab.End(); if (m_switcher) SwitcherEnd(true); }
        if (e.button == Pad::WheelButton()) {
            const int wedge = m_wedge;
            const bool run = m_wheelShown && !m_s.wheelPickA;   // with "pick with A", letting go only closes it
            if (m_wheelShown) HideWheel();
            m_wheelPicked = false;
            if (run && wedge >= 0) {
                Cue(Pad::Haptics::Cue::Choose, now);
                RunAction(m_map.Wedge(m_app, wedge), 0, true, false, true);   // one-shot: a held action presses and lets go
                if (m_practice == 4) PracticeAdvance();
            }
        }
    }

    if (e.gesture == G::Release) { ReleaseHeld(e.button); return; }

    // "Pick with A": A runs the slice the right stick points at, and the wheel closes
    if (e.gesture == G::Press && e.button == Pad::A && m_wheelShown && m_s.wheelPickA) {
        const int wedge = m_wedge;
        HideWheel();
        m_wheelPicked = true;
        m_input.MarkUsed(Pad::A | Pad::WheelButton());
        if (wedge >= 0) {
            Cue(Pad::Haptics::Cue::Choose, now);
            RunAction(m_map.Wedge(m_app, wedge), 0, true, false, true);
            if (m_practice == 4) PracticeAdvance();
        } else {
            Cue(Pad::Haptics::Cue::Refused, now);
        }
        return;
    }
    // the wheel key's own hold is the wheel, never its hold binding (R3 held = keyboard, when R3 isn't the wheel key)
    if (e.gesture == G::Hold && e.button == Pad::WheelButton()) return;

    // A layer key pressed while a mouse button is held down by another button: let the mouse button go first, so a
    // trigger held as if it were a modifier doesn't drag or open menus while the layer is used
    if (e.gesture == G::Press && (e.button & Pad::LayerButtons())) {
        for (auto it = m_heldActions.begin(); it != m_heldActions.end();) {
            if (it->action.rfind(L"mouse_", 0) == 0 && it->button != e.button) {
                const std::wstring action = it->action;
                it = m_heldActions.erase(it);
                Actions::Perform(action, false);
            } else {
                ++it;
            }
        }
    }

    const uint32_t others = e.held & ~e.button;
    const Pad::Layer layer = Pad::LayerFor(e.gesture == G::Tap ? e.held : others);
    // a layer key being pressed only picks the layer
    if (e.gesture == G::Press && (e.button & Pad::LayerButtons()) && Pad::LayerFor(e.held) != layer) return;

    switch (e.gesture) {
        case G::Press: RunAction(m_map.Action(m_app, layer, e.button, Pad::When::Press), e.button, true); break;
        case G::Tap: RunAction(m_map.Action(m_app, layer, e.button, Pad::When::Tap), e.button, true, false, true); break;
        case G::Hold: RunAction(m_map.Action(m_app, layer, e.button, Pad::When::Hold), e.button, true); break;
        default: break;
    }
    (void)now;
}

void Runner::Sticks(const Pad::Frame& f, double dt, uint64_t now) {
    const uint32_t held = m_input.Held();
    const Pad::Layer layer = Pad::LayerFor(held);
    const Pad::Vec left = Pad::ShapeStick(f.lx, f.ly, Deadzone(true), m_s.curve);
    const Pad::Vec right = Pad::ShapeStick(f.rx, f.ry, Deadzone(false), 1.6);
    const bool leftMoving = left.x != 0 || left.y != 0, rightMoving = right.x != 0 || right.y != 0;
    // directions (slices, hops, flicks, arrows) are read straight and against the stick's real reach
    const Pad::Vec aimL = Pad::StickAim(f.lx, f.ly, Deadzone(true), m_reachLeft.Reach());
    const Pad::Vec aimR = Pad::StickAim(f.rx, f.ry, Deadzone(false), m_reachRight.Reach());
    if (m_keyboard) { KeyboardSticks(f, left, right, now); return; }
    if ((leftMoving || rightMoving) && (held & Pad::LayerButtons())) m_input.MarkUsed(held & Pad::LayerButtons());
    if (leftMoving || rightMoving) g_lastInput = now;

    auto dirRepeat = [&](uint32_t dir, uint32_t& last, uint64_t& next, const wchar_t* up, const wchar_t* down, const wchar_t* lft, const wchar_t* rgt, uint32_t interval) {
        if (dir != last) {
            last = dir;
            next = now + 380;
            if (!dir) return;
        } else if (!dir || now < next) {
            return;
        } else {
            next = now + interval;
        }
        const wchar_t* id = dir == Pad::Up ? up : dir == Pad::Down ? down : dir == Pad::Left ? lft : rgt;
        if (id && *id) Actions::Perform(id, true);
    };

    switch (m_map.LeftStick(m_app, layer)) {
        case Pad::StickRole::Pointer: {
            // half-pressing the trigger that clicks slows the pointer for aiming; a long full push speeds it up
            const double mag = std::sqrt(left.x * left.x + left.y * left.y);
            if (mag >= 0.95) { if (!m_fullTiltSince) m_fullTiltSince = now; } else m_fullTiltSince = 0;
            double speed = m_s.pointerPxPerSec * Pad::RampFactor(m_fullTiltSince ? now - m_fullTiltSince : 0, m_s.rampBoost);
            const double before = speed;
            if (m_layerClickTrigger & Pad::RT) speed *= Pad::PrecisionScale(f.rt, 90);
            if (m_layerClickTrigger & Pad::LT) speed *= Pad::PrecisionScale(f.lt, 90);
            const bool precise = speed < before * 0.95;
            if (precise && !m_precise) Cue(Pad::Haptics::Cue::Precision, now);
            m_precise = precise;
            int dx = 0, dy = 0;
            Pad::PointerStep(left, speed, dt, m_pointerCarry, dx, dy);
            if (m_practice == 0) { m_practiceAmount += std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dy) * dy); if (m_practiceAmount > 400) PracticeAdvance(); }
            // a soft bump when the pointer reaches the edge of the screen (once per touch)
            if (dx || dy) {
                POINT pt;
                GetCursorPos(&pt);
                const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
                const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
                const bool edge = (dx < 0 && pt.x <= vx) || (dx > 0 && pt.x >= vx + vw - 1) || (dy < 0 && pt.y <= vy) || (dy > 0 && pt.y >= vy + vh - 1);
                if (edge && !m_atEdge) Cue(Pad::Haptics::Cue::Edge, now);
                m_atEdge = edge;
            }
            Actions::MouseMove(dx, dy);
            break;
        }
        case Pad::StickRole::Arrows:
            dirRepeat(Pad::StickDirection(aimL, 0.5), m_leftDir, m_leftNext, L"up", L"down", L"left", L"right", 90);
            break;
        case Pad::StickRole::Brightness: {
            uint32_t d = Pad::StickDirection(aimL, 0.6);
            if (d == Pad::Up || d == Pad::Down) d = 0;
            dirRepeat(d, m_leftDir, m_leftNext, L"", L"", L"brightness_down", L"brightness_up", 250);
            break;
        }
        case Pad::StickRole::WindowThrow: {
            if (m_switcher) {
                // the switcher is open: the left stick steps through the windows like the D-pad
                uint32_t sd = Pad::StickDirection(aimL, 0.6);
                if (sd == Pad::Up || sd == Pad::Down) sd = 0;
                if (sd != m_leftDir) { m_leftDir = sd; m_leftNext = now + 380; if (sd) SwitcherStep(sd == Pad::Right ? 1 : -1); }
                else if (sd && now >= m_leftNext) { m_leftNext = now + 160; SwitcherStep(sd == Pad::Right ? 1 : -1); }
                break;
            }
            const uint32_t d = Pad::StickDirection(aimL, 0.75);
            if (!d) { if (Pad::StickDirection(aimL, 0.3) == 0) m_throwArmed = true; break; }
            if (!m_throwArmed) break;
            m_throwArmed = false;
            Actions::Perform(d == Pad::Left ? L"snap_left" : d == Pad::Right ? L"snap_right" : d == Pad::Up ? L"maximize" : L"minimize", true);
            break;
        }
        default:
            break;
    }

    switch (m_map.RightStick(m_app, layer)) {
        case Pad::StickRole::Scroll: {
            // kinetic scrolling: a hard flick let go keeps the page moving and slowing down
            const double mag = std::sqrt(right.x * right.x + right.y * right.y);
            Pad::Vec v = right;
            if (mag > 0.0) {
                m_coast = {};
                if (mag >= 0.8) m_fastScrollAt = now;
                m_lastScroll = right;
            } else if (m_s.kinetic && m_fastScrollAt && now - m_fastScrollAt < 120 && (m_lastScroll.x != 0 || m_lastScroll.y != 0)) {
                m_coast = { m_lastScroll.x, m_lastScroll.y };   // released straight from a flick: start coasting
                m_lastScroll = {};
                m_fastScrollAt = 0;
            }
            if (mag == 0.0 && (m_coast.x != 0 || m_coast.y != 0)) {
                if (m_input.Held()) m_coast = {};               // any button stops it
                m_coast = Pad::Coast(m_coast, dt);
                v = m_coast;
            }
            if (mag == 0.0 && m_coast.x == 0 && m_coast.y == 0) m_lastScroll = {};
            int wx = 0, wy = 0;
            Pad::ScrollStep(v, m_s.scrollNotchesPerSec, dt, m_scrollCarry, wx, wy);
            if (m_practice == 2) { m_practiceAmount += std::abs(wx) + std::abs(wy); if (m_practiceAmount > 360) PracticeAdvance(); }
            if (wy) Actions::Wheel(wy, false);
            if (wx) Actions::Wheel(wx, true);
            break;
        }
        case Pad::StickRole::Select:
            dirRepeat(Pad::StickDirection(aimR, 0.5), m_rightDir, m_rightNext, L"select_up", L"select_down", L"select_left", L"select_right", 70);
            break;
        case Pad::StickRole::Hop: {
            // a flick: one hop; hold it out to keep hopping (every 280 ms); back to the centre re-arms
            const uint32_t d = Pad::StickDirection(aimR, 0.6);
            if (!d) { if (Pad::StickDirection(aimR, 0.3) == 0) m_hopDir = 0; break; }
            if (d == m_hopDir && now < m_rightNext) break;
            m_hopDir = d;
            m_rightNext = now + 280;
            POINT from;
            GetCursorPos(&from);
            HWND target = GetForegroundWindow();
            Pad::Hop::Request(target, from, d, [](bool found, RECT r) {
                g_extCue = static_cast<int>(found ? Pad::Haptics::Cue::HopLand : Pad::Haptics::Cue::HopNone);
                UiEvent ev;
                ev.kind = UiEvent::Kind::HopDone;
                ev.value = found ? 1 : 0;
                ev.rect = r;
                Post(std::move(ev));
            });
            break;
        }
        case Pad::StickRole::Volume: {
            uint32_t d = Pad::StickDirection(aimR, 0.5);
            if (d == Pad::Left || d == Pad::Right) d = 0;
            dirRepeat(d, m_rightDir, m_rightNext, L"volume_up", L"volume_down", L"", L"", 90);
            break;
        }
        case Pad::StickRole::MiddleDrag:
        case Pad::StickRole::PanDrag: {
            // the right stick drags with the middle button (Blender orbits; with Shift it pans); the pointer goes back
            // where it was when the stick is let go
            const bool shift = m_map.RightStick(m_app, layer) == Pad::StickRole::PanDrag;
            if (rightMoving && m_dragging && m_dragShift != shift) EndDrag();
            if (rightMoving && !m_dragging) {
                GetCursorPos(&m_dragOrigin);
                if (shift) Actions::KeyDown(VK_SHIFT);
                Actions::MouseButton(2, true);
                m_dragging = true;
                m_dragShift = shift;
                m_dragCarry.Clear();
            }
            if (m_dragging && rightMoving) {
                int dx = 0, dy = 0;
                Pad::PointerStep(right, 700, dt, m_dragCarry, dx, dy);
                Actions::MouseMove(dx, dy);
            }
            if (!rightMoving && m_dragging) EndDrag();
            break;
        }
        case Pad::StickRole::Shuttle: {
            // up / down: zoom the timeline (repeats while held)
            {
                uint32_t z = Pad::StickDirection(aimR, 0.6);
                if (z == Pad::Left || z == Pad::Right) z = 0;
                if (z != m_zoomDir) { m_zoomDir = z; m_zoomNext = now + 300; if (z) Actions::Perform(z == Pad::Up ? L"zoom_in" : L"zoom_out", true); }
                else if (z && now >= m_zoomNext) { m_zoomNext = now + 140; Actions::Perform(z == Pad::Up ? L"zoom_in" : L"zoom_out", true); }
                if (z) break;
            }
            // further = faster: one, two or three presses of L (forward) or J (back); centre = K (stop)
            const double x = std::fabs(aimR.x) > std::fabs(aimR.y) ? aimR.x : 0.0;
            const int level = x > 0.85 ? 3 : x > 0.5 ? 2 : x > 0.15 ? 1 : x < -0.85 ? -3 : x < -0.5 ? -2 : x < -0.15 ? -1 : 0;
            if (level == m_shuttle) break;
            Cue(Pad::Haptics::Cue::JogSpeed, now);
            Actions::KeyChord({ 'K' });
            for (int i = 0; i < std::abs(level); ++i) Actions::KeyChord({ static_cast<WORD>(level > 0 ? 'L' : 'J') });
            m_shuttle = level;
            break;
        }
        default:
            break;
    }

    // The wheel: shown while its key (View unless changed) is held on its own, the right stick picks a wedge
    if (layer == Pad::Layer::Wheel && !m_wheelPicked) {
        const int sector = Pad::StickSector(aimR, 0.5, m_s.wheelSlices);
        if (sector >= 0 && sector != m_wedge) {
            m_wedge = sector;
            m_input.MarkUsed(Pad::WheelButton());
            Cue(Pad::Haptics::Cue::Detent, now);
        }
        if (!m_wheelShown && (sector >= 0 || now - m_layerSince >= 220)) m_wheelShown = true;
        if (m_wheelShown && m_wheelPosted != m_wedge) {
            m_wheelPosted = m_wedge;
            UiEvent ev;
            ev.kind = UiEvent::Kind::Wheel;
            ev.value = m_wedge;
            ev.app = m_app;
            Post(std::move(ev));
        }
    } else if (m_wheelShown) {
        HideWheel();
    } else if (layer != Pad::Layer::Wheel) {
        m_wheelPicked = false;
    }
}

void Runner::HideWheel() {
    m_wheelShown = false;
    m_wedge = -1;
    m_wheelPosted = -2;
    Post({ UiEvent::Kind::HideWheel });
}

void Runner::Hints(uint64_t now) {
    const Pad::Layer layer = Pad::LayerFor(m_input.Held());
    if (layer != m_lastLayer) {
        m_lastLayer = layer;
        m_layerSince = now;
        if (layer != Pad::Layer::Point) {
            using C = Pad::Haptics::Cue;
            Cue(layer == Pad::Layer::Go ? C::LayerGo : layer == Pad::Layer::Edit ? C::LayerEdit : layer == Pad::Layer::Control ? C::LayerControl
                : layer == Pad::Layer::Wheel ? C::LayerWheel : C::LayerPaddle, now);
            int& uses = m_layerUses[static_cast<size_t>(layer)];
            ++uses;
            if (++m_usesSinceSave >= 10) {
                // the counts go to the settings file now and then (counts only)
                m_usesSinceSave = 0;
                Util::JsonValue::ObjectType o;
                for (int l = 0; l < Pad::kLayerCount; ++l) o[Util::ToUtf8(Pad::LayerId(static_cast<Pad::Layer>(l)))] = m_layerUses[static_cast<size_t>(l)];
                UiEvent ev;
                ev.kind = UiEvent::Kind::Wincast;
                ev.action = L"wincast_save_stats";
                ev.text = Util::ToWide(Util::JsonValue(o).serialize(false));
                ev.value = 1;
                Post(std::move(ev));
            }
            if (m_practice == 3 && layer == Pad::Layer::Edit) PracticeAdvance();
        }
        if (m_hintShown) {
            m_hintShown = false;
            Post({ UiEvent::Kind::HideHints });
        }
    }
    if (layer == Pad::Layer::Point || layer == Pad::Layer::Wheel || m_s.hintMs == 0 || m_hintShown) return;
    // "Only when I pause": any other button down means they know what they're doing. Otherwise (the default) the
    // card always comes after the same delay, so it never seems to appear at random.
    if (!m_s.hintsAlways && (m_input.Held() & ~Pad::LayerButtons())) return;
    if (now - m_layerSince < m_s.hintMs) return;
    m_hintShown = true;
    UiEvent ev;
    ev.kind = UiEvent::Kind::Hints;
    ev.value = static_cast<int>(layer);
    ev.app = m_app;
    Post(std::move(ev));
}

void Runner::Run() {
    if (!m_x.Load()) {
        Log::Warn("pad", L"xinput1_4.dll could not be loaded");
        return;
    }
    {
        std::lock_guard g(g_lock);
        ApplySettings(g_settings);
    }
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

    uint64_t lastTick = GetTickCount64();
    uint64_t missingSince = 0;
    uint64_t lastBattery = 0;
    bool announced = false;

    while (!g_stop) {
        const uint64_t now = GetTickCount64();
        const double dt = std::clamp((now - lastTick) / 1000.0, 0.001, 0.05);
        lastTick = now;
        HandleCommands(now);

        // find / keep the controller: an Xbox-style pad through XInput (empty slots are slow to ask: only look for
        // one every half second), otherwise a PlayStation / Switch Pro pad over HID
        XState st = {};
        Pad::Frame pf;
        bool fromHid = false;
        bool ok = m_slot >= 0 && m_x.getState(static_cast<DWORD>(m_slot), &st) == ERROR_SUCCESS;
        if (!ok && m_slot < 0 && m_hid.IsOpen()) {
            Pad::Hid::Parsed hp;
            if (m_hid.Poll(hp, now)) {
                ok = true;
                fromHid = true;
                pf = hp.frame;
                if (hp.battery >= 0) {
                    g_batteryType = m_hid.bluetooth() ? 3 : 1;
                    g_batteryLevel = hp.battery >= 70 ? 3 : hp.battery >= 35 ? 2 : hp.battery >= 12 ? 1 : 0;
                    if (m_hid.bluetooth() && hp.battery < 12 && !hp.charging && !m_batteryWarned && announced) {
                        Cue(Pad::Haptics::Cue::Battery, now);
                        m_batteryWarned = true;
                        PostToast(L"Controller battery nearly empty: vibration is off to save it");
                    }
                }
            }
        }
        if (!ok) {
            if (announced) {
                announced = false;
                ApplyEffects(m_session.Disconnect());
                m_input.Reset();
                g_held = 0;
                Post({ UiEvent::Kind::Disconnected });
                Log::Info("pad", L"controller disconnected");
            }
            m_slot = -1;
            if (!missingSince) missingSince = now;
            static uint64_t s_lastScan = 0;
            if (now - s_lastScan >= 500) {
                s_lastScan = now;
                for (DWORD i = 0; i < 4 && m_slot < 0; ++i) {
                    if (m_x.getState(i, &st) == ERROR_SUCCESS) { m_slot = static_cast<int>(i); ok = true; }
                }
                if (ok) m_hid.Close();   // an Xbox-style pad wins
                // no Xbox-style pad: a PlayStation / Switch Pro one over HID (once a second at most)
                static uint64_t s_lastHid = 0;
                if (!ok && !m_hid.IsOpen() && now - s_lastHid >= 1000) {
                    s_lastHid = now;
                    for (const auto& path : Pad::Hid::FindPads()) {
                        if (m_hid.Open(path)) {
                            Log::Info("pad", std::wstring(L"HID controller found: ") + Pad::Hid::KindName(m_hid.kind()) + (m_hid.bluetooth() ? L" (Bluetooth)" : L" (USB)"));
                            break;
                        }
                    }
                }
                if (!ok && m_hid.IsOpen()) {
                    Pad::Hid::Parsed hp;
                    if (m_hid.Poll(hp, now)) { ok = true; fromHid = true; pf = hp.frame; }
                }
            }
            if (!ok) {
                if (now - missingSince > 3000) break;   // nothing there: the thread ends until a device arrives
                Sleep(100);
                continue;
            }
        }
        missingSince = 0;
        g_slot = fromHid ? 0 : m_slot;
        g_hid = fromHid;
        g_hidBluetooth = fromHid && m_hid.bluetooth();
        g_hidKind = fromHid ? static_cast<int>(m_hid.kind()) : 0;
        if (!fromHid) {
            pf.buttons = st.pad.buttons;
            pf.lt = st.pad.lt;
            pf.rt = st.pad.rt;
            pf.lx = st.pad.lx;
            pf.ly = st.pad.ly;
            pf.rx = st.pad.rx;
            pf.ry = st.pad.ry;
        }

        if (!fromHid && m_x.battery && (!announced || now - lastBattery > 60000)) {
            lastBattery = now;
            XBattery b = {};
            if (m_x.battery(static_cast<DWORD>(m_slot), 0, &b) == ERROR_SUCCESS) {
                g_batteryType = b.type;
                g_batteryLevel = b.level;
                // nearly empty (XInput's lowest step) on a wireless pad: say so once, then keep the motors still
                const bool wireless = b.type == 2 || b.type == 3;
                if (wireless && b.level == 0 && !m_batteryWarned) {
                    Cue(Pad::Haptics::Cue::Battery, now);
                    m_batteryWarned = true;
                    PostToast(L"Controller battery nearly empty: vibration is off to save it");
                }
            }
        }
        if (!announced) {
            announced = true;
            lastBattery = now;
            m_input.Reset();
            m_restLeft.Reset();
            m_restRight.Reset();
            m_reachLeft.Reset();
            m_reachRight.Reset();
            g_autoDeadzone = 0;
            HWND fg = GetForegroundWindow();
            auto sig = GameDetect::Gather(fg);
            DWORD pid = 0;
            GetWindowThreadProcessId(fg, &pid);
            const bool game = m_s.gameAside && pid != GetCurrentProcessId() && GameDetect::IsGame(sig, m_s.lists);
            m_fg = fg;
            ApplyEffects(m_session.Connect(m_s.mode, game || g_locked, now));
            if (g_locked) ApplyEffects(m_session.Locked(true));
            UiEvent ev;
            ev.kind = UiEvent::Kind::Connected;
            ev.text = fromHid ? Pad::Hid::KindName(m_hid.kind()) : L"Controller";
            Post(std::move(ev));
            Log::Info("pad", fromHid ? std::wstring(L"controller connected: ") + Pad::Hid::KindName(m_hid.kind())
                                     : L"controller connected in slot " + std::to_wstring(m_slot));
        }
        // a macro started / finished
        if (g_macroRunning != m_macroWasRunning) {
            m_macroWasRunning = g_macroRunning;
            Cue(m_macroWasRunning ? Pad::Haptics::Cue::MacroStart : Pad::Haptics::Cue::MacroEnd, now);
        }
        if (g_practiceRequest.exchange(false) && m_session.Controlling()) { m_practice = 0; m_practiceAmount = 0; PracticeShow(); }
        // hand control back after a long time untouched
        if (m_s.idleMinutes > 0 && m_session.Controlling()) {
            const uint64_t last = std::max<uint64_t>(g_lastInput, m_controlSince);
            if (last && now - last > static_cast<uint64_t>(m_s.idleMinutes) * 60000) {
                PostToast(L"Handed the controller back after " + std::to_wstring(m_s.idleMinutes) + L" minutes untouched (View + Menu takes it again)");
                ApplyEffects(m_session.Wake());
            }
        }

        // Settings' paddle setup: everything one press sends, and whether it all arrived in the same reading
        if (g_rawCapture) {
            const uint32_t raw = pf.buttons & 0xFFFF;
            if (raw && !m_rawActive) { m_rawActive = true; m_rawFirst = raw; m_rawUnion = raw; }
            else if (m_rawActive) m_rawUnion |= raw;
            if (m_rawActive && !raw) {
                m_rawActive = false;
                g_rawCapture = false;
                UiEvent ev;
                ev.kind = UiEvent::Kind::RawCapture;
                ev.buttons = m_rawUnion;
                ev.value = m_rawFirst == m_rawUnion ? 1 : 0;
                Post(std::move(ev));
            }
        } else {
            m_rawActive = false;
        }

        const Pad::Frame f = pf;
        m_reachLeft.Add(f.lx, f.ly);
        m_reachRight.Add(f.rx, f.ry);
        g_reachLeft = static_cast<int>(std::lround(m_reachLeft.Reach() * 100));
        g_reachRight = static_cast<int>(std::lround(m_reachRight.Reach() * 100));
        if (m_s.deadzoneAuto) {
            const bool idle = (f.buttons & 0xFFFF) == 0 && f.lt < 30 && f.rt < 30;
            m_restLeft.Add(f.lx, f.ly, idle);
            m_restRight.Add(f.rx, f.ry, idle);
            if (m_restLeft.Ready()) g_autoDeadzone = static_cast<int>(std::lround(std::max(m_restLeft.Deadzone(), m_restRight.Ready() ? m_restRight.Deadzone() : 0.0) * 100));
        }
        // which trigger clicks in the layer in front (half-pressing it slows the pointer)
        {
            const Pad::Layer layerNow = Pad::LayerFor(m_input.Held());
            auto clicks = [&](uint32_t t) {
                const std::wstring a = m_map.Action(m_app, layerNow, t, Pad::When::Press), b = m_map.Action(m_app, layerNow, t, Pad::When::Tap);
                return a == L"mouse_left" || a == L"mouse_right" || b == L"right_click" || b == L"mouse_left";
            };
            m_layerClickTrigger = (clicks(Pad::RT) ? Pad::RT : 0) | (clicks(Pad::LT) ? Pad::LT : 0);
        }
        auto events = m_input.Update(f, now);
        g_held = m_input.Held();
        if (g_live && m_input.Held() != m_lastLive) {
            m_lastLive = m_input.Held();
            UiEvent ev;
            ev.kind = UiEvent::Kind::Live;
            ev.buttons = m_lastLive;
            Post(std::move(ev));
        }

        CheckForeground(now);
        ApplyEffects(m_session.Tick(now));
        for (const auto& e : events) OnEvent(e, now);
        if (m_session.Controlling() && !g_capture) {
            Sticks(f, dt, now);
            Repeats(now);
            Hints(now);
        }

        // vibration: cues from other threads, then whatever the player says now (after this pass's own cues, so a tap
        // starts the moment its button does)
        if (const int ext = g_extCue.exchange(-1); ext >= 0) Cue(static_cast<Pad::Haptics::Cue>(ext), GetTickCount64());
        {
            const uint64_t hnow = GetTickCount64();
            uint16_t low = 0, high = 0;
            const bool changed = m_haptic.Tick(hnow, low, high);
            if (changed && (low || high)) m_motorOffResends = 0;
            else if (changed) m_motorOffResends = 3;   // a wireless dongle can drop the "stop": say it again
            const bool resendOff = !changed && !low && !high && m_motorOffResends > 0;
            if (resendOff) --m_motorOffResends;
            if (changed || resendOff) {
                if (fromHid) m_hid.Rumble(static_cast<uint8_t>(low >> 8), static_cast<uint8_t>(high >> 8));
                else if (m_x.setState) {
                    XVibration v{ low, high };
                    m_x.setState(static_cast<DWORD>(m_slot), &v);
                }
            }
        }

        // ~125 Hz while in control and moving, 60 Hz in control, 15 Hz otherwise (wake combo and the card);
        // sooner when a vibration step ends, so taps keep their length
        const bool busy = m_session.Controlling() && (now - g_lastInput < 1500 || m_input.Held());
        int periodMs = m_session.Controlling() ? (busy ? 8 : 16) : (g_capture || g_live ? 16 : 66);
        if (const uint32_t next = m_haptic.MsToNextChange(GetTickCount64()); next > 0) periodMs = std::min<int>(periodMs, static_cast<int>(next));
        else if (m_motorOffResends > 0) periodMs = std::min(periodMs, 15);
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>(periodMs) * 10000;
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            HANDLE handles[2] = { timer, g_wakeEvent };
            WaitForMultipleObjects(g_wakeEvent ? 2 : 1, handles, FALSE, 200);
        } else {
            Sleep(static_cast<DWORD>(periodMs));
        }
    }

    if (announced) {
        ApplyEffects(m_session.Disconnect());
        Post({ UiEvent::Kind::Disconnected });
    }
    LeaveActive();
    if (m_x.setState && m_slot >= 0) { XVibration v{ 0, 0 }; m_x.setState(static_cast<DWORD>(m_slot), &v); }
    if (m_hid.IsOpen()) { m_hid.Rumble(0, 0); m_hid.Close(); }
    g_hid = false;
    if (timer) CloseHandle(timer);
    m_x.Unload();
    g_slot = -1;
    g_held = 0;
    g_state = static_cast<int>(Pad::State::Off);
}

void StartThread() {
    std::lock_guard g(g_lock);
    if (g_running) return;
    if (g_thread.joinable()) g_thread.join();
    g_stop = false;
    g_running = true;
    g_thread = std::thread([] {
        {
            Runner runner;
            runner.Run();
        }
        g_running = false;
    });
}

} // namespace

void PostUiEvent(UiEvent ev) { Post(std::move(ev)); }

void PlayCue(Pad::Haptics::Cue cue) { g_extCue = static_cast<int>(cue); if (g_wakeEvent) SetEvent(g_wakeEvent); }
void StartPractice() { g_practiceRequest = true; if (g_wakeEvent) SetEvent(g_wakeEvent); }
void SetConfirmPending(bool pending) { g_confirmPending = pending; }

void SetRawCapture(bool on) {
    g_rawCapture = on;
    if (on) DevicesChanged();   // make sure the reading thread runs
}

int AutoDeadzone() { return g_autoDeadzone; }

std::wstring Diagnostics() {
    std::lock_guard g(g_diagLock);
    if (g_diag.empty() || !g_reachLeft || !g_reachRight) return g_diag;
    return g_diag + L", sticks reach " + std::to_wstring(g_reachLeft.load()) + L"% / " + std::to_wstring(g_reachRight.load()) + L"%";
}

bool ControllerPresent() {
    ULONG size = 0;
    GUID guid = kXusbInterface;
    if (CM_Get_Device_Interface_List_SizeW(&size, &guid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS && size > 1) return true;
    return Pad::Hid::AnyPadPresent();   // a PlayStation / Switch Pro pad
}

void Init(HWND notifyWindow, UINT message) {
    g_notify = notifyWindow;
    g_message = message;
    if (!g_wakeEvent) g_wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    {
        std::lock_guard g(g_lock);
        g_settings = ReadSettings();
    }
    DevicesChanged();
}

void Shutdown() {
    Pad::Hop::Shutdown();
    g_stop = true;
    if (g_wakeEvent) SetEvent(g_wakeEvent);
    std::thread t;
    {
        std::lock_guard g(g_lock);
        t = std::move(g_thread);
    }
    if (t.joinable()) t.join();
    g_notify = nullptr;
}

void DevicesChanged() {
    if (g_running || !g_notify) return;
    {
        // Off: no thread at all, unless Settings is testing the buttons
        std::lock_guard g(g_lock);
        if (g_settings.mode == Pad::Mode::Off && !g_live && !g_capture && !g_rawCapture) return;
    }
    if (!ControllerPresent()) return;
    StartThread();
}

void ApplyConfig() {
    {
        std::lock_guard g(g_lock);
        g_settings = ReadSettings();
    }
    PushCommand(Command::Config);
}

void AnswerCard(Pad::Answer answer) {
    PushCommand(answer == Pad::Answer::Yes ? Command::AnswerYes : answer == Pad::Answer::Always ? Command::AnswerAlways : Command::AnswerNotNow);
}

void SetLocked(bool locked) {
    g_locked = locked;
    PushCommand(locked ? Command::Lock : Command::Unlock);
}

void SetCapture(bool on) { g_capture = on; if (g_wakeEvent) SetEvent(g_wakeEvent); if (on) DevicesChanged(); }
void SetLiveUpdates(bool on) { g_live = on; if (g_wakeEvent) SetEvent(g_wakeEvent); if (on) DevicesChanged(); }
void Wake() { PushCommand(Command::Wake); }

Status GetStatus() {
    Status s;
    s.slot = g_slot;
    s.connected = g_running && s.slot >= 0;
    s.batteryType = g_batteryType;
    s.batteryLevel = g_batteryLevel;
    s.state = static_cast<Pad::State>(g_state.load());
    s.held = g_held;
    s.hid = g_hid;
    s.bluetooth = g_hidBluetooth;
    s.name = s.hid ? Pad::Hid::KindName(static_cast<Pad::Hid::Kind>(g_hidKind.load())) : L"Xbox-style controller";
    return s;
}

bool Controlling() { return g_state == static_cast<int>(Pad::State::Active) && !g_locked; }
uint64_t LastInputTick() { return g_lastInput; }

std::wstring BatteryText(const Status& s) {
    if (!s.connected) return L"No controller connected";
    if (s.batteryType == 1) return L"Connected · wired";
    static const wchar_t* kLevels[] = { L"empty", L"low", L"medium", L"full" };
    if (s.batteryType == 2 || s.batteryType == 3) return std::wstring(L"Connected · battery ") + kLevels[std::clamp(s.batteryLevel, 0, 3)];
    return L"Connected";
}

} // namespace Wincast::Engine::PadEngine
