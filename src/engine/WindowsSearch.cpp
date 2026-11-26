#include "engine/WindowsSearch.h"
#include "utils/StringUtil.h"
#include "utils/PathUtil.h"
#include <objbase.h>
#include <oleauto.h>
#include <searchapi.h>
#include <oledb.h>
#include <msdasc.h>
#include <algorithm>
#include <cstddef>
#include <filesystem>

namespace Wincast::Engine::WindowsSearch {

namespace {

template <class T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { if (p) p->Release(); }
    T** operator&() { if (p) { p->Release(); p = nullptr; } return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

struct ComScope {
    bool initialised = false;
    ComScope() { initialised = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)); }
    ~ComScope() { if (initialised) CoUninitialize(); }
};

// OLE DB constants written out so no extra import library is needed
const CLSID kMsDataInitialize = { 0x2206CDB0, 0x19C1, 0x11D1, { 0x89, 0xE0, 0x00, 0xC0, 0x4F, 0xD7, 0xA8, 0x29 } };
const GUID kDbGuidDefault = { 0xC8B521FB, 0x5CF3, 0x11CE, { 0xAD, 0xE5, 0x00, 0xAA, 0x00, 0x44, 0x77, 0x3D } };

constexpr size_t kCols = 3;
constexpr size_t kColChars = 1100;

struct ColBuf {
    DBSTATUS status;
    wchar_t value[kColChars];
};
struct RowBuf {
    ColBuf col[kCols];
};

struct Hit {
    std::wstring path;
    std::wstring name;
    std::wstring type;
};

std::wstring EscapeSql(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        out += c;
        if (c == L'\'') out += L'\'';
    }
    return out;
}

// Words only: letters, digits and a few joiners. Everything else would be query syntax.
std::vector<std::wstring> Words(const std::wstring& query) {
    std::vector<std::wstring> words;
    std::wstring cur;
    for (wchar_t c : query) {
        if (iswalnum(c) || c == L'_' || c == L'-' || c == L'.') {
            cur += c;
        } else if (!cur.empty()) {
            words.push_back(std::move(cur));
            cur.clear();
        }
    }
    if (!cur.empty()) words.push_back(std::move(cur));
    if (words.size() > 6) words.resize(6);
    return words;
}

bool OpenSession(ComPtr<IUnknown>& session) {
    ComPtr<ISearchManager> manager;
    if (FAILED(CoCreateInstance(__uuidof(CSearchManager), nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&manager))) || !manager) return false;

    ComPtr<ISearchCatalogManager> catalog;
    if (FAILED(manager->GetCatalog(L"SystemIndex", &catalog)) || !catalog) return false;

    ComPtr<ISearchQueryHelper> helper;
    if (FAILED(catalog->GetQueryHelper(&helper)) || !helper) return false;

    LPWSTR connection = nullptr;
    if (FAILED(helper->get_ConnectionString(&connection)) || !connection) return false;
    std::wstring connectionString = connection;
    CoTaskMemFree(connection);

    ComPtr<IDataInitialize> init;
    if (FAILED(CoCreateInstance(kMsDataInitialize, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&init))) || !init) return false;

    ComPtr<IUnknown> dataSource;
    if (FAILED(init->GetDataSource(nullptr, CLSCTX_INPROC_SERVER, connectionString.data(), __uuidof(IDBInitialize), &dataSource)) || !dataSource) return false;

    ComPtr<IDBInitialize> dbInit;
    if (FAILED(dataSource->QueryInterface(IID_PPV_ARGS(&dbInit))) || !dbInit || FAILED(dbInit->Initialize())) return false;

    ComPtr<IDBCreateSession> createSession;
    if (FAILED(dataSource->QueryInterface(IID_PPV_ARGS(&createSession))) || !createSession) return false;
    return SUCCEEDED(createSession->CreateSession(nullptr, __uuidof(IDBCreateCommand), &session)) && session;
}

