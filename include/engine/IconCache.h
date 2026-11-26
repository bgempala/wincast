#pragma once

#include "Types.h"
#include <windows.h>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Wincast::Engine {

// Real shell icons for applications and files, loaded on a background thread.
//
// Asking the shell for an icon (above all for Store apps) drags tens of megabytes of Windows code into
// the process. So the launcher never does it itself: a short-lived copy of Wincast.exe renders the
// icons (`--icon-batch`) and exits, and every icon is kept on disk afterwards, so each one is only
// ever extracted once. The launcher just reads small raw bitmaps.
class IconCache {
public:
    struct Icon {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> bgra; // premultiplied alpha
    };

    static IconCache& Instance();

    // Window that receives `message` whenever new icons finished loading.
    void SetNotifyWindow(HWND hwnd, UINT message);

    // Returns the icon if cached; otherwise queues a load and returns nullptr.
    std::shared_ptr<const Icon> Get(const SearchResultItem& item);

    // Entry point of the helper process: reads one source per line from stdin and writes each icon to
    // stdout as (uint32 width, uint32 height, width*height*4 bytes). Width 0 = no icon.
    static int HelperMain();

    // Where the rendered icons are kept between runs.
    static std::wstring DiskCacheDir();
    // Cache file name for a source (changes when an executable is replaced by a newer one).
    static std::wstring DiskKeyFor(const std::wstring& source);

private:
    IconCache() = default;
    void WorkerLoop();
    static std::shared_ptr<Icon> Load(const std::wstring& source);           // in this process: only the helper does this
    static std::shared_ptr<Icon> LoadFromDisk(const std::wstring& source);
    static void SaveToDisk(const std::wstring& source, const Icon& icon);
    static std::vector<std::shared_ptr<Icon>> LoadViaHelper(const std::vector<std::wstring>& sources);
    static std::wstring SourceFor(const SearchResultItem& item);

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::pair<std::wstring, std::wstring>> m_queue; // key, source
    std::unordered_map<std::wstring, std::shared_ptr<Icon>> m_cache; // null = failed
    std::unordered_set<std::wstring> m_pending;
    bool m_workerStarted = false;
    HWND m_notifyWnd = nullptr;
    UINT m_notifyMsg = 0;
};

} // namespace Wincast::Engine
