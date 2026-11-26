#pragma once

#include "Types.h"
#include <windows.h>
#include <span>
#include <string_view>
#include <string>
#include <vector>

namespace Wincast::Hotkey {

constexpr int HOTKEY_ID_ACTIVATE = 1001;
constexpr int HOTKEY_ID_WRITING = 1002;   // the Writing tools shortcut
constexpr int HOTKEY_ID_FOLDERJUMP = 1003; // jump an Open / Save dialog to an open folder
constexpr int HOTKEY_ID_OCR = 1004;        // read the text in a part of the screen
constexpr int HOTKEY_ID_CLIPBOARD = 1005;  // clipboard history
constexpr int HOTKEY_ID_BINDING_BASE = 2000;

struct BindingStatus {
    bool registered = false;
    std::wstring message;   // why it isn't active, or a warning when it is
};

class HotkeyManager {
public:
    static HotkeyManager& Instance();

    // Activation shortcut (Alt+Space and friends). "Win" is handled by the keyboard hook instead.
    bool RegisterGlobalHotkeys(HWND hwnd);
    void UnregisterGlobalHotkeys(HWND hwnd);
    bool ParseHotkey(std::wstring_view keyStr, UINT& outMods, UINT& outVk);

    // User-defined shortcuts. They work system-wide for as long as Wincast is running, with no need
    // to open the bar first. Returns one status per binding (same order).
    std::vector<BindingStatus> ApplyBindings(HWND hwnd, const std::vector<HotkeyBinding>& bindings);
    const std::vector<BindingStatus>& Statuses() const { return m_status; }

    // While the settings panel records a new shortcut, the existing ones must not fire.
    void SuspendBindings(HWND hwnd);
    void ResumeBindings(HWND hwnd);

    // Why the Writing tools shortcut isn't active (empty message + registered = fine, or turned off).
    const BindingStatus& WritingStatus() const { return m_writingStatus; }
    const BindingStatus& FolderJumpStatus() const { return m_folderJumpStatus; }
    const BindingStatus& OcrStatus() const { return m_ocrStatus; }
    const BindingStatus& ClipboardStatus() const { return m_clipboardStatus; }

    // Asks Windows whether nobody else owns this chord (registers and immediately releases it).
    bool IsFreeSystemWide(HWND hwnd, UINT mods, UINT vk);

    // -1 when `hotkeyId` isn't one of our bindings.
    int BindingIndexForId(int hotkeyId) const;

private:
    HotkeyManager();
    void UnregisterBindings(HWND hwnd);
    bool RegisterActivation(HWND hwnd);
    void RegisterWriting(HWND hwnd);
    void RegisterFolderJump(HWND hwnd);
    void RegisterOcr(HWND hwnd);
    void RegisterClipboard(HWND hwnd);
    void RegisterFeatureKey(HWND hwnd, int id, std::wstring AppConfig::* field,
                            std::span<const wchar_t* const> fallbacks, BindingStatus& status);

    BindingStatus m_writingStatus;
    BindingStatus m_folderJumpStatus;
    BindingStatus m_ocrStatus;
    BindingStatus m_clipboardStatus;
    std::vector<int> m_registeredIds;
    std::vector<HotkeyBinding> m_bindings;
    std::vector<BindingStatus> m_status;
    UINT m_activationMods = 0;
    UINT m_activationVk = 0;
};

} // namespace Wincast::Hotkey
