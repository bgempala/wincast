#pragma once

// Background mode, stage 2 (unification plan 4.2): a page that only shows its text once its scripts run (most web apps)
// is read in a headless browser: the Edge (or Chrome) already on the PC, with Wincast's own empty profile (none of the
// user's sign-ins or cookies), no window, downloads refused. Started the first time a page needs it and closed after
// two minutes unused, so Wincast itself stays small; it never outlives Wincast (a kill-on-close job). Spoken to over the
// DevTools protocol on 127.0.0.1, through WinHTTP's own WebSocket: nothing extra is shipped.

#include "utils/HttpUtil.h"
#include <string>

namespace Wincast::Engine::HeadlessBrowser {

// ---- Pure (unit tested) ----
// A page whose HTML gave little readable text, or asks for JavaScript, and runs scripts: worth reading rendered
bool NeedsRendering(const std::string& html, const std::wstring& text);
// The browser's DevToolsActivePort file -> its port and the browser's address ("/devtools/browser/<id>")
bool ParseActivePort(const std::string& file, int& port, std::wstring& path);

// ---- The browser ----
bool Available();   // Edge or Chrome is installed
struct Rendered {
    bool ok = false;
    std::string html;      // the page after its scripts ran (UTF-8, capped)
    std::wstring title;
    std::wstring error;
};
// Opens the page in a new tab, waits for it to load and its text to settle, and returns it; at most `timeoutMs`, or
// until `token` is cancelled. Any thread; several at once are fine (one tab each). The caller checks the address.
Rendered Render(const std::wstring& url, int timeoutMs, Util::CancelToken* token);
bool Running();
void Shutdown();    // closes it now (Wincast is exiting)

} // namespace Wincast::Engine::HeadlessBrowser
