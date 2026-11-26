#pragma once

#include <string>

namespace Wincast::Util::AutoStart {

// "Start with Windows" for a script / dev install: the per-user Task Scheduler logon task named "Wincast" (the same
// task install.ps1 makes; the Run key was skipped silently by Explorer on many sign-ins). A Store install uses its
// package's StartupTask instead (through WincastOcr.exe --startup, which has the WinRT runtime).
//
// The Task Scheduler COM API is only loaded in a short-lived helper process (`Wincast.exe --autostart on|off|query`),
// never in the launcher. These functions start that helper and wait for it (a few hundred ms at most).
enum class State { On, Off, OtherCopy, OffByUser, Unknown };   // OtherCopy: the task starts a different Wincast.exe;
                                                                 // OffByUser: a Store install turned off in Windows Settings

State Query();
bool Set(bool on);

// The helper itself: exit code 0 = on / done, 1 = off, 2 = another copy, 3 = failed
int HelperMain(const std::wstring& verb);

} // namespace Wincast::Util::AutoStart
