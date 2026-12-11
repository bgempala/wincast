#include "utils/HttpUtil.h"
#include "Version.h"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>

#pragma comment(lib, "winhttp.lib")

namespace Wincast::Util {

void CancelToken::Cancel() {
    std::lock_guard lock(m_mutex);
    m_cancelled = true;
    if (m_handle) {
        WinHttpCloseHandle(m_handle);
        m_handle = nullptr;
    }
}

bool CancelToken::Attach(void* requestHandle) {
    std::lock_guard lock(m_mutex);
    if (m_cancelled) return false;
    m_handle = requestHandle;
    return true;
}

void CancelToken::Detach() {
    std::lock_guard lock(m_mutex);
    if (m_handle) {
        WinHttpCloseHandle(m_handle);
        m_handle = nullptr;
    }
}

namespace {

struct WinHttpHandle {
    HINTERNET handle = nullptr;
    ~WinHttpHandle() {
        if (handle) WinHttpCloseHandle(handle);
    }
    operator HINTERNET() const { return handle; }
};

// Owns the request handle; hands closing over to the CancelToken when one is supplied.
struct RequestHandle {
    HINTERNET handle = nullptr;
    CancelToken* token = nullptr;
    ~RequestHandle() {
        if (token) {
            token->Detach();
        } else if (handle) {
            WinHttpCloseHandle(handle);
        }
    }
};

constexpr size_t kMaxErrorBody = 64 * 1024;

// One WinHTTP session for the whole run (one for local services, one through the system proxy): WinHTTP keeps a pool of
// open connections per session, so the next request to the same server skips the TCP and TLS handshakes (0.2-0.5 s to a
// cloud AI). HTTP/2 is asked for where Windows has it. Sessions are safe to share between threads and live until exit.
HINTERNET SharedSession(bool loopback) {
    static std::mutex mutex;
    static HINTERNET sessions[2] = {};
    std::lock_guard lock(mutex);
    HINTERNET& s = sessions[loopback ? 1 : 0];
    if (!s) {
        s = WinHttpOpen(L"Wincast/" WINCAST_VERSION_STRING, loopback ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (s) {
            DWORD protocols = WINHTTP_PROTOCOL_FLAG_HTTP2;   // refused before Windows 10 1607: plain HTTP/1.1 keep-alive then
            WinHttpSetOption(s, WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL, &protocols, sizeof(protocols));
        }
    }
    return s;
}

HttpStreamResult Perform(
    const wchar_t* method,
    std::wstring_view url,
    std::string_view payload,
    const std::function<bool(std::string_view)>& onChunk,
    CancelToken* token,
    int connectTimeoutMs,
    int receiveTimeoutMs,
    std::wstring_view extraHeaders = {}
) {
    HttpStreamResult result;

    URL_COMPONENTS urlComp = { sizeof(urlComp) };
    urlComp.dwHostNameLength = static_cast<DWORD>(-1);
    urlComp.dwUrlPathLength = static_cast<DWORD>(-1);
    urlComp.dwExtraInfoLength = static_cast<DWORD>(-1);

    std::wstring urlStr(url);
    if (!WinHttpCrackUrl(urlStr.c_str(), static_cast<DWORD>(urlStr.length()), 0, &urlComp)) {
        return result;
    }

    std::wstring host(urlComp.lpszHostName, urlComp.dwHostNameLength);
    std::wstring path = (urlComp.dwUrlPathLength > 0) ? std::wstring(urlComp.lpszUrlPath, urlComp.dwUrlPathLength) : L"/";
    if (urlComp.dwExtraInfoLength > 0) {
        path.append(urlComp.lpszExtraInfo, urlComp.dwExtraInfoLength);
    }

    // Talk to local services (Ollama) directly; use the system proxy for everything else.
    const bool loopback = host == L"localhost" || host == L"127.0.0.1" || host == L"[::1]" || host == L"::1";

    HINTERNET session = SharedSession(loopback);
    if (!session) return result;

    WinHttpHandle hConnect;
    hConnect.handle = WinHttpConnect(session, host.c_str(), urlComp.nPort, 0);
    if (!hConnect) return result;

    DWORD flags = (urlComp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    RequestHandle request;
    request.handle = WinHttpOpenRequest(hConnect, method, path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!request.handle) return result;
    // Per request: the session is shared by callers with different patience
    WinHttpSetTimeouts(request.handle, connectTimeoutMs, connectTimeoutMs, connectTimeoutMs, receiveTimeoutMs);
    if (token) {
        request.token = token;
        if (!token->Attach(request.handle)) {
            WinHttpCloseHandle(request.handle);
            request.handle = nullptr;
            request.token = nullptr;
            result.cancelled = true;
            return result;
        }
    }

    const bool hasBody = !payload.empty();
    std::wstring headers = hasBody ? L"Content-Type: application/json\r\n" : L"";
    headers += extraHeaders;   // "Authorization: Bearer ...\r\n" for the cloud AI providers
    DWORD payloadLen = static_cast<DWORD>(payload.size());

    BOOL sent = WinHttpSendRequest(
        request.handle,
        headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
        headers.empty() ? 0 : static_cast<DWORD>(headers.length()),
        hasBody ? const_cast<char*>(payload.data()) : WINHTTP_NO_REQUEST_DATA,
        payloadLen, payloadLen, 0);
    if (!sent || !WinHttpReceiveResponse(request.handle, nullptr)) {
        result.cancelled = token && token->IsCancelled();
        return result;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
    result.transportOk = true;
    result.statusCode = static_cast<int>(statusCode);
    // Whether this request rode on a connection an earlier one opened (the speed log's "reused"), and over HTTP/2
    WINHTTP_REQUEST_STATS stats{};
    DWORD statsSize = sizeof(stats);
    if (WinHttpQueryOption(request.handle, WINHTTP_OPTION_REQUEST_STATS, &stats, &statsSize))
        result.reused = (stats.ullFlags & WINHTTP_REQUEST_STAT_FLAG_FIRST_REQUEST) ? 0 : 1;
    DWORD used = 0, usedSize = sizeof(used);
    if (WinHttpQueryOption(request.handle, WINHTTP_OPTION_HTTP_PROTOCOL_USED, &used, &usedSize))
        result.http2 = (used & WINHTTP_PROTOCOL_FLAG_HTTP2) != 0;
    const bool success = result.statusCode >= 200 && result.statusCode < 300;
    if (!success) {   // "Retry-After: 12" (seconds; the HTTP-date form is ignored)
        DWORD retry = 0, retrySize = sizeof(retry);
        if (WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_RETRY_AFTER | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &retry, &retrySize, WINHTTP_NO_HEADER_INDEX))
            result.retryAfterSeconds = static_cast<int>(retry);
    }

    char buffer[8192];
    for (;;) {
        DWORD bytesAvailable = 0;
        if (!WinHttpQueryDataAvailable(request.handle, &bytesAvailable) || bytesAvailable == 0) break;

        DWORD toRead = std::min(bytesAvailable, static_cast<DWORD>(sizeof(buffer)));
        DWORD bytesRead = 0;
        if (!WinHttpReadData(request.handle, buffer, toRead, &bytesRead) || bytesRead == 0) break;

        std::string_view chunk(buffer, bytesRead);
        if (!success) {
            if (result.errorBody.size() < kMaxErrorBody) result.errorBody.append(chunk);
        } else if (onChunk && !onChunk(chunk)) {
            result.stoppedByCaller = true;
            break;
        }
    }

    result.cancelled = token && token->IsCancelled();
    return result;
}

} // namespace

std::optional<HttpResponse> HttpGet(std::wstring_view url, int timeoutMs, CancelToken* token) {
    return HttpGetWithHeaders(url, {}, timeoutMs, token);
}

std::optional<HttpResponse> HttpGetWithHeaders(std::wstring_view url, std::wstring_view headers, int timeoutMs, CancelToken* token) {
    HttpResponse resp;
    // Collect the body of any status; errors are returned like successes so callers can inspect them.
    auto r = Perform(L"GET", url, {}, [&](std::string_view chunk) {
        resp.body.append(chunk);
        return true;
    }, token, timeoutMs, timeoutMs, headers);

    if (!r.transportOk) return std::nullopt;
    resp.statusCode = r.statusCode;
    if (!r.errorBody.empty()) resp.body = r.errorBody;
    return resp;
}

void WarmConnection(std::wstring_view url) {
    URL_COMPONENTS c = { sizeof(c) };
    c.dwSchemeLength = c.dwHostNameLength = static_cast<DWORD>(-1);
    std::wstring u(url);
    if (!WinHttpCrackUrl(u.c_str(), static_cast<DWORD>(u.size()), 0, &c) || c.dwHostNameLength == 0) return;
    // The server's root: any answer (a 404 is fine) leaves a connection open in the pool. No key or body goes with it.
    const std::wstring origin = std::wstring(c.lpszScheme, c.dwSchemeLength) + L"://" + std::wstring(c.lpszHostName, c.dwHostNameLength) +
                                L":" + std::to_wstring(c.nPort) + L"/";
    Perform(L"GET", origin, {}, [](std::string_view) { return true; }, nullptr, 5000, 5000);
}

HttpStreamResult HttpPostStream(
    std::wstring_view url,
    std::string_view jsonPayload,
    const std::function<bool(std::string_view chunk)>& onChunk,
    CancelToken* token,
    int connectTimeoutMs,
    int receiveTimeoutMs
) {
    return Perform(L"POST", url, jsonPayload, onChunk, token, connectTimeoutMs, receiveTimeoutMs);
}

HttpStreamResult HttpPostStreamWithHeaders(
    std::wstring_view url,
    std::string_view jsonPayload,
    std::wstring_view headers,
    const std::function<bool(std::string_view chunk)>& onChunk,
    CancelToken* token,
    int connectTimeoutMs,
    int receiveTimeoutMs
) {
    return Perform(L"POST", url, jsonPayload, onChunk, token, connectTimeoutMs, receiveTimeoutMs, headers);
}

} // namespace Wincast::Util