// Runs the SQL against the index (this process loads OLE DB: see the note in the header).
std::vector<Hit> QueryIndex(const std::wstring& sql, size_t maxRows) {
    std::vector<Hit> hits;
    if (sql.empty()) return hits;

    ComScope com;
    ComPtr<IUnknown> session;
    if (!OpenSession(session)) return hits;

    ComPtr<IDBCreateCommand> createCommand;
    if (FAILED(session->QueryInterface(IID_PPV_ARGS(&createCommand))) || !createCommand) return hits;
    ComPtr<ICommandText> command;
    if (FAILED(createCommand->CreateCommand(nullptr, __uuidof(ICommandText), reinterpret_cast<IUnknown**>(&command))) || !command) return hits;
    if (FAILED(command->SetCommandText(kDbGuidDefault, sql.c_str()))) return hits;

    ComPtr<IRowset> rowset;
    if (FAILED(command->Execute(nullptr, __uuidof(IRowset), nullptr, nullptr, reinterpret_cast<IUnknown**>(&rowset))) || !rowset) return hits;

    ComPtr<IAccessor> accessor;
    if (FAILED(rowset->QueryInterface(IID_PPV_ARGS(&accessor))) || !accessor) return hits;

    DBBINDING bindings[kCols] = {};
    for (size_t i = 0; i < kCols; ++i) {
        bindings[i].iOrdinal = i + 1;
        bindings[i].obStatus = offsetof(RowBuf, col) + i * sizeof(ColBuf) + offsetof(ColBuf, status);
        bindings[i].obValue = offsetof(RowBuf, col) + i * sizeof(ColBuf) + offsetof(ColBuf, value);
        bindings[i].dwPart = DBPART_VALUE | DBPART_STATUS;
        bindings[i].dwMemOwner = DBMEMOWNER_CLIENTOWNED;
        bindings[i].eParamIO = DBPARAMIO_NOTPARAM;
        bindings[i].cbMaxLen = kColChars * sizeof(wchar_t);
        bindings[i].wType = DBTYPE_WSTR;
    }
    HACCESSOR hAccessor = DB_NULL_HACCESSOR;
    if (FAILED(accessor->CreateAccessor(DBACCESSOR_ROWDATA, kCols, bindings, sizeof(RowBuf), &hAccessor, nullptr))) return hits;

    HROW rowHandles[16];
    for (;;) {
        DBCOUNTITEM got = 0;
        HROW* rows = rowHandles;
        HRESULT hr = rowset->GetNextRows(DB_NULL_HCHAPTER, 0, 16, &got, &rows);
        if (FAILED(hr) || got == 0) break;

        for (DBCOUNTITEM i = 0; i < got; ++i) {
            RowBuf buf = {};
            if (SUCCEEDED(rowset->GetData(rowHandles[i], hAccessor, &buf)) && buf.col[0].status == DBSTATUS_S_OK) {
                Hit hit;
                hit.path = buf.col[0].value;
                hit.name = buf.col[1].status == DBSTATUS_S_OK ? std::wstring(buf.col[1].value) : std::wstring();
                hit.type = buf.col[2].status == DBSTATUS_S_OK ? std::wstring(buf.col[2].value) : std::wstring();
                hits.push_back(std::move(hit));
            }
        }
        rowset->ReleaseRows(got, rowHandles, nullptr, nullptr, nullptr);
        if (hits.size() >= maxRows) break;
    }
    accessor->ReleaseAccessor(hAccessor, nullptr);
    return hits;
}

std::vector<SearchResultItem> ToResults(std::vector<Hit> hits, const std::wstring& query, Mode mode, size_t maxResults) {
    std::vector<SearchResultItem> results;
    const std::wstring needle = Util::ToLowerW(Util::TrimW(query));
    for (auto& hit : hits) {
        const std::wstring name = hit.name.empty() ? std::filesystem::path(hit.path).filename().wstring() : hit.name;
        const bool folder = Util::ToLowerW(hit.type) == L"directory";

        SearchResultItem item;
        item.id = hit.path;
        item.type = ItemType::File;
        item.title = name.empty() ? hit.path : name;
        item.subtitle = std::filesystem::path(hit.path).parent_path().wstring();
        item.accessory = folder ? L"Folder" : (mode == Mode::Content ? L"Match inside" : L"File");
        item.iconGlyph = folder ? L"\U0001F4C1" : L"\U0001F4C4";
        item.isFolder = folder;
        item.targetPath = hit.path;
        // Names: closer to what was typed ranks higher. Content matches keep the index's own ranking order.
        item.score = mode == Mode::Name ? 120 + std::min(60, Util::FuzzyScoreLower(needle, Util::ToLowerW(item.title)) / 15)
                                        : 170 - static_cast<int>(results.size());
        results.push_back(std::move(item));
    }
    std::stable_sort(results.begin(), results.end());
    if (results.size() > maxResults) results.resize(maxResults);
    return results;
}

size_t RowsToFetch(Mode mode, size_t maxResults) {
    return mode == Mode::Name ? std::max<size_t>(maxResults * 4, 24) : maxResults;
}

std::wstring Sanitised(const std::wstring& query) {
    std::wstring joined;
    for (const auto& w : Words(query)) joined += (joined.empty() ? L"" : L" ") + w;
    return joined;
}

std::string ToUtf8Text(const std::wstring& w) { return Util::ToUtf8(w); }

} // namespace

bool IsContentQuery(const std::wstring& q, std::wstring* text) {
    if (q.size() > 5 && Util::ToLowerW(q.substr(0, 5)) == L"find ") {
        std::wstring rest = Util::TrimW(q.substr(5));
        if (rest.empty()) return false;
        if (text) *text = rest;
        return true;
    }
    return false;
}

