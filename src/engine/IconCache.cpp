#include "engine/IconCache.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>

namespace Wincast::Engine {

namespace {
    constexpr int kIconSize = 64;
    constexpr size_t kMaxCached = 160;          // 160 icons of 16 KB
    constexpr uint32_t kMagic = 0x31434957;     // "WIC1"
    constexpr size_t kMaxIconBytes = 256 * 256 * 4;
    constexpr size_t kBatch = 8;                // icons per helper process

    // Run-time release helper for COM pointers
    template <class T>
    struct ComPtr {
        T* p = nullptr;
        ~ComPtr() { if (p) p->Release(); }
        T** operator&() { return &p; }
        T* operator->() const { return p; }
        explicit operator bool() const { return p != nullptr; }
    };

    uint64_t Fnv1a(const std::wstring& s) {
        uint64_t h = 1469598103934665603ull;
        for (wchar_t c : s) {
            h ^= static_cast<uint64_t>(c);
            h *= 1099511628211ull;
        }
        return h;
    }

    std::wstring Hex(uint64_t v) {
        wchar_t buf[24];
        swprintf_s(buf, L"%016llx", v);
        return buf;
    }

    bool ReadExact(HANDLE h, void* dst, size_t bytes) {
        auto* p = static_cast<uint8_t*>(dst);
        while (bytes > 0) {
            DWORD n = 0;
            if (!ReadFile(h, p, static_cast<DWORD>(std::min<size_t>(bytes, 1 << 16)), &n, nullptr) || n == 0) return false;
            p += n;
            bytes -= n;
        }
        return true;
    }

    bool WriteExact(HANDLE h, const void* src, size_t bytes) {
        auto* p = static_cast<const uint8_t*>(src);
        while (bytes > 0) {
            DWORD n = 0;
            if (!WriteFile(h, p, static_cast<DWORD>(std::min<size_t>(bytes, 1 << 16)), &n, nullptr) || n == 0) return false;
            p += n;
            bytes -= n;
        }
        return true;
    }
}

IconCache& IconCache::Instance() {
    // Intentionally leaked: the worker thread may still be running at process exit.
    static IconCache* s_instance = new IconCache();
    return *s_instance;
}

void IconCache::SetNotifyWindow(HWND hwnd, UINT message) {
    std::lock_guard lock(m_mutex);
    m_notifyWnd = hwnd;
    m_notifyMsg = message;
}

std::wstring IconCache::SourceFor(const SearchResultItem& item) {
    if (item.type == ItemType::Application) {
        if (item.id.rfind(L"uwp_", 0) == 0) {
            return item.executionArg; // shell:AppsFolder\<AUMID>
        }
        const std::wstring& target = item.targetPath;
        if (target.empty() || target.back() == L':') return {};
        if (target.find(L'\\') == std::wstring::npos) {
            // "calc.exe" and friends: resolve through PATH
            wchar_t found[MAX_PATH] = { 0 };
            if (SearchPathW(nullptr, target.c_str(), nullptr, MAX_PATH, found, nullptr) > 0) return found;
            return {};
        }
        return target;
    }
    if (item.type == ItemType::File) return item.targetPath;
    return {};
}

std::shared_ptr<const IconCache::Icon> IconCache::Get(const SearchResultItem& item) {
    if (item.type != ItemType::Application && item.type != ItemType::File) return nullptr;

    std::lock_guard lock(m_mutex);
    auto it = m_cache.find(item.id);
    if (it != m_cache.end()) return it->second;
    if (m_pending.count(item.id)) return nullptr;

    std::wstring source = SourceFor(item);
    if (source.empty()) {
        m_cache[item.id] = nullptr;
        return nullptr;
    }

    m_pending.insert(item.id);
    m_queue.emplace_back(item.id, std::move(source));
    if (!m_workerStarted) { // a detached std::thread is never joinable again, so track it ourselves
        m_workerStarted = true;
        std::thread([this]() { WorkerLoop(); }).detach();
    }
    m_cv.notify_one();
    return nullptr;
}

// ---- Disk cache -------------------------------------------------------------------------------

std::wstring IconCache::DiskCacheDir() {
    PWSTR local = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) && local) dir = local;
    CoTaskMemFree(local);
    if (dir.empty()) return {};
    return dir + L"\\Wincast\\icons";
}

std::wstring IconCache::DiskKeyFor(const std::wstring& source) {
    std::wstring keyed = Util::ToLowerW(source);
    // A replaced program gets a fresh icon: its timestamp is part of the key
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (source.find(L':') == 1 && GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &data)) {
        keyed += L"|" + std::to_wstring((static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime);
    }
    return Hex(Fnv1a(keyed)) + L".ico32";
}

