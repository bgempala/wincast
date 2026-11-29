# Wincast Launcher: update plan after 0.9.0

0.9.0 is live in the Microsoft Store (Store ID 9N3SW138BSC0). It was built on 26 Nov from commit `b874898`.
Everything committed after that is **not in the Store yet**: in-app feedback, the wheel for keyboard and mouse, AI project
tools, writing tools as a chat, OpenRouter and Gemini free tiers, the Settings rebuild and themes, chat folds, copy and
read aloud, and the vibration rework. 0.9.1 ships all of it together with the fixes below.

Each update takes about 1-2 days from submission to users (certification plus Store rollout). The plan is one update
every one to two weeks, with each update grouped around one theme.

---

## The reported problems, traced to the code

| # | Problem | What is actually happening | Where |
|---|---------|----------------------------|-------|
| 1 | Chrome: no left click with the controller | **Confirmed in the log.** The taskbar auto-hides, so a *maximized* browser covers the whole monitor and Wincast takes it for a full-screen video. It switches to the "Video full screen" profile, where RT sends `L` (skip 10 s), A sends Space and B sends Esc. The log has 54 of these. Every maximized Store app (`applicationframehost`) is affected the same way. | `IsMediaFullScreen`, `src/engine/PadEngine.cpp:214` |
| 2 | Too many built-in controller shortcuts, hard to remember | The default map fills 5 layers and 9 app profiles, and A is Enter rather than a click. | `BuildDefaults`, `src/engine/PadProfiles.cpp:12` |
| 3 | No vibration at all | Taps are 14-24 ms on the light (right) motor only. A cheap pad that emulates an Xbox 360 controller through a dongle often has a weak or missing light motor, and an ERM motor needs about 30-50 ms just to spin up. So the tap is probably sent, but nothing moves. | `src/engine/PadHaptics.cpp` |
| 4 | The layer card (hold RB / paddle) sometimes doesn't appear | By design, but it feels random. The wait grows with use (0.3 s up to 0.9 s after about 30 uses), and the card is skipped entirely if any other button or a trigger is down. | `Runner::Hints`, `src/engine/PadEngine.cpp:1176` |
| 5 | Can't change the wheel's button | The wheel is hard-wired to "hold View, aim with the right stick, let go". There is no setting for it. | `src/engine/PadEngine.cpp:1148` |
| 6 | Explorer: after closing a window with the controller, it stops responding until LB + arrows | Not reproduced yet. The log shows the foreground becoming *nothing* or the desktop after the close. The likely cause: no window has keyboard focus, so A/B/arrows go nowhere until Alt+Tab gives focus back. Needs a run with the real pad and extra logging. | `Runner::CheckForeground` |
| 7 | Main window only shows keyboard and mouse prompts; model, history etc. can't be reached with the controller | The "Wincast" profile maps the pad to keys (X = Ctrl+K, Y = Tab, LB/RB = Ctrl+Left/Right), but the window never shows controller buttons, and header items such as the model picker and history have no pad route. | `PadProfiles.cpp` "wincast" profile, `MainWindow` |
| 8 | Themes unusable in light mode | Two findings. (a) In Settings, the accent swatch and the glass row check `theme == "light"` and ignore **System**, so with Windows in light mode they describe the dark theme. (b) With Windows in light mode, only the 3 light themes can apply; picking Midnight, Aurora, Fjord or Espresso changes nothing. Still to confirm with a light-mode render that nothing else is broken. | `src/ui/SettingsPages.cpp:243,256`, `Themes::ForMode` |
| 9 | An app shortcut should minimize the app when pressed again | `open_app` always focuses or starts the app, never toggles. | `MainWindow::RunBinding`, `src/ui/MainWindow.cpp:3007` |
| 10 | The AI can do almost nothing | From the last 14 saved chats: **8 end in "(stopped)"**. When a tool opens a window (browser, app), Wincast loses focus and hides. `Hide()` stops the answer unless a multi-step task is already marked active, and the first tool call isn't marked active yet. So the model never sees its tool's result. Other gaps: `web_search` only opens a browser tab (the model can't read results), system info has no CPU/GPU names, the calculator can't do dates, "Open Microsoft Store" ran as a website, and there's no way to drive an app (e.g. a WhatsApp call). | `MainWindow::Hide` (`:646`), `WM_ACTIVATE` (`:3796`), `AiTools.cpp` `web_search` |

---

## 0.9.1: the controller just works (plus everything already built)

Target: submit within about a week.

1. **Chrome / maximized windows (#1).** Count a window as full-screen video only when its rectangle *equals* the monitor
   (a maximized window overhangs it by its invisible borders), it isn't maximized (`IsZoomed`), and it has no caption.
   Unit test with the three cases. Add `applicationframehost` to the same check.
2. **Simple defaults (#2).** Out of the box: left stick = pointer, right stick = scroll, A = left click, X / LT = right
   click, B = Back/Esc, D-pad = arrows, View + Menu = take/give control. Layers and app profiles stay available
   behind one switch, *Starter layouts* (off by default) in Settings > Controller, and every button can be set by the user.
   The user's existing custom bindings are kept.
3. **Vibration you can feel (#3).** A *Test vibration* button in Settings > Controller. Taps become 35-45 ms with a little of
   the heavy motor mixed in. A Light / Normal / Strong pick is chosen by feel on the EvoFox. Verified by hand on the pad.
4. **Layer card (#4).** A fixed delay (the existing setting), no stretching with use, and the card still shows while
   another button is held. Optional: *Always show* / *Only when I pause*.
5. **Wheel button (#5).** Settings > Controller > Wheel: open with View (default), R3, a paddle or LB + RB. Pick on
   release (default) or with A.
6. **Explorer close (#6).** Reproduce with the real pad and the log. If it's lost focus: after a window closes under the
   pointer, the next stick move or button gives focus to the window under the pointer (or the desktop).
7. **Themes in light mode (#8).** Fix the System-mode checks in Settings. Picking any theme applies it whatever Windows'
   mode. *Match Windows* only switches between the chosen dark and light pair. Check both modes with `wincast_snap`.
8. **App shortcut toggles (#9).** If the app is already in front, the shortcut minimizes it; otherwise it focuses or starts it.
9. **Release work.** Version 0.9.1.0, full unit tests, a feedback report sent from the app's own UI (never tried yet),
   export to the public repo (without `PROGRESS.md` and `tests/results`), `make-msix -Store`, submit.

## 0.9.3: an AI harness that finishes what it starts (#10)

(0.9.2 became a hotfix on 28 Nov: on a fresh install the welcome tour and setup steps were squeezed into the search-bar height.)

The user moved the AI work forward on 29 Nov: 0.9.3 is all AI, for local models **and** cloud models (Gemini first).
The evidence for every item, and the items deliberately skipped, are in `reports/Wincast AI harness research.md`
(open-source harnesses, small vs large local models, multi-agent coordination, Gemini, and the Claude Code and
Antigravity changelogs). One harness serves every provider; a model profile supplies the numbers.

**Status 29 Nov:** items 1-15 are built, installed, committed and tested in the window (details in PROGRESS.md section 4),
including the chat summary when a chat moves from Gemini to local and the shared approval queue that names who asks. Gemini's
native protocol and the planner are on by default; Google Search grounding is refused on the free key. Not released.

**Must ship**

1. **Eval and round log first.** The real failures become `wincast_eval` cases (lost request at long history, page
   injection, "(stopped)", tool choice). Every agent round is logged: provider, model, prompt tokens, tools offered,
   calls, result sizes, stop reason. Live runs on the Gemini / OpenRouter free quota only after asking first.
2. **Sessions outlive the window (no more "(stopped)").** The tool loop moves out of `MainWindow` into a session with
   its own cancel token. Hiding never cancels; Esc / Stop does, and stops its helpers too. A reply cut off mid-stream has
   its tool calls dropped. A message typed while a task runs is queued and read after the current step. Progress pill
   with "step N of M", and a toast when the answer lands.
3. **Model profiles.** Per provider and model: context window, limit type (VRAM vs requests per minute / day),
   parallel tool calls, built-in web tools, vision, trust for actions.
4. **Context budget manager.** Wincast counts tokens itself, pins the system prompt and the user's request, clips tool
   results (full text to a temp file), hides old tool output before cutting anything, cuts only at user messages, caps a
   single oversized item before compacting, and summarises with the big model when a chat moves from Gemini to local.
5. **Tool packs and one fixed context size.** About 8 always-on tools plus packs chosen per request; byte-stable order
   for prompt caching; one `num_ctx` for every local request. Target: local fixed prompt 2K-2.5K tokens (today ~6.6K).
   Cloud profiles with long context get the full list.
6. **Untrusted content cannot act silently.** Web, file, screen, MCP and helper results are tagged as untrusted; after
   untrusted text enters a turn, every non-read-only tool asks first for the rest of that turn.
7. **Loop guard rails.** Same call 5 times = stop; 3 malformed replies = stop; the last round has no tools so it ends
   with an answer; schema errors go back to the model; text tool calls are parsed as a fallback; per-minute 429s are
   waited out, a daily limit switches model; a per-task budget (rounds, cloud requests, time) with a named stop reason.
8. **Native Gemini protocol.** `Protocol::Gemini` beside OpenAI-compatible and Anthropic, for Google Search grounding
   and URL context with citations (check first that grounding works on the free key).
9. **Read the web.** `web_search` returns results to the model and `read_page` fetches a page's text (WinHTTP,
   size-capped), run by a read-only helper with a fresh context that returns about 400 tokens with sources. On Gemini,
   up to 3-4 helpers run in parallel within the rate limit.
10. **Scheduler and input lock.** Local GPU lane (one request, the visible chat first) and a rate-limited lane per cloud
    model. One lock for mouse, keyboard, foreground window and clipboard; one approval queue that names the chat.
11. **Small tool fixes.** System info adds CPU, GPU(s) with VRAM, OS build, device; `open_app` resolves installed apps
    before websites ("Open Microsoft Store"); the backup model gets a small low-risk tool pack.

**Should ship**

12. **Planner + executor.** Opt-in: Gemini writes a short plan, the local 12B carries it out, re-planning only on failure.
13. **Side questions.** A read-only `/btw` fold during a running task; can be inserted into the main chat.

**Stretch**

14. **Drive an app.** The guarded look / click / type loop, behind the input lock, with approval before anything that
    sends, calls or posts. Only offered with models that pass the eval.
15. **Dates in the calculator** ("days until 18 Dec", "today + 3 weeks"), if time allows (part of Calculator v2).

**Skipped on purpose** (reasons in the report): several models on the GPU at once, parallel local agents, model-started
swarms, extra model calls to judge loops or permissions, summarising as the main way to shrink history, Self-MoA,
a fine-tuned router, script runtimes (Code Mode / run_workflow), A2A, and letting the model decide to escalate to cloud.

Measure on the laptop before relying on them: 16K KV cache beside the MTP drafter, whether changing `num_ctx` reloads
the model, Ollama prefix reuse when only tools change, whether closing the stream stops generation.

## 0.9.4: Wincast itself with a controller (#7)

1. Controller prompts: when the last input came from the pad, the footer and chat show pad buttons (A Open, B Back,
   X Actions, Y Ask) instead of keys, and switch back on the next key press.
2. Every header item (model picker, history, new chat, copy, read aloud, the /ai sections) can be reached with the
   D-pad and LB/RB, with a visible focus ring.
3. Settings fully usable with the pad: D-pad moves, A changes, LB/RB switch pages, the wheel and button pickers
   capture a button press.

## Later (backlog, not scheduled)

Raycast parity items (`docs/RAYCAST_PARITY.md`), more controllers (DualSense / Switch HD rumble), remote MCP connectors,
Playwright in the default config.
