#pragma once

#include <windows.h>

namespace Wincast {

// Marks keystrokes that Wincast sends itself ("WINC"), so its own keyboard hook never mistakes them for typing.
inline constexpr ULONG_PTR kOwnInputTag = 0x57494E43;

} // namespace Wincast
