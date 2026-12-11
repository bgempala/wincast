#pragma once

#include "Types.h"
#include "ui/Renderer.h"
#include "utils/TextInput.h"
#include "engine/PadProfiles.h"
#include "engine/PadMacros.h"
#include "engine/PadLayoutAi.h"
#include "ui/Tour.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::UI {

// Logic behind the settings panel: builds the rows to draw, edits the configuration, and runs the
// shortcut editor (including recording a new key combination safely).
class SettingsController {
public:
    enum class Change { Theme, Activation, Hotkeys, Layout, Rendering, Other };
    enum class Result { Ignored, Handled, Exit };

    struct Services {
        HWND hwnd = nullptr;
        std::function<void(Change)> changed;           // a setting was saved: apply it
        std::function<void()> sendFeedback;            // About > Send feedback: close Settings, start "feedback "
        std::function<void()> refreshModels;           // ask Ollama which models are installed
        std::function<std::wstring()> aiStatus;        // "Starting Ollama", "Ready" ...
        std::function<void()> finishWelcome;           // the first-run welcome was finished or skipped
        std::function<HWND()> previousWindow;          // the app the user was in before opening Wincast
        std::function<void(HWND)> makeLayout;          // ask the AI for a controller layout for that app
    };

    void Open(Services services);
    // The first-run welcome: four steps drawn like Settings tabs (how to open Wincast, AI, privacy, start with Windows)
    void OpenWelcome(Services services);
    bool InWelcome() const { return m_welcome; }
    // The animated tour of what Wincast does. The welcome starts with it; this replays it over the open Settings
    // (Settings > About, or "tour" in the search) and ends back on the page it was opened from.
    void OpenTour();
    bool InTour() const { return m_tour >= 0; }
    int TourPage() const { return m_tour; }
    int TourPageCount() const { return static_cast<int>(m_tourPages.size()); }
    void TourGoTo(int page);
    // True while the tour's stage is moving: the window draws it about 30 times a second. Not with reduced motion,
    // and not after half a minute on one page (it settles on its finished picture).
    bool Animating() const;
    // Tests and renders: show the stage at this many seconds into the page (< 0 = the real clock)
    void SetTourTime(double seconds) { m_tourTime = seconds; }
    void Close(); // leaving the panel: stop recording, restore shortcuts

    // `width`: the window's width, so rows can be sized for hints that wrap (0 = don't measure)
    SettingsViewModel BuildModel(bool showCursor, float layoutHeight, float width = 0.0f);
    std::vector<FooterPill> Pills() const;
    std::wstring StatusText() const;
    // The selected row for a screen reader ("Clipboard history, off. Off until you turn it on..."), with the page
    // name when the page changed since the last call
    std::wstring AccessibleText();

    Result OnKeyDown(UINT vk, bool ctrl, bool shift);
    Result OnCaptureKey(UINT vk);   // used while IsCapturing()
    bool OnChar(wchar_t ch);
    void OnClick(float x, float y, float width, float layoutHeight);
    void OnWheel(float notches, float layoutHeight);   // fractional on precision touchpads
    void RebuildRows() { m_rows = BuildRows(); NormalizeSelection(1); }
    // Settings search: typing on any page searches every setting; Enter goes to the one selected
    bool IsSearching() const { return m_searching; }
    // Jumps to a page / a setting (tests, the search's Enter): `tab` from the sidebar, `rowId` the setting's row
    void GoTo(int tab, int aiSection = -1, int rowId = 0);
    int Tab() const { return m_tab; }
    int AiSection() const { return m_aiSub; }
    // The controller tab: a button test press / Settings capture; true when the panel needs drawing again
    bool OnPad(bool capture, uint32_t buttons);
    // Paddle setup: what one press of the paddle sent (`together` = all in the same reading)
    void OnPaddleCaptured(uint32_t buttons, bool together);
    // The AI's controller layout came back (ok = a reply, else `text` is the error)
    void OnLayoutReady(bool ok, const std::wstring& text, const std::wstring& exe, const std::wstring& title);

