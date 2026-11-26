#pragma once

#include <string>
#include <vector>
#include <windows.h>

namespace Wincast::Engine::FolderJump {

// "Open" / "Save as" dialogs in any app: press the shortcut, pick one of the folders you already have open in
// File Explorer, and the dialog jumps there instead of you clicking through the tree.

// Is `hwnd` a standard Open / Save file dialog?
bool IsFileDialog(HWND hwnd);

// Folders open in File Explorer windows right now (de-duplicated), followed by Desktop, Documents and Downloads.
// Needs a COM apartment on the calling thread.
std::vector<std::wstring> CandidateFolders();

// The folder shown in the File Explorer window `hwnd` (with tabs: the first tab Explorer reports for it). Empty when it
// isn't an Explorer window or shows something that isn't a folder on disk (This PC, Home). Needs a COM apartment.
std::wstring FolderOfWindow(HWND hwnd);

// "file:///C:/Users/a%20b" -> "C:\Users\a b". Empty for anything that isn't a folder on disk.
std::wstring PathFromLocationUrl(const std::wstring& url);

// Navigates the dialog to `folder`: types the path in the file-name box, presses Enter, then puts back what was
// typed there before. Blocks for a few hundred milliseconds: call it from a worker thread.
bool JumpDialogTo(HWND dialog, const std::wstring& folder);

} // namespace Wincast::Engine::FolderJump
