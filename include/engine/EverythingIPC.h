#pragma once

#include "Types.h"
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>

namespace Wincast::Engine {

// File search through Everything (voidtools), when it is running. Talks to Everything over its own window-message IPC,
// the protocol its SDK DLL uses underneath, so nothing extra is shipped or loaded.
class EverythingIPC {
public:
    static EverythingIPC& Instance();

    bool IsAvailable();
    // Blocks for up to ~1.5 s; call from a worker thread (it pumps messages for its own message-only window)
    std::vector<SearchResultItem> Search(std::wstring_view query, size_t maxResults = 10);

    // Turns an EVERYTHING_IPC_LISTW reply into results; bounds-checked against the reply size (for tests)
    static std::vector<SearchResultItem> ParseReply(const std::vector<unsigned char>& data, size_t maxResults);

private:
    EverythingIPC() = default;
    static HWND FindEverything();
};

} // namespace Wincast::Engine
