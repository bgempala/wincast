#pragma once

// Read aloud: an AI answer spoken with the Windows voice (SAPI, built into Windows; nothing to install).
// Speak / Stop / Speaking run on the UI thread (an STA); the voice speaks on its own thread.

#include <string>

namespace Wincast::Engine::Speech {

// An answer as it should sound: no Markdown marks, code blocks and links summed up instead of spelled out,
// each line ending as a sentence so the voice pauses between list items. Pure (tested).
std::wstring Speakable(const std::wstring& markdown);

bool Speak(const std::wstring& text);   // stops whatever was being read first; false when Windows has no voice
void Stop();
bool Speaking();

} // namespace Wincast::Engine::Speech