std::shared_ptr<IconCache::Icon> IconCache::LoadFromDisk(const std::wstring& source) {
    const std::wstring dir = DiskCacheDir();
    if (dir.empty()) return nullptr;
    std::ifstream file(std::filesystem::path(dir + L"\\" + DiskKeyFor(source)), std::ios::binary);
    if (!file) return nullptr;

    uint32_t header[3] = {};
    file.read(reinterpret_cast<char*>(header), sizeof(header));
    if (!file || header[0] != kMagic || header[1] == 0 || header[2] == 0 || header[1] > 256 || header[2] > 256) return nullptr;

    auto icon = std::make_shared<Icon>();
    icon->width = static_cast<int>(header[1]);
    icon->height = static_cast<int>(header[2]);
    icon->bgra.resize(static_cast<size_t>(header[1]) * header[2] * 4);
    file.read(reinterpret_cast<char*>(icon->bgra.data()), static_cast<std::streamsize>(icon->bgra.size()));
    if (!file) return nullptr;
    return icon;
}

void IconCache::SaveToDisk(const std::wstring& source, const Icon& icon) {
    const std::wstring dir = DiskCacheDir();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dir), ec);

    std::ofstream file(std::filesystem::path(dir + L"\\" + DiskKeyFor(source)), std::ios::binary | std::ios::trunc);
    if (!file) return;
    const uint32_t header[3] = { kMagic, static_cast<uint32_t>(icon.width), static_cast<uint32_t>(icon.height) };
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    file.write(reinterpret_cast<const char*>(icon.bgra.data()), static_cast<std::streamsize>(icon.bgra.size()));
}

// ---- Rendering (helper process only) ----------------------------------------------------------

std::shared_ptr<IconCache::Icon> IconCache::Load(const std::wstring& source) {
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(source.c_str(), nullptr, IID_PPV_ARGS(&factory))) || !factory) {
        return nullptr;
    }

    HBITMAP hbm = nullptr;
    SIZE size = { kIconSize, kIconSize };
    if (FAILED(factory->GetImage(size, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm)) || !hbm) {
        return nullptr;
    }

    BITMAP bm = {};
    std::shared_ptr<Icon> icon;
    if (GetObjectW(hbm, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0 &&
        static_cast<size_t>(bm.bmWidth) * bm.bmHeight * 4 <= kMaxIconBytes) {
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = bm.bmWidth;
        bi.bmiHeader.biHeight = -bm.bmHeight; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;

        icon = std::make_shared<Icon>();
        icon->width = bm.bmWidth;
        icon->height = bm.bmHeight;
        icon->bgra.resize(static_cast<size_t>(bm.bmWidth) * bm.bmHeight * 4);

        HDC hdc = GetDC(nullptr);
        int rows = GetDIBits(hdc, hbm, 0, bm.bmHeight, icon->bgra.data(), &bi, DIB_RGB_COLORS);
        ReleaseDC(nullptr, hdc);

        if (rows == 0) {
            icon.reset();
        } else {
            // Bitmaps without an alpha channel come back with alpha = 0 everywhere.
            bool anyAlpha = false;
            for (size_t i = 3; i < icon->bgra.size(); i += 4) {
                if (icon->bgra[i] != 0) { anyAlpha = true; break; }
            }
            if (!anyAlpha) {
                for (size_t i = 3; i < icon->bgra.size(); i += 4) icon->bgra[i] = 255;
            }
        }
    }
    DeleteObject(hbm);
    return icon;
}

int IconCache::HelperMain() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE || !out || out == INVALID_HANDLE_VALUE) return 1;

    // All sources arrive up front (small), then the icons go out one after the other
    std::string input;
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(in, buf, sizeof(buf), &n, nullptr) && n > 0) input.append(buf, n);

    size_t start = 0;
    while (start < input.size()) {
        size_t end = input.find('\n', start);
        if (end == std::string::npos) end = input.size();
        std::wstring source = Util::TrimW(Util::ToWide(input.substr(start, end - start)));
        start = end + 1;
        if (source.empty()) continue;

        auto icon = Load(source);
        const uint32_t header[2] = { icon ? static_cast<uint32_t>(icon->width) : 0u, icon ? static_cast<uint32_t>(icon->height) : 0u };
        if (!WriteExact(out, header, sizeof(header))) return 1;
        if (icon && !WriteExact(out, icon->bgra.data(), icon->bgra.size())) return 1;
    }
    return 0;
}

