#pragma once

#include <string>

namespace Wincast::Engine::Media {

// Music / video playback and the speaker volume, for the AI's media_control tool.
// action: play_pause, next, previous, stop, mute, unmute, volume_up, volume_down, set_volume (with level 0-100).
// `message` says what happened, e.g. "Volume 40%". Call from a worker thread (uses COM for the volume).
bool Control(const std::wstring& action, int level, std::wstring& message);

// Current speaker volume 0-100, or -1 when it can't be read.
int GetVolume();

} // namespace Wincast::Engine::Media