    // "Choose an action": a page listing every action under group headings with a one-line description; typing
    // filters it. Opened by the controller's button rows and the wheel slices; `apply` saves the choice.
    // Extra entries shown above the actions (an app's own shortcuts, or the apps to add): `id` is what `apply`
    // gets; `extrasOnly` leaves the actions and the key recorder out.
    struct PickExtra { std::wstring group, title, value, hint, id; };
    void OpenPicker(const std::wstring& title, const std::wstring& current, bool forPad,
                    std::function<void(const std::wstring&)> apply, std::vector<PickExtra> extras = {}, bool extrasOnly = false);
    bool IsCapturing() const { return m_capturing; }
    bool IsEditingText() const { return m_editingText; }
    bool InEditor() const { return m_inEditor; }

private:
    std::vector<SettingsRow> BuildRows();
    std::vector<SettingsRow> BuildGeneral();
    std::vector<SettingsRow> BuildSearch();
    std::vector<SettingsRow> BuildAi();
    std::vector<SettingsRow> BuildHotkeys();
    std::vector<SettingsRow> BuildController();
    std::vector<SettingsRow> BuildWheel();
    bool ActivateWheel(const SettingsRow& row, int dir);
    void AddProject(const std::wstring& folder);   // Settings > AI > Projects: checks the folder, then adds it
    std::vector<SettingsRow> BuildAbout();
    // Pages added with the feature hubs (SettingsPages.cpp)
    std::vector<SettingsRow> BuildAppearance();
    std::vector<SettingsRow> BuildClipboard();
    std::vector<SettingsRow> BuildSnippets();
    std::vector<SettingsRow> BuildWriting();
    std::vector<SettingsRow> BuildWindows();
    std::vector<SettingsRow> BuildScreen();
    std::vector<SettingsRow> BuildAiAll();        // every AI section, one after another (search reads this)
    std::vector<SettingsRow> BuildAiOverview();   // AI: a row per section, each opening it
    std::vector<SettingsRow> ResetPageRows();     // "Reset this page" at the bottom of a page of settings-table rows
    bool ActivateHub(const SettingsRow& row, int dir);   // rows of those pages; true when handled
    bool CommitHubText(int id, const std::wstring& value, const std::wstring& raw);
    bool DeleteHubRow(const SettingsRow& row);
    bool ResetRow(const SettingsRow& row);       // Backspace / the reset arrow: back to the default
    // Search
    struct SearchHit { int tab = 0; int aiSection = -1; int id = 0; std::wstring label, hint, page, section, value, also; };   // also: its name on other pages
    void BuildSearchIndex();
    void SearchChanged();
    void EndSearch();
    std::vector<SettingsRow> BuildSearchResults();
    void MeasureRows(float width, bool tabs);   // hint line counts for the window width
    static std::vector<std::wstring> CloudModelList();
    std::vector<SettingsRow> BuildWelcome();
    void FinishWelcome();
    int TabCount() const;
    bool ActivateController(const SettingsRow& row, int dir);
    std::vector<SettingsRow> BuildMacroEditor();
    std::vector<SettingsRow> BuildLayoutPreview();
    bool ActivateLayout(const SettingsRow& row);
    void OpenMacroEditor(int index);   // -1 = a new macro
    void CloseMacroEditor();
    bool ActivateMacro(const SettingsRow& row, int dir);
    std::vector<SettingsRow> BuildEditor();

    void ClosePicker();
    std::vector<SettingsRow> BuildPicker();
    void PickerFilterChanged();
    bool ActivatePicker(const SettingsRow& row);
    // The picker's "Open an app…" / "Run a skill…" / "Move the window…": a second list for the same slot
    void OpenSubPicker(const std::wstring& title, std::vector<PickExtra> extras, const std::wstring& note);
    static const wchar_t* TypedPickPrefix(int rowId);   // "app:" for kPickApp...; nullptr for other rows
    static bool IsPickRow(int rowId);                   // a row that picks something (Enter applies it)

    void Activate(int rowIndex, int direction);
    void BeginTextEdit(int id, const std::wstring& current);
    void CommitTextEdit();
    void CancelTextEdit();

    void OpenEditor(int bindingIndex);
    void CloseEditor();
    void BeginCapture();
    void EndCapture(bool resume);
    void ValidateDraft();
    bool CanSaveDraft() const;
    void SaveDraft();
    void DeleteBinding(int index);

    void Commit(Change change);
    void NormalizeSelection(int direction);
    void EnsureVisible(float layoutHeight);
    void SetTab(int tab);
    void Toast(const std::wstring& text);

    Services m_services;
    std::vector<SettingsRow> m_rows;
    int m_tab = 0;
    int m_selected = 0;
    float m_scroll = 0.0f;
    float m_lastLayoutHeight = 540.0f;
    // The selection EnsureVisible last scrolled to. Only a new selection (keys, pad, click) moves the view; the mouse
    // wheel can scroll the selected row out of sight without being pulled back on the next redraw.
    int m_ensuredSelected = -1;
    float m_ensuredScroll = -1.0f;

