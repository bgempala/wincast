# Microsoft Store submission: what to paste where

Everything Partner Center asks for when submitting Wincast 0.9 (the first release), ready to copy. Written against the Store Policies
version 7.20 (in force from 22 October 2026). Items marked **YOU** need the account owner.

## 0. Before the first submission

| Step | Who | Status |
|---|---|---|
| Partner Center individual developer account | **YOU** | to do |
| Reserve the name (Apps and games > New product > MSIX or PWA app) | done | **Wincast Launcher**, Store ID `9N3SW138BSC0` (26 Nov 2026; "Wincast" was taken). Submit within 3 months or the reservation lapses |
| Copy Identity Name, Publisher (CN=...) and Publisher display name from Product management > Product identity, run `make-msix.ps1 -IdentityName <...> -Publisher "<CN=...>" -PublisherDisplayName "<...>"` | **YOU** gives the values, Claude builds | to do |
| Website live on GitHub Pages (privacy policy URL must work during review, policy 10.5.1) | **YOU** creates the repo, Claude prepares it | to do |
| Support email (dedicated, not personal) in `site/privacy.html` and `site/support.html` | done | `wincastlauncher@outlook.com` (an alias on the Microsoft account, 27 Nov 2026) |
| Feedback service deployed (`feedback/DEPLOY.md`), then build with `-DWINCAST_FEEDBACK_URL=...` | **YOU** (Cloudflare account) | optional for 0.9: without it, feedback opens the support page and crash reports stay on the PC |
| Store link in `site/index.html` and `site/help.html`: `https://apps.microsoft.com/detail/9N3SW138BSC0` | Claude, once the app is live | to do |

## 1. Packages

Upload `packaging\out\Wincast_0.9.0.0_x64.msixupload` (the package plus its symbols, so crash reports in Partner
Center have readable stacks). Not the bare `.msix`.

- Device family: Windows 10/11 Desktop only. The manifest asks for Windows 11 (10.0.22000) or newer.
- Restricted capability **runFullTrust**: Partner Center asks why. Paste:

  > Wincast is a keyboard launcher. Its core features need a full-trust desktop process: a low-level keyboard hook so
  > a tap of the Windows key opens it, global hotkeys, moving and resizing other apps' windows, reading the selected
  > text in other apps through UI Automation for its writing tools, enumerating installed apps and files for search,
  > and reading game controller input (XInput/HID) to control the PC. None of these are possible in an app container.

## 2. Properties

- **Category:** Productivity. Subcategory: none.
- **Privacy policy URL:** `https://bgempala.github.io/wincast/privacy.html`
- **Website:** `https://bgempala.github.io/wincast/`
- **Support contact info:** `https://bgempala.github.io/wincast/support.html`
- **Product declarations:**
  - "This app depends on non-Microsoft drivers or NT services": **No**.
  - "This app has been tested to meet accessibility guidelines": tick only after the Narrator pass.
  - "Customers can install this app to alternate drives / removable storage": Yes (default).
  - "Windows can include this app's data in automatic backups to OneDrive": Yes (default).
- **System requirements:** Minimum: keyboard. Recommended: "Game controller (Xbox-compatible, DualShock 4, DualSense
  or Switch Pro), optional". For the local AI: 8 GB memory recommended.
- **Generative AI (policy 11.16):** answer **Yes**, the app generates content with AI. Wincast shows "Answers are
  written by AI and can be wrong" in the chat, and Ctrl+R reports an answer (to the developer when the feedback
  service is connected, otherwise the support page opens).

## 3. Age ratings (IARC questionnaire)

Answer as a **utility / productivity app**, not a game. The honest answers:

- Violence, fear, sexuality, gambling, crude humour, drugs: **No**.
- Does the app let users interact or exchange content with other users: **No** (no chat between people, no
  accounts, no sharing).
- Does the app share the user's location with others: **No**.
- Does the app allow purchases of digital goods: **No**.
- Unrestricted internet access (a web browser or search engine): **Yes**. Wincast opens web searches in the user's
  browser, and its AI can open web pages and answer from any text.
