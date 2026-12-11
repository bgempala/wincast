#pragma once

#include <string>
#include <string_view>
#include <optional>
#include <functional>
#include <atomic>
#include <mutex>

namespace Wincast::Util {

// Lets another thread abort an in-flight request by closing its WinHTTP handle.
class CancelToken {
public:
    void Cancel();
    bool IsCancelled() const { return m_cancelled.load(); }

    // Used by the HTTP layer. Attach() returns false when already cancelled.
    bool Attach(void* requestHandle);
    void Detach();

private:
    std::mutex m_mutex;
    void* m_handle = nullptr;
    std::atomic<bool> m_cancelled{false};
};

struct HttpResponse {
    int statusCode = 0;
    std::string body;
};

struct HttpStreamResult {
    bool transportOk = false;      // Request reached the server and a response arrived
    int statusCode = 0;
    bool stoppedByCaller = false;  // onChunk returned false
    bool cancelled = false;        // CancelToken fired
    std::string errorBody;         // Body of a non-2xx response (capped)
    int retryAfterSeconds = -1;    // A non-2xx response's Retry-After header in seconds (-1: none)
    int reused = -1;               // 1: sent on a connection an earlier request opened; 0: a new connection; -1: not known
    bool http2 = false;            // the server answered over HTTP/2
    bool ok() const { return transportOk && statusCode >= 200 && statusCode < 300; }
};

std::optional<HttpResponse> HttpGet(std::wstring_view url, int timeoutMs = 5000, CancelToken* token = nullptr);

// Opens a connection to the server of `url` ahead of time (a bare GET of its root, no headers), so the next real request
// skips the handshakes. Blocks for up to a few seconds: call it off the UI thread.
void WarmConnection(std::wstring_view url);

// Streams the response body to onChunk as it arrives. Non-2xx bodies are captured in errorBody.
HttpStreamResult HttpPostStream(
    std::wstring_view url,
    std::string_view jsonPayload,
    const std::function<bool(std::string_view chunk)>& onChunk,
    CancelToken* token = nullptr,
    int connectTimeoutMs = 5000,
    int receiveTimeoutMs = 180000
);

// The same with extra request headers, each ending in "\r\n" ("Authorization: Bearer ...\r\n").
std::optional<HttpResponse> HttpGetWithHeaders(std::wstring_view url, std::wstring_view headers, int timeoutMs = 5000, CancelToken* token = nullptr);
HttpStreamResult HttpPostStreamWithHeaders(
    std::wstring_view url,
    std::string_view jsonPayload,
    std::wstring_view headers,
    const std::function<bool(std::string_view chunk)>& onChunk,
    CancelToken* token = nullptr,
    int connectTimeoutMs = 8000,
    int receiveTimeoutMs = 300000
);

} // namespace Wincast::Util
