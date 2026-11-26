#include "engine/Media.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <algorithm>
#include <cmath>

namespace Wincast::Engine::Media {

namespace {

void TapKey(WORD vk) {
    INPUT in[2] = {};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[1].ki.wVk = vk;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

// The default speaker's volume control. COM objects are released as soon as the call is done; only the audio
// DLLs stay loaded, and only after the first volume request.
template <class Fn>
bool WithEndpoint(Fn&& fn) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioEndpointVolume* volume = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator),
                                   reinterpret_cast<void**>(&enumerator))) &&
        SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) &&
        SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&volume)))) {
        ok = fn(volume);
    }
    if (volume) volume->Release();
    if (device) device->Release();
    if (enumerator) enumerator->Release();
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}

} // namespace

int GetVolume() {
    int result = -1;
    WithEndpoint([&](IAudioEndpointVolume* v) {
        float level = 0;
        if (FAILED(v->GetMasterVolumeLevelScalar(&level))) return false;
        result = static_cast<int>(std::lround(level * 100.0f));
        return true;
    });
    return result;
}

bool Control(const std::wstring& actionIn, int level, std::wstring& message) {
    const std::wstring action = Util::ToLowerW(Util::TrimW(actionIn));

    auto setLevel = [&](int percent) {
        percent = std::clamp(percent, 0, 100);
        const bool ok = WithEndpoint([&](IAudioEndpointVolume* v) {
            if (percent > 0) v->SetMute(FALSE, nullptr);
            return SUCCEEDED(v->SetMasterVolumeLevelScalar(static_cast<float>(percent) / 100.0f, nullptr));
        });
        message = ok ? L"Volume " + std::to_wstring(percent) + L"%" : L"Couldn't change the volume";
        return ok;
    };

    if (action == L"play_pause" || action == L"play" || action == L"pause") { TapKey(VK_MEDIA_PLAY_PAUSE); message = L"Play / pause"; return true; }
    if (action == L"next")     { TapKey(VK_MEDIA_NEXT_TRACK); message = L"Next track"; return true; }
    if (action == L"previous") { TapKey(VK_MEDIA_PREV_TRACK); message = L"Previous track"; return true; }
    if (action == L"stop")     { TapKey(VK_MEDIA_STOP); message = L"Stopped playback"; return true; }
    if (action == L"mute" || action == L"unmute") {
        const bool mute = action == L"mute";
        const bool ok = WithEndpoint([&](IAudioEndpointVolume* v) { return SUCCEEDED(v->SetMute(mute ? TRUE : FALSE, nullptr)); });
        if (!ok) TapKey(VK_VOLUME_MUTE);
        message = mute ? L"Muted" : L"Unmuted";
        return true;
    }
    if (action == L"set_volume") {
        if (level < 0) { message = L"No volume level given"; return false; }
        return setLevel(level);
    }
    if (action == L"volume_up" || action == L"volume_down") {
        const int step = level > 0 ? std::min(level, 50) : 10;
        const int now = GetVolume();
        if (now < 0) { // no endpoint access: fall back to the volume keys (2% each)
            for (int i = 0; i < step / 2; ++i) TapKey(action == L"volume_up" ? VK_VOLUME_UP : VK_VOLUME_DOWN);
            message = action == L"volume_up" ? L"Volume up" : L"Volume down";
            return true;
        }
        return setLevel(action == L"volume_up" ? now + step : now - step);
    }
    message = L"Unknown media action “" + actionIn + L"”";
    return false;
}

} // namespace Wincast::Engine::Media