- Generates content with AI that may not be suitable for all ages: **Yes**. The AI is a model the user installs or a
  provider account the user connects; Wincast doesn't filter its answers.

Expected result: about PEGI 12 / ESRB Teen / IARC 12+ because of the unrestricted internet and AI answers. Do not
under-declare to get a lower rating (policy 11.11).

## 4. Store listing (English)

**Product name:** Wincast Launcher (the reserved name; the app calls itself Wincast inside)

**Short description** (shown on top, max 1000 chars but keep it short):

> A fast keyboard launcher for Windows 11 with an optional AI assistant and game controller control. Tap the Windows
> key, type, press Enter.

**Description** (policy 10.2.4: the Ollama dependency is said in the first lines):

> Wincast is a keyboard launcher for Windows 11. Tap the Windows key, type a few letters and press Enter.
>
> The AI assistant is optional and needs either Ollama (free, installed separately from ollama.com) to run a model
> on your PC, or an account with a cloud AI provider you choose (OpenAI, Anthropic, Google Gemini, OpenRouter or any
> OpenAI-compatible server). Everything else works without it.
>
> FIND AND DO
> - Apps (including Store apps), files, documents by their contents, Settings pages and system actions
> - Maths and currency conversion as you type
> - Web search with short prefixes (g, yt, wiki and your own)
> - Window layouts: halves, thirds, quarters, next display, always on top
> - Clipboard history (off until you turn it on, encrypted on your PC), snippets and your own commands
>
> TEXT AND SCREEN
> - Writing tools for selected text in any app: rewrite, fix, summarize, translate, change tone
> - Read text on screen: select an area to copy, translate or explain it
>
> AI ASSISTANT
> - Chat, or ask it to do things: open and arrange apps, organize files in your personal folders, control media,
>   set timers, click and type in apps
> - Safety rules built into the app, not the prompt: it never deletes files, never runs commands outside a sandbox,
>   asks before larger changes, and file changes can be undone
> - Saved chats, connectors (MCP), and Wincast's tools for other AI apps
> - AI answers can be wrong; you can report one with Ctrl+R
>
> GAME CONTROLLER
> - Control Windows from the couch or a desk with an Xbox-compatible, PlayStation or Switch Pro controller
> - A layout built around what you want to do: point, go, edit, control and ask
> - On-screen keyboard, vibration cues, a practice run and per-app profiles
> - Asks before taking control, and steps aside for games
>
> PRIVATE BY DESIGN
> - No account, no telemetry, no ads
> - Feedback and crash reports are sent only when you press Send, after seeing exactly what's included
>
> Free and open source under the GNU GPL version 3.

**What's new in this version:** First release.

**What's new in 0.9.5** (0.9.4 never reached the Store, so this lists both; paste into the submission's release notes; the field takes 1500 characters at most):

> CHRISTMAS THEME
> - Snow falls and settles on buttons, rows and keys, blows when you type and moves as you go between options. Fairy lights along the top.
> - On for everyone until 6 January; your own theme comes back on 7 January. Turn it off in Settings > Appearance > Christmas.
>
> AN AI THAT LANDS ITS CLICKS, IN ANY APP
> - Finds the right button or chat by name, never guesses between two, and finds a chat again if the list moved.
> - Typing stops the moment another app comes to the front.
> - Answers are checked against what each step showed, so "sent" means sent.
>
> ASKS LESS, WAITS LESS
> - "Always allow this" for opening an app or messaging a person; it asks again when anything is different or riskier. See and revoke them in Settings > AI > Permissions.
> - Uses the screen only when it must and gives it straight back; some steps run behind your windows.
> - Faster tasks, and simple requests done without the AI.
>
> ONE AI
> - Writing tools and screen text can act too: "save this to my notes".
> - A running task is never cut off by opening something else.
>
> SEARCH BAR
> - Units, time zones, and emoji and symbols.
>
> FIXES
> - Choosing an action for a shortcut no longer crashes.
> - New installs no longer flash and vanish on first start.
> - Local AI tasks work on a new install; plain messages instead of technical errors.