// ---- Launcher side ----------------------------------------------------------------------------

std::vector<std::shared_ptr<IconCache::Icon>> IconCache::LoadViaHelper(const std::vector<std::wstring>& sources) {
    std::vector<std::shared_ptr<Icon>> icons(sources.size());
    if (sources.empty()) return icons;

    const std::wstring exe = Util::GetExeDir() + L"\\Wincast.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return icons;

    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
    HANDLE outRead = nullptr, outWrite = nullptr, inRead = nullptr, inWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0)) return icons;
    if (!CreatePipe(&inRead, &inWrite, &sa, 0)) {
        CloseHandle(outRead);
        CloseHandle(outWrite);
        return icons;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmd = L"\"" + exe + L"\" --icon-batch";
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = inRead;
    si.hStdOutput = outWrite;
    si.hStdError = outWrite;
    PROCESS_INFORMATION pi = {};
    const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi);
    CloseHandle(outWrite);
    CloseHandle(inRead);
    if (!started) {
        CloseHandle(outRead);
        CloseHandle(inWrite);
        return icons;
    }
    CloseHandle(pi.hThread);

    std::string request;
    for (const auto& s : sources) {
        std::wstring clean = s;
        for (auto& c : clean) if (c == L'\r' || c == L'\n') c = L' ';
        request += Util::ToUtf8(clean) + "\n";
    }
    WriteExact(inWrite, request.data(), request.size());
    CloseHandle(inWrite); // end of input: the helper starts rendering

    // Watchdog: a hung shell extension must not hold the worker thread for ever
    std::atomic<bool> finished{ false };
    std::thread watchdog([&] {
        for (int i = 0; i < 300 && !finished; ++i) Sleep(100); // 30 s
        if (!finished) TerminateProcess(pi.hProcess, 1);
    });

    for (size_t i = 0; i < sources.size(); ++i) {
        uint32_t header[2] = {};
        if (!ReadExact(outRead, header, sizeof(header))) break;
        if (header[0] == 0 || header[1] == 0) continue; // no icon for this one
        if (header[0] > 256 || header[1] > 256) break;
        auto icon = std::make_shared<Icon>();
        icon->width = static_cast<int>(header[0]);
        icon->height = static_cast<int>(header[1]);
        icon->bgra.resize(static_cast<size_t>(header[0]) * header[1] * 4);
        if (!ReadExact(outRead, icon->bgra.data(), icon->bgra.size())) break;
        icons[i] = std::move(icon);
    }
    finished = true;
    watchdog.join();
    CloseHandle(outRead);
    WaitForSingleObject(pi.hProcess, 2000);
    CloseHandle(pi.hProcess);
    return icons;
}

void IconCache::WorkerLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); // never compete with the foreground app

    for (;;) {
        // Take a handful of jobs at once: one helper process renders them all
        std::vector<std::pair<std::wstring, std::wstring>> jobs;
        {
            std::unique_lock lock(m_mutex);
            m_cv.wait(lock, [this] { return !m_queue.empty(); });
            while (!m_queue.empty() && jobs.size() < kBatch) {
                jobs.push_back(std::move(m_queue.front()));
                m_queue.pop_front();
            }
        }

        std::vector<std::shared_ptr<Icon>> icons(jobs.size());
        std::vector<size_t> missing;
        for (size_t i = 0; i < jobs.size(); ++i) {
            icons[i] = LoadFromDisk(jobs[i].second);
            if (!icons[i]) missing.push_back(i);
        }
        if (!missing.empty()) {
            std::vector<std::wstring> sources;
            for (size_t i : missing) sources.push_back(jobs[i].second);
            auto rendered = LoadViaHelper(sources);
            for (size_t k = 0; k < missing.size(); ++k) {
                if (rendered[k]) {
                    SaveToDisk(sources[k], *rendered[k]);
                    icons[missing[k]] = std::move(rendered[k]);
                }
            }
        }

        HWND notify = nullptr;
        UINT msg = 0;
        bool any = false;
        {
            std::lock_guard lock(m_mutex);
            for (size_t i = 0; i < jobs.size(); ++i) {
                if (m_cache.size() >= kMaxCached) m_cache.clear();
                m_cache[jobs[i].first] = icons[i];
                m_pending.erase(jobs[i].first);
                any = any || icons[i] != nullptr;
            }
            notify = m_notifyWnd;
            msg = m_notifyMsg;
        }
        if (any && notify && IsWindow(notify)) {
            PostMessageW(notify, msg, 0, 0);
        }
    }
}

} // namespace Wincast::Engine
