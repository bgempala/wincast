#pragma once

#include <string>
#include <objidl.h>
#include <windows.h>

namespace Wincast::Util {

// A shell data object for one file (CF_HDROP and friends), the thing other apps accept when you drop a file.
// Null when the path doesn't exist. The caller releases it.
IDataObject* CreateFileDataObject(const std::wstring& path);

// Drags `path` out of Wincast until the mouse button is released or Esc is pressed. Only copy and link are
// offered, never move: dragging from a launcher must not be able to move your files around.
// Returns the drop effect (DROPEFFECT_NONE when cancelled or dropped somewhere that doesn't take files).
// Needs OleInitialize on the calling thread.
DWORD DragFile(const std::wstring& path);

} // namespace Wincast::Util
