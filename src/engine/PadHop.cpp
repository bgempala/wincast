#include "engine/PadHop.h"
#include "engine/Automation.h"
#include "engine/PadInput.h"
#include <objbase.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace Wincast::Engine::Pad::Hop {

int Pick(const std::vector<Candidate>& candidates, POINT from, uint32_t dir, const RECT* window) {
    long windowArea = 0;
    if (window) windowArea = std::max(0L, window->right - window->left) * std::max(0L, window->bottom - window->top);
    int best = -1;
    double bestScore = 0.0;
    int bestOrder = 0;
    for (size_t i = 0; i < candidates.size(); ++i) {
        const RECT& r = candidates[i].rect;
        const long w = r.right - r.left, h = r.bottom - r.top;
        if (w < 6 || h < 6) continue;
        if (windowArea > 0 && static_cast<double>(w) * h > windowArea * 0.5) continue;   // a panel, not a control
        if (from.x >= r.left && from.x < r.right && from.y >= r.top && from.y < r.bottom) continue;   // already here
        const double cx = (r.left + r.right) / 2.0, cy = (r.top + r.bottom) / 2.0;
        double along = 0.0, side = 0.0;
        bool inLine = false;
        switch (dir) {
            case Right: along = cx - from.x; side = std::fabs(cy - from.y); inLine = from.y >= r.top && from.y < r.bottom; break;
            case Left:  along = from.x - cx; side = std::fabs(cy - from.y); inLine = from.y >= r.top && from.y < r.bottom; break;
            case Down:  along = cy - from.y; side = std::fabs(cx - from.x); inLine = from.x >= r.left && from.x < r.right; break;
            case Up:    along = from.y - cy; side = std::fabs(cx - from.x); inLine = from.x >= r.left && from.x < r.right; break;
            default: return -1;
        }
        if (along < 4.0) continue;   // not in that direction
        // in line with the pointer: no side penalty at all; otherwise off to the side costs twice its distance
        const double score = along + (inLine ? 0.0 : 2.0 * side + 30.0);
        if (best < 0 || score < bestScore - 0.5 || (std::fabs(score - bestScore) <= 0.5 && candidates[i].order < bestOrder)) {
            best = static_cast<int>(i);
            bestScore = score;
            bestOrder = candidates[i].order;
        }
    }
    return best;
}

namespace {

struct Job {
    HWND window = nullptr;
    POINT from = {};
    uint32_t dir = 0;
    std::function<void(bool, RECT)> done;
};

std::mutex g_lock;
std::condition_variable g_cv;
bool g_has = false;
Job g_job;
bool g_running = false;
bool g_stop = false;
std::thread g_thread;

// cached controls of the last window
HWND g_cacheWindow = nullptr;
ULONGLONG g_cacheAt = 0;
std::vector<Candidate> g_cache;

// The app's windows that can hold controls the user sees: the window itself plus its visible popups (menus,
// drop-downs, Chrome's popups)
std::vector<HWND> WindowsOf(HWND window) {
    std::vector<HWND> out{ window };
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    struct Ctx { DWORD pid; HWND main; std::vector<HWND>* out; } ctx{ pid, window, &out };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (h == c->main || !IsWindowVisible(h)) return TRUE;
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p != c->pid) return TRUE;
        const LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
        if (!(style & WS_POPUP)) return TRUE;
        RECT r;
        if (!GetWindowRect(h, &r) || r.right - r.left < 20 || r.bottom - r.top < 20) return TRUE;
        if (c->out->size() < 6) c->out->push_back(h);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return out;
}

void Glide(POINT from, POINT to) {
    // a short glide (5 steps over ~50 ms) so the eye follows the jump
    for (int i = 1; i <= 5; ++i) {
        const double t = i / 5.0;
        const double e = 1.0 - (1.0 - t) * (1.0 - t);
        SetCursorPos(static_cast<int>(from.x + (to.x - from.x) * e), static_cast<int>(from.y + (to.y - from.y) * e));
        Sleep(10);
    }
}

void Worker() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        Job job;
        {
            std::unique_lock lock(g_lock);
            // the thread (and UI Automation with it) goes away after a minute without hops
            // decided under the lock, so a request arriving now either finds this thread running or starts a new one
            if (!g_cv.wait_for(lock, std::chrono::seconds(60), [] { return g_has || g_stop; }) || g_stop) {
                g_running = false;
                break;
            }
            job = std::move(g_job);
            g_has = false;
        }
        if (!job.window || !IsWindow(job.window)) { if (job.done) job.done(false, {}); continue; }

        const ULONGLONG now = GetTickCount64();
        if (job.window != g_cacheWindow || now - g_cacheAt > 1500) {
            g_cache.clear();
            int order = 0;
            for (HWND w : WindowsOf(job.window)) {
                for (const RECT& r : Automation::ClickableRects(w, 400, 150)) g_cache.push_back({ r, order++ });
            }
            g_cacheWindow = job.window;
            g_cacheAt = GetTickCount64();
        }
        RECT win = {};
        GetWindowRect(job.window, &win);
        const int pick = Pick(g_cache, job.from, job.dir, &win);
        if (pick < 0) { if (job.done) job.done(false, {}); continue; }
        const RECT r = g_cache[static_cast<size_t>(pick)].rect;
        const POINT to{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
        Glide(job.from, to);
        if (job.done) job.done(true, r);
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

} // namespace

void Request(HWND window, POINT from, uint32_t dir, std::function<void(bool, RECT)> done) {
    std::lock_guard lock(g_lock);
    g_job = Job{ window, from, dir, std::move(done) };   // only the newest request matters
    g_has = true;
    if (!g_running) {
        if (g_thread.joinable()) g_thread.join();
        g_stop = false;
        g_running = true;
        g_thread = std::thread(Worker);
    }
    g_cv.notify_one();
}

void Shutdown() {
    {
        std::lock_guard lock(g_lock);
        g_stop = true;
    }
    g_cv.notify_all();
    if (g_thread.joinable()) g_thread.join();
}

} // namespace Wincast::Engine::Pad::Hop
