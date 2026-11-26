#pragma once

#include <string>
#include <vector>

namespace Wincast::Util {

// Full path of the running executable.
std::wstring GetExePath();

// Directory containing the running executable (no trailing slash).
std::wstring GetExeDir();

// Per-user data directory (%APPDATA%\Wincast), created on first use.
std::wstring GetDataDir();

// Per-user local (non-roaming) directory (%LOCALAPPDATA%\Wincast) for caches, logs and crash reports.
std::wstring GetLocalDataDir();

// Portable mode: a file named portable.txt next to the executable (dev builds, test folders) keeps config.json and
// the other user files beside the exe. Never in a Store (packaged) install, whose folder is read-only.
bool IsPortable();

// The Store package family name when Wincast runs from its MSIX package; empty for a dev / script install.
std::wstring PackageFamilyName();
bool IsPackaged();

// Where a user file such as config.json lives: %APPDATA%\Wincast, or beside the exe in portable mode.
// Never depends on the current working directory.
std::wstring ResolveUserFile(const std::wstring& fileName);

// Older versions kept config.json (and currency_rates.json) beside the exe, where that copy won. Copies such a file
// into %APPDATA%\Wincast once (when it is newer than the copy there, which is kept as <name>.before-move) and renames
// the old one to <name>.moved. Does nothing in portable mode. Returns the names of the files it moved.
std::vector<std::wstring> MigrateFilesBesideExe();

// The decision behind MigrateFilesBesideExe, for tests: move when the old file exists and is strictly newer than the
// one in the data folder (or that one is missing). CopyFile keeps the time, so a copy that couldn't be renamed
// afterwards (read-only folder) isn't moved again.
bool ShouldMigrate(bool besideExists, bool dataExists, unsigned long long besideTime, unsigned long long dataTime);

} // namespace Wincast::Util

namespace Wincast::Util {

// Appends a line to the file named by the WINCAST_TEST_LOG environment variable (no-op when unset).
// Lets automated runs observe what the app decided without a debugger.
void TestLog(const std::wstring& line);

} // namespace Wincast::Util
