#pragma once

#include "Types.h"
#include "ui/Renderer.h"
#include "utils/TextInput.h"
#include "engine/PadProfiles.h"
#include "engine/PadMacros.h"
#include "engine/PadLayoutAi.h"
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
    void Close(); // leaving the panel: stop recording, restore shortcuts

    SettingsViewModel BuildModel(bool showCursor, float layoutHeight);
    std::vector<FooterPill> Pills() const;
    std::wstring StatusText() const;
    // The selected row for a screen reader ("Clipboard history, off. Off until you turn it on..."), with the page
    // name when the page changed since the last call
    std::wstring AccessibleText();

    Result OnKeyDown(UINT vk, bool ctrl, bool shift);
    Result OnCaptureKey(UINT vk);   // used while IsCapturing()
    bool OnChar(wchar_t ch);
    void OnClick(float x, float y, float width, float layoutHeight);
    void OnWheel(int notches, float layoutHeight);
    void RebuildRows() { m_rows = BuildRows(); NormalizeSelection(1); }
    // The controller tab: a button test press / Settings capture; true when the panel needs drawing again
    bool OnPad(bool capture, uint32_t buttons);
    // Paddle setup: what one press of the paddle sent (`together` = all in the same reading)
    void OnPaddleCaptured(uint32_t buttons, bool together);
    // The AI's controller layout came back (ok = a reply, else `text` is the error)
    void OnLayoutReady(bool ok, const std::wstring& text, const std::wstring& exe, const std::wstring& title);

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
    std::vector<SettingsRow> BuildAbout();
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
    size_t m_macroActionPick = 0;    // index into the actions a macro can run
    bool m_captureForMacro = false;  // the key recorder adds a macro step
    // AI layout
    bool m_layoutBusy = false;
    bool m_layoutPreview = false;
    std::wstring m_layoutExe, m_layoutTitle;
    std::vector<Engine::Pad::LayoutAi::Proposal> m_layoutProposals;

    // First-run welcome (m_tab is the step while it shows)
    bool m_welcome = false;
    std::wstring m_spokenPage;       // the page a screen reader was last told about
    int m_autostart = -1;            // -1 not checked, 0 off, 1 on, 2 another copy starts with Windows, 3 unknown

    std::wstring m_toast;
    ULONGLONG m_toastUntil = 0;
    ULONGLONG m_clearChatsUntil = 0;   // "Delete all saved chats" was pressed once: a second press before this deletes them
};

} // namespace Wincast::UI