std::wstring BuildSql(const std::wstring& query, Mode mode, size_t maxResults) {
    const auto words = Words(query);
    if (words.empty()) return {};

    std::wstring sql = L"SELECT TOP " + std::to_wstring(maxResults) +
                       L" System.ItemPathDisplay, System.ItemNameDisplay, System.ItemType FROM SystemIndex WHERE ";
    if (mode == Mode::Content) {
        // Every word as a prefix, all of them required; the file's text, name and properties are searched
        for (size_t i = 0; i < words.size(); ++i) {
            sql += (i ? L" AND " : L"") + std::wstring(L"CONTAINS('\"") + EscapeSql(words[i]) + L"*\"')";
        }
        sql += L" ORDER BY System.Search.Rank DESC";
    } else {
        for (size_t i = 0; i < words.size(); ++i) {
            sql += (i ? L" AND " : L"") + std::wstring(L"System.ItemNameDisplay LIKE '%") + EscapeSql(words[i]) + L"%'";
        }
        sql += L" ORDER BY System.DateModified DESC";
    }
    return sql;
}

std::wstring EncodeHit(const std::wstring& path, const std::wstring& name, const std::wstring& type) {
    auto clean = [](std::wstring s) {
        for (auto& c : s) if (c == L'\t' || c == L'\r' || c == L'\n') c = L' ';
        return s;
    };
    return clean(path) + L"\t" + clean(name) + L"\t" + clean(type);
}

bool DecodeHit(const std::wstring& line, std::wstring& path, std::wstring& name, std::wstring& type) {
    size_t a = line.find(L'\t');
    if (a == std::wstring::npos) return false;
    size_t b = line.find(L'\t', a + 1);
    if (b == std::wstring::npos) return false;
    path = line.substr(0, a);
    name = line.substr(a + 1, b - a - 1);
    type = line.substr(b + 1);
    return !path.empty();
}

std::vector<SearchResultItem> Search(const std::wstring& query, Mode mode, size_t maxResults) {
    const size_t rows = RowsToFetch(mode, maxResults);
    return ToResults(QueryIndex(BuildSql(query, mode, rows), rows), query, mode, maxResults);
}

int HelperMain(const std::wstring& modeName, size_t maxResults, const std::wstring& query) {
    const Mode mode = modeName == L"content" ? Mode::Content : Mode::Name;
    const size_t rows = RowsToFetch(mode, maxResults);
    const auto hits = QueryIndex(BuildSql(query, mode, rows), rows);

    std::string out;
    for (const auto& hit : hits) out += ToUtf8Text(EncodeHit(hit.path, hit.name, hit.type)) + "\n";
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) {
        for (size_t written = 0; written < out.size();) {
            DWORD n = 0;
            if (!WriteFile(h, out.data() + written, static_cast<DWORD>(std::min<size_t>(out.size() - written, 1 << 16)), &n, nullptr) || n == 0) break;
            written += n;
        }
    }
    return 0;
}

std::vector<SearchResultItem> SearchInHelper(const std::wstring& query, Mode mode, size_t maxResults,
                                             const std::function<bool()>& shouldAbort) {
    const std::wstring words = Sanitised(query);
    if (words.empty()) return {};

    const std::wstring exe = Util::GetExeDir() + L"\\Wincast.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return {};

    // stdout of the child goes into a pipe we read
    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) return {};
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmd = L"\"" + exe + L"\" --search-index " + (mode == Mode::Content ? L"content " : L"name ") +
                       std::to_wstring(maxResults) + L" " + words;
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = writeEnd;
    si.hStdError = writeEnd;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi = {};
    const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi);
    CloseHandle(writeEnd);
    if (!started) {
        CloseHandle(readEnd);
        return {};
    }
    CloseHandle(pi.hThread);

    std::string data;
    bool aborted = false;
    const ULONGLONG begin = GetTickCount64();
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char buf[8192];
            DWORD n = 0;
            if (!ReadFile(readEnd, buf, std::min<DWORD>(avail, sizeof(buf)), &n, nullptr) || n == 0) break;
            data.append(buf, n);
        }
        if (WaitForSingleObject(pi.hProcess, 15) == WAIT_OBJECT_0) {
            // read what is left
            DWORD n = 0;
            char buf[8192];
            while (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
                   ReadFile(readEnd, buf, std::min<DWORD>(avail, sizeof(buf)), &n, nullptr) && n > 0) {
                data.append(buf, n);
            }
            break;
        }
        if ((shouldAbort && shouldAbort()) || GetTickCount64() - begin > 8000) {
            TerminateProcess(pi.hProcess, 1);
            aborted = true;
            break;
        }
    }
    CloseHandle(pi.hProcess);
    CloseHandle(readEnd);
    if (aborted) return {};

    std::vector<Hit> hits;
    const std::wstring text = Util::ToWide(data);
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        Hit hit;
        if (DecodeHit(text.substr(start, end - start), hit.path, hit.name, hit.type)) hits.push_back(std::move(hit));
        start = end + 1;
    }
    return ToResults(std::move(hits), query, mode, maxResults);
}

} // namespace Wincast::Engine::WindowsSearch
