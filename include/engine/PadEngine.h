#pragma once

// The controller at run time: reads it through XInput on its own thread (only while one is connected: no thread,
// no XInput DLL otherwise), turns its input into actions with PadInput / PadProfiles / PadSession, sends mouse and
// key input itself (lowest delay) and posts everything that touches Wincast's own windows to the main window as
// WM_WINCAST_PAD with a heap UiEvent (the receiver deletes it).

#include "engine/PadProfiles.h"
#include "engine/PadSession.h"
#include "engine/PadHaptics.h"
#include <cstdint>
#include <string>
#include <windows.h>

namespace Wincast::Engine::PadEngine {

struct UiEvent {
    enum class Kind {
        Connected,      // text = controller name
        Disconnected,
        ShowCard,       // the "use it to control this PC?" card
        HideCard,       // value: 1 = answered yes / always, 0 = not now / gone
        Toast,          // text
        Hints,          // value = layer, shown after the layer was held a moment; app = app profile id
        HideHints,
        Wheel,          // value = highlighted wedge (-1 none); app = app profile id
        HideWheel,
        Wincast,        // action = a "wincast_..." id; value = 1 down / press, 0 release (Held actions)
        Capture,        // Settings is listening: buttons = the button pressed
        Live,           // the buttons held changed (only while Settings asked for it): buttons
        StateChanged,   // controlling / not controlling changed
        RawCapture,     // Settings' paddle setup: buttons = everything one paddle press sent; value 1 = all at once
        Switcher,       // the window switcher: action = "open" / "step" / "commit" / "cancel", value = +1 / -1
        HopDone,        // a hop between buttons ended: value 1 = found (rect = where), 0 = nothing that way
        LayoutReady,    // the AI's controller layout came back: value 1 = ok; text = the reply or the error;
                        //   app = the program ("chrome"), action = its window title
        SetHotkey,      // Wincast's AI makes a keyboard shortcut (after the user's OK): text = keys ("Ctrl+Alt+W"), action = the action
        SetBinding,     // Wincast's AI changes a button (after the user's OK): app = program or "" for everywhere;
                        //   text = binding key ("point.a.press"), action = the action
        Practice,       // the one-minute practice: value = step (0-based; -1 = over), text = what to do, buttons = steps
        Keyboard,       // the controller keyboard: action = "show" / "hide"; value = group (-1 none); buttons: 1 shift,
                        //   2 symbols; text = suggestions, one per line; app = the word being typed
    };
    Kind kind = Kind::Toast;
    std::wstring text;
    std::wstring action;
    std::wstring app;
    int value = 0;
    uint32_t buttons = 0;
    RECT rect = {};
};

struct Status {
    bool connected = false;
    int slot = -1;
    int batteryType = 0;       // XInput: 0 disconnected, 1 wired, 2 alkaline, 3 NiMH, 0xFF unknown
    int batteryLevel = 0;      // 0 empty .. 3 full
    Pad::State state = Pad::State::Off;
    uint32_t held = 0;
    std::wstring name;         // "Xbox-style controller", "DualSense", "Switch Pro controller"
    bool hid = false;          // read over HID (PlayStation / Switch Pro), not XInput
    bool bluetooth = false;
};

// Main window lifecycle (UI thread)
void Init(HWND notifyWindow, UINT message);
void Shutdown();
// A device arrived or left (after a short pause): starts the reading thread when a controller is present
void DevicesChanged();
// Re-reads the controller settings from the configuration (after Settings changed them)
void ApplyConfig();

// Requests from the UI (any thread); ignored while no controller is connected
void AnswerCard(Pad::Answer answer);
void SetLocked(bool locked);
void SetCapture(bool on);          // Settings' "press a button": the next presses are reported, not acted on
void SetLiveUpdates(bool on);      // Settings' button test: report every change of the held buttons
void SetRawCapture(bool on);       // Settings' paddle setup: report exactly what the next press sends (nothing runs)
void Wake();                       // same as the wake combo (from Settings / the tray)

Status GetStatus();
// What the controller decided about the app in front ("in front resolve, profile resolve, game no, elevated no")
std::wstring Diagnostics();
// The dead zone measured from the resting sticks, in % (0 = not measured yet)
int AutoDeadzone();
bool Controlling();
// GetTickCount64 of the last controller input acted on (0 = never): the launcher shows Ⓐ/Ⓑ hints after it
uint64_t LastInputTick();

// Friendly text for the status row: "Connected · battery full", "Wired"
std::wstring BatteryText(const Status& s);

// Posts an event to the main window from any thread (the AI's layout result, its button changes)
void PostUiEvent(UiEvent ev);
// A short note on screen from any thread ("Couldn't open WhatsApp")
void ShowToast(const std::wstring& text);
// A vibration cue from outside the reading thread (the AI answered, a hop landed...)
void PlayCue(Pad::Haptics::Cue cue);
// Starts the one-minute practice (Settings' "Practice again")
void StartPractice();
// An AI step waits for approval in Wincast: A must be held to approve it (a tap can't approve by accident)
void SetConfirmPending(bool pending);

// The XUSB device interface (an Xbox-style controller): is one present right now? (no XInput load)
bool ControllerPresent();

} // namespace Wincast::Engine::PadEngine