**Product features** (up to 20, one line each):
- Tap the Windows key to search apps, files and settings
- Maths and currency as you type
- Window snapping and layouts
- Clipboard history, encrypted on your PC
- Writing tools for selected text in any app
- Read and translate text on screen
- Optional AI assistant: local with Ollama or a cloud provider
- AI that can act in other apps within fixed safety rules
- Control the PC with a game controller
- No account, no telemetry

**Screenshots:** upload `packaging/screenshots/01_search.png` ... `07_welcome.png` in that order (1920 x 1080, made by `packaging/make-screenshots.py` from wincast_snap's renders). The plan they follow, for retaking them from the real app:

(At least 1, 1366 x 768 or larger, PNG; up to 10.) Take them from the installed package at 100 %
scale on a plain wallpaper, with no personal files, names or chats visible:
1. Search for an app with results (dark theme)
2. Maths and currency results
3. AI chat answering a question (shows the "can be wrong" notice)
4. Writing tools on selected text
5. Read text on screen
6. Settings > Controller, or the controller wheel over the desktop
7. Light theme search

`wincast_snap.exe` renders every screen in both themes; use its output as a base, or real captures.

**Search terms** (up to 7): launcher, keyboard launcher, productivity, window manager, clipboard, AI assistant, controller

**Copyright and trademark info:** Copyright (C) 2026 Bharath Gempala. Licensed under the GNU GPL version 3.

**Additional license terms:** GNU General Public License version 3: `https://www.gnu.org/licenses/gpl-3.0.html`.
The Wincast name and logo are not covered by the GPL.

**Developed by:** Bharath Gempala

## 5. Pricing and availability

- Price: Free. No in-app purchases.
- Markets: all.
- Visibility: Public (or "Private audience" first to test the Store install with your own account).
- Release: "as soon as it passes certification", or manually if you want to check the Store page first.

## 6. Notes for certification (reviewer notes)

Paste into Submission options > Notes for certification:

> Wincast is a keyboard launcher. To open it, tap the Windows key alone (or press Alt+Space). The first run shows a
> short welcome.
>
> AI features are optional and need Ollama (https://ollama.com, free) with a model, e.g. `ollama pull gemma3:4b`,
> or an API key for a cloud provider entered in Settings > AI. Without either, the AI screen explains how to set it
> up; all other features work.
>
> Game controller: connect any Xbox-compatible controller. A card asks whether to control the PC with it. Hold View +
> Menu for one second to take or give back control. A controller is optional.
>
> runFullTrust is needed for the low-level keyboard hook (Windows-key tap), global hotkeys, managing other apps'
> windows, UI Automation for the writing tools and controller input.
>
> No account or sign-in. The app sends nothing on its own; network use is limited to: currency rates
> (open.er-api.com, api.coingecko.com) when a currency is typed, the cloud AI provider the user picks, and web
> searches opened in the user's browser. API keys entered by the user are stored on the PC, encrypted with Windows
> DPAPI, and sent only to that provider.

## 7. Optional: the Windows App Certification Kit (WACK) on this PC

Partner Center runs the same checks after upload, so this only gets the answer earlier. WACK installs and starts the
package, which would put a second Wincast on the Windows key, so quit the installed one first (tray icon > Quit).
In an **administrator** PowerShell, from the repository folder:

```powershell
$ac = "${env:ProgramFiles(x86)}\Windows Kits\10\App Certification Kit\appcert.exe"
& $ac reset
& $ac test -appxpackagepath "$PWD\packaging\out\Wincast_0.9.0.0_x64.msix" -reportoutputpath "$PWD\packaging\out\wack.xml"
```

If it says the package isn't signed or can't be installed, skip it and rely on the Partner Center checks. A test
signature needs a self-signed certificate trusted on this PC, which isn't worth it for a one-off. Afterwards:
`Get-AppxPackage *Wincast* | Remove-AppxPackage`, then start Wincast again from Start.

## 8. After submission

- Certification usually takes up to 3 business days. If it fails, the report names the policy; fix and resubmit.
- After it's live: replace `#store` in `site/index.html` and `site/help.html`, set the release date in
  `site/changelog.html` and `CHANGELOG.md`, and tag the release in git.