    // Text editing of a single row (endpoint, shortcut target...)
    bool m_editingText = false;
    int m_textRowId = 0;
    Util::TextInput m_text;
    Util::TextInput m_masked;        // what is drawn while an API key is typed (dots)
    void FetchCloudModels();

    // Shortcut editor
    bool m_inEditor = false;
    int m_editIndex = -1;            // -1 = new
    HotkeyBinding m_draft;
    bool m_hasChord = false;
    UINT m_chordMods = 0;
    UINT m_chordVk = 0;
    UINT m_liveMods = 0;             // modifiers currently held while recording
    bool m_capturing = false;
    int m_chordSeverity = 0;         // 0 ok, 1 warning, 2 blocked
    std::wstring m_chordMessage;

    // Controller tab
    int m_padProfile = 0;            // 0 everywhere, 1 Resolve, 2 Wincast
    int m_padLayer = 0;              // Engine::Pad::Layer being edited
    uint32_t m_padLive = 0;          // buttons held right now (button test)
    std::vector<Engine::Pad::Binding> m_padRows;   // what each binding row edits
    int m_paddleCapture = 0;         // 1 / 2: waiting for a press of the left / right paddle
    // Macro editor
    bool m_macroEditing = false;
    int m_macroIndex = -1;           // -1 = new
    Engine::Pad::Macros::Macro m_macroDraft;
    int m_macroWaitMs = 500;
    bool m_captureForMacro = false;  // the key recorder adds a macro step
    // AI layout
    bool m_layoutBusy = false;
    bool m_layoutPreview = false;
    std::wstring m_layoutExe, m_layoutTitle;
    std::vector<Engine::Pad::LayoutAi::Proposal> m_layoutProposals;

    // Action picker
    bool m_picking = false;
    std::wstring m_pickTitle;        // "Wheel · Up", "A · tap"
    std::wstring m_pickCurrent;      // the action the slot has now (marked "Current")
    std::wstring m_pickFilter;
    bool m_pickForPad = true;        // false: the keyboard & mouse wheel, pad-only actions are left out
    std::function<void(const std::wstring&)> m_pickApply;
    std::vector<std::wstring> m_pickIds;   // what each kPickBase row picks
    std::vector<PickExtra> m_pickExtras;    // shown above the actions
    std::vector<std::wstring> m_pickExtraIds;   // what each kPickExtraBase row picks
    bool m_pickExtrasOnly = false;
    std::wstring m_pickExtrasNote;          // where the extras came from ("From your Resolve keyboard settings")
    void OpenAddApp();                      // Controller > Apps > Add an app
    int m_pickReturnSelected = 0;    // where the page that opened the picker was
    float m_pickReturnScroll = 0.0f;
    bool m_captureForPick = false;   // the key recorder records the picked chord

    // Wheel tab
    int m_wheelFor = 0;              // 0 keyboard & mouse, 1 controller
    bool m_captureForWheel = false;  // the key recorder records the wheel's hold shortcut

    // First-run welcome (m_tab is the step while it shows)
    bool m_welcome = false;
    // The tour (before the welcome's steps, or replayed): the page shown, -1 = off
    int m_tour = -1;
    bool m_tourReplay = false;
    ULONGLONG m_tourStart = 0;
    double m_tourTime = -1.0;
    std::vector<Tour::Page> m_tourPages;
    void StartTour(bool replay);
    void EndTour();
    double TourSeconds() const;
    bool TourStill() const;
    Result OnTourKey(UINT vk, bool shift);
    std::wstring m_spokenPage;       // the page a screen reader was last told about
    int m_autostart = -1;            // -1 not checked, 0 off, 1 on, 2 another copy starts with Windows, 3 unknown

    // Feature hubs
    int m_aiSub = -1;                // AI: the open section (-1 = the overview)
    bool m_searching = false;
    std::wstring m_search;
    std::vector<SearchHit> m_searchIndex, m_searchHits;
    int m_searchReturnTab = 0;
    float m_contentWidth = 0.0f;     // the rows' width at the last draw (hint wrapping)
    ULONGLONG m_resetPageUntil = 0;  // "Reset this page" pressed once
    ULONGLONG m_clearClipUntil = 0;  // "Clear clipboard history" pressed once
    ULONGLONG m_forgetGrantsUntil = 0;   // AI > Permissions: "Forget all remembered OKs" pressed once

    std::wstring m_toast;
    ULONGLONG m_toastUntil = 0;
    ULONGLONG m_clearChatsUntil = 0;   // "Delete all saved chats" was pressed once: a second press before this deletes them
};

} // namespace Wincast::UI
