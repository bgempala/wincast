#include "engine/EverythingIPC.h"
#include "utils/StringUtil.h"
#include <chrono>
#include <cstring>

// Everything's own window-message protocol (what the SDK's Everything64.dll does underneath), so file search through
// Everything works whenever Everything is running, with no DLL to ship or load. A query goes to Everything's hidden
// window as WM_COPYDATA; the results come back as WM_COPYDATA to a message-only window of ours.

namespace Wincast::Engine {

namespace {

constexpr ULONG_PTR kCopyDataQueryW = 2;          // EVERYTHING_IPC_COPYDATAQUERYW
constexpr DWORD kReplyId = 0x57434552;            // our tag for the reply ("WCER")
constexpr DWORD kItemFolder = 0x1;                // EVERYTHING_IPC_FOLDER
constexpr DWORD kItemDrive = 0x2;                 // EVERYTHING_IPC_DRIVE
const wchar_t* const kReplyClass = L"WincastEverythingReply";

#pragma pack(push, 1)
struct QueryHeader {          // EVERYTHING_IPC_QUERYW without its trailing search string
    DWORD replyHwnd;
    DWORD replyCopydataMessage;
    DWORD searchFlags;
    DWORD offset;
    DWORD maxResults;
};
struct ListHeader {           // EVERYTHING_IPC_LISTW without its trailing items
    DWORD totFolders, totFiles, totItems;
    DWORD numFolders, numFiles, numItems;
    DWORD offset;
};
struct Item {                 // EVERYTHING_IPC_ITEMW: offsets are from the start of the list
    DWORD flags;
    DWORD filenameOffset;
    DWORD pathOffset;
};
#pragma pack(pop)

struct Reply {
    std::vector<unsigned char> data;
    bool done = false;
};

LRESULT CALLBACK ReplyProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COPYDATA) {
        auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        auto* reply = reinterpret_cast<Reply*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (reply && cds && cds->dwData == kReplyId && cds->lpData && cds->cbData >= sizeof(ListHeader)) {
            const auto* p = static_cast<const unsigned char*>(cds->lpData);
            reply->data.assign(p, p + cds->cbData);
            reply->done = true;
        }
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Reads a NUL-terminated string at `offset` inside the reply, refusing anything that runs past its end
std::wstring StringAt(const std::vector<unsigned char>& data, DWORD offset) {
    if (offset >= data.size()) return {};
    const auto* start = reinterpret_cast<const wchar_t*>(data.data() + offset);
    const size_t maxChars = (data.size() - offset) / sizeof(wchar_t);
    size_t n = 0;
    while (n < maxChars && start[n]) ++n;
    if (n == maxChars) return {};
    return std::wstring(start, n);
}

} // namespace

EverythingIPC& EverythingIPC::Instance() {
    static EverythingIPC s_instance;
    return s_instance;
}

HWND EverythingIPC::FindEverything() {
    // 1.4 and the 1.5 alpha (which runs side by side under its own class name)
    if (HWND h = FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION", nullptr)) return h;
    return FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION_(1.5a)", nullptr);
}

bool EverythingIPC::IsAvailable() {
    return FindEverything() != nullptr;
}

std::vector<SearchResultItem> EverythingIPC::ParseReply(const std::vector<unsigned char>& data, size_t maxResults) {
    std::vector<SearchResultItem> results;
    if (data.size() < sizeof(ListHeader)) return results;
    ListHeader head;
    std::memcpy(&head, data.data(), sizeof(head));
    const size_t room = (data.size() - sizeof(ListHeader)) / sizeof(Item);
    const size_t count = std::min<size_t>({ head.numItems, room, maxResults });
    for (size_t i = 0; i < count; ++i) {
        Item it;
        std::memcpy(&it, data.data() + sizeof(ListHeader) + i * sizeof(Item), sizeof(it));
        const std::wstring name = StringAt(data, it.filenameOffset);
        const std::wstring path = StringAt(data, it.pathOffset);
        if (name.empty()) continue;
        const bool isDir = (it.flags & (kItemFolder | kItemDrive)) != 0;
        const std::wstring full = path.empty() ? name : path + L"\\" + name;

        SearchResultItem item;
        item.id = full;
        item.type = ItemType::File;
        item.title = name;
        item.subtitle = path;
        item.accessory = isDir ? L"Folder" : L"File (Everything)";
        item.iconGlyph = isDir ? L"\U0001F4C1" : L"\U0001F4C4";
        item.isFolder = isDir;
        item.targetPath = full;
        item.score = 180;
        results.push_back(std::move(item));
    }
    return results;
}

std::vector<SearchResultItem> EverythingIPC::Search(std::wstring_view query, size_t maxResults) {
    const std::wstring trimmed = Util::TrimW(query);
    HWND everything = FindEverything();
    if (trimmed.empty() || !everything || maxResults == 0) return {};

    static const ATOM atom = [] {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = ReplyProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kReplyClass;
        return RegisterClassW(&wc);
    }();
    if (!atom) return {};

    // One message-only window per query, on the calling thread (searches run on a worker thread)
    HWND reply = CreateWindowExW(0, kReplyClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!reply) return {};
    Reply result;
    SetWindowLongPtrW(reply, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&result));

    std::vector<unsigned char> buf(sizeof(QueryHeader) + (trimmed.size() + 1) * sizeof(wchar_t), 0);
    QueryHeader head = {};
    head.replyHwnd = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(reply));   // window handles fit in 32 bits
    head.replyCopydataMessage = kReplyId;
    head.searchFlags = 0;
    head.offset = 0;
    head.maxResults = static_cast<DWORD>(maxResults);
    std::memcpy(buf.data(), &head, sizeof(head));
    std::memcpy(buf.data() + sizeof(head), trimmed.c_str(), trimmed.size() * sizeof(wchar_t));

    COPYDATASTRUCT cds = {};
    cds.dwData = kCopyDataQueryW;
    cds.cbData = static_cast<DWORD>(buf.size());
    cds.lpData = buf.data();
    DWORD_PTR accepted = 0;
    const bool sent = SendMessageTimeoutW(everything, WM_COPYDATA, reinterpret_cast<WPARAM>(reply), reinterpret_cast<LPARAM>(&cds),
                                          SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &accepted) != 0 && accepted;

    // Everything answers asynchronously: wait (pumping only this window) for at most 1.5 s
    if (sent) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        while (!result.done) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) break;
            MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(left), QS_SENDMESSAGE | QS_POSTMESSAGE, MWMO_INPUTAVAILABLE);
            MSG msg;
            while (PeekMessageW(&msg, reply, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            // Sent messages (WM_COPYDATA from Everything) are delivered inside PeekMessage even without a match
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        }
    }
    SetWindowLongPtrW(reply, GWLP_USERDATA, 0);
    DestroyWindow(reply);
    return result.done ? ParseReply(result.data, maxResults) : std::vector<SearchResultItem>{};
}

} // namespace Wincast::Engine
