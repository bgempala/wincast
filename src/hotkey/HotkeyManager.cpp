#include "hotkey/HotkeyManager.h"
#include "hotkey/HotkeyRules.h"
#include "Config.h"
#include "utils/StringUtil.h"
#include "utils/Log.h"

namespace Wincast::Hotkey {

HotkeyManager& HotkeyManager::Instance() {
    static HotkeyManager s_instance;
    return s_instance;
}

HotkeyManager::HotkeyManager() {}

bool HotkeyManager::ParseHotkey(std::wstring_view keyStr, UINT& outMods, UINT& outVk) {
    std::wstring lower = Util::ToLowerW(Util::TrimW(keyStr));
    if (lower.empty() || lower == L"win") {
        outMods = 0;
        outVk = 0;
        return true;
    }

    UINT mods = 0, vk = 0;
    if (!ParseChord(lower, mods, vk)) return false;
    outMods = mods | MOD_NOREPEAT;
    outVk = vk;
    return true;
}

bool HotkeyManager::RegisterGlobalHotkeys(HWND hwnd) {
    const bool ok = RegisterActivation(hwnd);
    RegisterWriting(hwnd); // after the activation key: registering that one clears all of them
    RegisterFolderJump(hwnd);
    RegisterOcr(hwnd);
    RegisterClipboard(hwnd);
    return ok;
}

void HotkeyManager::RegisterOcr(HWND hwnd) {
    RegisterFeatureKey(hwnd, HOTKEY_ID_OCR, &AppConfig::ocrHotkey, kOcrFallbacks, m_ocrStatus);
}

void HotkeyManager::RegisterClipboard(HWND hwnd) {
    if (!ConfigManager::Instance().GetConfig().clipboardHistory) {
        m_clipboardStatus = BindingStatus{};
        UnregisterHotKey(hwnd, HOTKEY_ID_CLIPBOARD);
        return;
    }
    RegisterFeatureKey(hwnd, HOTKEY_ID_CLIPBOARD, &AppConfig::clipboardHotkey, kClipboardFallbacks, m_clipboardStatus);
}

void HotkeyManager::RegisterWriting(HWND hwnd) {
    RegisterFeatureKey(hwnd, HOTKEY_ID_WRITING, &AppConfig::writingHotkey, kWritingFallbacks, m_writingStatus);
}

void HotkeyManager::RegisterFolderJump(HWND hwnd) {
    RegisterFeatureKey(hwnd, HOTKEY_ID_FOLDERJUMP, &AppConfig::folderJumpHotkey, kFolderJumpFallbacks, m_folderJumpStatus);
}

// Registers a feature's own shortcut. When the untouched default belongs to another program, the first free
// alternative is used (and remembered) instead of leaving the feature silently dead.
void HotkeyManager::RegisterFeatureKey(HWND hwnd, int id, std::wstring AppConfig::* field,
                                       std::span<const wchar_t* const> fallbacks, BindingStatus& status) {
    status = BindingStatus{};
    UnregisterHotKey(hwnd, id);

    const std::wstring keys = Util::TrimW(ConfigManager::Instance().GetConfig().*field);
    if (keys.empty()) return; // turned off

    UINT mods = 0, vk = 0;
    if (!ParseChord(keys, mods, vk)) {
        status.message = L"Couldn't understand “" + keys + L"”.";
        return;
    }
    ChordCheck check = CheckChord(mods, vk);
    if (check.severity == Severity::Blocked) {
        status.message = check.message;
        return;
    }
    if (!RegisterHotKey(hwnd, id, mods | MOD_NOREPEAT, vk)) {
        const bool taken = GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
        if (taken && keys == AppConfig{}.*field) {
            for (const wchar_t* alt : fallbacks) {
                UINT am = 0, av = 0;
                if (!ParseChord(alt, am, av) || CheckChord(am, av).severity != Severity::Ok) continue;
                if (!RegisterHotKey(hwnd, id, am | MOD_NOREPEAT, av)) continue;
                ConfigManager::Instance().GetMutableConfig().*field = alt;
                ConfigManager::Instance().Save();
                status.registered = true;
                status.message = keys + L" is used by another program, so Wincast picked " + alt + L".";
                Log::Info("hotkey", status.message);
                return;
            }
        }
        status.message = taken ? L"Another program already uses this shortcut." : L"Windows refused this shortcut.";
        Log::Warn("hotkey", keys + L": " + status.message);
        return;
    }
    status.registered = true;
    if (check.severity == Severity::Warning) status.message = check.message;
}

bool HotkeyManager::RegisterActivation(HWND hwnd) {
    const auto& config = ConfigManager::Instance().GetConfig();
    std::wstring keyStr = Util::ToLowerW(Util::TrimW(config.activationKey));

    m_activationMods = m_activationVk = 0;
    if (keyStr.empty() || keyStr == L"win") {
        return true;
    }

    UINT mods = 0;
    UINT vk = 0;
    if (ParseHotkey(keyStr, mods, vk) && vk != 0) {
        UnregisterGlobalHotkeys(hwnd);
        m_activationMods = mods & ~static_cast<UINT>(MOD_NOREPEAT);
        m_activationVk = vk;
        return RegisterHotKey(hwnd, HOTKEY_ID_ACTIVATE, mods, vk) != FALSE;
    }

    return false;
}

void HotkeyManager::UnregisterGlobalHotkeys(HWND hwnd) {
    UnregisterHotKey(hwnd, HOTKEY_ID_ACTIVATE);
    UnregisterHotKey(hwnd, HOTKEY_ID_WRITING);
    UnregisterHotKey(hwnd, HOTKEY_ID_FOLDERJUMP);
    UnregisterHotKey(hwnd, HOTKEY_ID_OCR);
    UnregisterHotKey(hwnd, HOTKEY_ID_CLIPBOARD);
}

void HotkeyManager::UnregisterBindings(HWND hwnd) {
    for (int id : m_registeredIds) UnregisterHotKey(hwnd, id);
    m_registeredIds.clear();
}

std::vector<BindingStatus> HotkeyManager::ApplyBindings(HWND hwnd, const std::vector<HotkeyBinding>& bindings) {
    UnregisterBindings(hwnd);
    m_bindings = bindings;
    m_status.assign(bindings.size(), BindingStatus{});

    struct Taken { UINT mods; UINT vk; };
    std::vector<Taken> taken;
    if (m_activationVk != 0) taken.push_back({ m_activationMods, m_activationVk });

    for (size_t i = 0; i < bindings.size(); ++i) {
        BindingStatus& st = m_status[i];

        UINT mods = 0, vk = 0;
        if (!ParseChord(bindings[i].keys, mods, vk)) {
            st.message = L"Couldn't understand “" + bindings[i].keys + L"”.";
            continue;
        }

        ChordCheck check = CheckChord(mods, vk);
        if (check.severity == Severity::Blocked) {
            st.message = check.message;
            continue;
        }

        bool duplicate = false;
        for (const auto& t : taken) {
            if (t.mods == mods && t.vk == vk) duplicate = true;
        }
        if (duplicate) {
            st.message = L"Already used by another Wincast shortcut.";
            continue;
        }

        int id = HOTKEY_ID_BINDING_BASE + static_cast<int>(i);
        if (!RegisterHotKey(hwnd, id, mods | MOD_NOREPEAT, vk)) {
            st.message = (GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED)
                ? L"Another program already uses this shortcut."
                : L"Windows refused this shortcut.";
            continue;
        }

        taken.push_back({ mods, vk });
        m_registeredIds.push_back(id);
        st.registered = true;
        if (check.severity == Severity::Warning) st.message = check.message;
    }
    return m_status;
}

void HotkeyManager::SuspendBindings(HWND hwnd) {
    UnregisterBindings(hwnd);
    UnregisterGlobalHotkeys(hwnd);
}

void HotkeyManager::ResumeBindings(HWND hwnd) {
    RegisterGlobalHotkeys(hwnd);
    ApplyBindings(hwnd, ConfigManager::Instance().GetConfig().hotkeys);
}

bool HotkeyManager::IsFreeSystemWide(HWND hwnd, UINT mods, UINT vk) {
    constexpr int kProbeId = 1999;
    if (!RegisterHotKey(hwnd, kProbeId, mods | MOD_NOREPEAT, vk)) return false;
    UnregisterHotKey(hwnd, kProbeId);
    return true;
}

int HotkeyManager::BindingIndexForId(int hotkeyId) const {
    int index = hotkeyId - HOTKEY_ID_BINDING_BASE;
    if (index < 0 || index >= static_cast<int>(m_bindings.size())) return -1;
    return index;
}

} // namespace Wincast::Hotkey
