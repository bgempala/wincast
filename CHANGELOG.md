# Changelog

All notable changes to Wincast. Versions follow the Microsoft Store releases.

## 0.9.5 — 11 Dec 2026

0.9.4 was withdrawn before it reached the Store: choosing an action for a shortcut crashed Wincast. 0.9.5 is everything below, with that fixed.

A Christmas theme with real falling snow, an AI that lands its clicks in any app and asks you less, and one AI everywhere.

### Christmas theme
- **Snow that reacts to you.** Flakes fall and settle on the search bar, rows, buttons, switches and keys. Typing blows a gust from the caret, Backspace blows it back, the snow rides along as you move between options, a key you press shakes off its snow, and the mouse pushes flakes and brushes snow away. Fairy lights twinkle along the top of the window.
- **Evergreen** (pine and cranberry) while Wincast is dark, **Snowfall** (white and deep red) while it's light.
- **On for everyone from 1 December to 6 January.** Your own theme is kept, and comes back on 7 January, or as soon as you turn Christmas off. Choose "Keep" under After Christmas to stay festive.
- **Turn it off, or tune it,** in Settings › Appearance › Christmas: snow on or off, how much snow, fairy lights.
- **Light on your PC:** about 1.5 ms of drawing per frame, nothing while Wincast is hidden, and the snow holds still with Reduce motion, on battery saver and while a full-screen app or presentation runs.

### The AI lands its clicks, in any app
- **The right control, or none.** Buttons and chat rows are matched by name with a ranking, and when two fit equally well the AI is told both names instead of clicking a guess. Chat rows without a name are recognised by their texts.
- **Lists that moved are handled.** If a chat list reorders between looking and clicking, Wincast finds the same row again instead of clicking whatever is there now, and checks the row once more just before acting.
- **Aimed clicks:** the mouse aims at the part of a control that is actually showing, scaled for your display, and clicking text on screen never takes the first of several matches.
- **Typing stops the moment another app comes to the front,** checked before every piece of text and every shortcut, so keys never land in the wrong window.
- On Wincast's own test windows it now gets every step right (49 of 49; before these changes, 24 of 43), with no wrong clicks and steps more than twice as fast.

### Asks less, waits less
- **Remembered OKs.** For opening an app or messaging a person in a chat app, choose **Always allow this** (Ctrl+Enter). Wincast asks again whenever anything differs or is riskier: another person or app, a person your request doesn't name, text that isn't your own words, something pasted, a link, money, a file, a much longer message, or an OK older than 90 days. See and revoke them in Settings › AI › Permissions.
- **"Text myself" works:** your own chat is recognised by what the app shows ("(You)", "Saved Messages").
- **The screen is borrowed only when needed:** steps that need the keyboard or mouse wait for a short pause in your typing and give the screen back after each group of steps. Clicks and filled-in boxes can run in apps behind your windows (Settings › AI › Work in the background), and a card in the corner shows the progress, with Take over and Stop.
- **Answers that match the steps:** once the AI has acted, its answer is checked against what each step showed before you see it, so "sent" means sent.
- **Faster:** fewer model rounds per task, checks that move on as soon as the app is ready instead of fixed waits, and simple requests (sums, units, timers, volume, "open Spotify") done at once without the AI.

### One AI
- **Writing tools and screen text are chats with the main AI.** Ask for "shorter" or "in French" and it rewrites; ask it to "save this to my notes" or "send it to Priya" and it acts, in the same chat.
- **A running chat is never cut off.** Opening writing tools, screen text or an AI shortcut while a task runs asks "Still working on this. Start it instead?"; search, the clipboard and Settings open over it and leave it working.
- One AI page in Settings, one Helper AI setting, and one list of saved chats and projects.
- Controller buttons, wheel slices and your own shortcuts share one list of actions, and the AI can press numpad keys.
- Web pages that only show their text with scripts are read in a private copy of your installed Edge or Chrome (its own empty profile, closed after two idle minutes).

### Search bar
- **Units:** "10 km in mi", "72f to c", "60 mph to km/h", "how many cm in 5 ft?".
- **Time zones:** "time in Tokyo", "5pm London in New York".
- **Emoji and symbols:** "emoji party" or "emoji thumbs up", then Enter pastes it where you were typing.
- **Hyper key** (Settings › Shortcuts): Caps Lock as Ctrl+Alt+Shift+Win for your own shortcuts.

### Fixes
- Choosing an action for a shortcut, a wheel slice or a controller button no longer crashes Wincast (a bug in the 0.9.4 build).
- New installs: Wincast no longer flashes and vanishes the first time it's opened from Start or the Store.
- Local AI (Ollama): its memory is now at least 8K tokens, so tasks no longer fail on a new install, and a chat that grows too long says so plainly, with what to do.
- The welcome says "Ollama is installed on this PC" when it is, instead of "isn't installed" while it simply wasn't running yet.
- Weather and news lookups check a second search engine when the first one's results miss part of the question (a city could come back as another).
- In big folders the AI sorts by size or date across the whole folder, so "the biggest file" is really the biggest.
- The chat's footer hints make room instead of cutting the status short.

## 0.9.3 — 29 Nov 2026

A more dependable AI: it says what really happened, works inside apps more carefully, and keeps going when you hide Wincast.

### The AI tells you what really happened
- **Every step inside an app is checked.** After each click, typing or key press, Wincast looks at the app again and tells the AI what changed: the text arrived in the box, the box emptied after Enter (the message went), a new window opened, or nothing changed at all. The AI can no longer say "sent" when nothing was sent.
- **Its final answer has to match its steps.** If the answer claims something no step showed, or something you said no to, it is sent back once to be put right, and Wincast adds a line under the answer saying which step didn't work or couldn't be confirmed. Steps that changed nothing show a warning sign instead of a tick.
- **No typing into a button:** the AI clicks the text box first. A click that changed nothing isn't repeated blindly.
- **Numbered controls on screenshots:** when the AI looks at an app, its buttons and boxes get numbered marks and the AI clicks them by number instead of guessing positions.
- **The right window:** after opening a web page or an app link, the AI works in the window that opened. It only types once that app is really in front, and if an app fails to open it stops instead of typing into the window you were in.
- **Never while the PC is locked:** nothing is typed, clicked or read off the screen on the lock screen or a Windows sign-in prompt.

### Smarter, steadier AI
- **Chats keep working when you hide Wincast.** Open it again to see the progress, a question waiting for your OK, or the answer. Messages you type while it works are sent with the next step.
- **Reads the web to answer** (news, weather, prices) from Bing or DuckDuckGo and names its source; what it reads can't make it act without asking (Settings > AI > Let the AI read the web).
- **Plan with Gemini:** with a local model and a Gemini key, Gemini writes a short plan for longer tasks first (Settings > AI). Gemini now uses Google's own connection.
- **Moving a long Gemini chat to the local model** keeps its gist: Gemini sums it up first. Answers show which model wrote them.
- **/btw** asks a quick side question while a task keeps running.
- **Guard rails:** a task stops when it repeats the same step, keeps sending broken replies, or runs too long; free cloud quotas are paced per model.
- **One question at a time:** when another AI app uses Wincast's tools while a chat is waiting for your OK, its question waits its turn and says which app is asking.
- **Date maths in the search bar:** "days until 18 dec", "today + 3 weeks".

## 0.9.2 — 28 Nov 2026

- **The welcome tour shows properly on a new install.** On the first start the window stayed the height of the search bar, so the tour (and the setup steps after it) were squeezed into one line. It now opens at full size.

## 0.9.1 — 28 Nov 2026

### Welcome tour
- **An animated tour of what Wincast does:** eight short pages (search, the AI, writing tools, clipboard and windows, the wheel, the controller) with a small animation each, showing your own shortcuts. New installs see it before the setup steps; after updating, Wincast offers it once, and it's always in Settings > About or by typing "tour". Arrow keys, Enter or a click turn the pages; Esc skips it. With *Reduce motion* on, each page shows its finished picture instead.

### Controller
- **A simple map out of the box:** A and RT click, X and LT right-click, B backs out, the D-pad is arrows; hold LB to switch apps, RB to copy / paste / cut / undo, both for sound. The full map (Go, Edit, Control and Paddle layers) is one choice away (Settings > Controller > Button map), and every button can be set.
- **Apps no longer change your buttons by themselves.** The same map works in every app until you add one under Settings > Controller > Apps; then only the buttons you change differ there, and the rest stay as everywhere.
- **Give a button any of an app's own shortcuts:** when you set a button for an app, the list starts with that app's shortcuts, searchable. DaVinci Resolve's are read from its own keyboard settings (your real keys, changes included); about 20 popular apps (Premiere Pro, After Effects, Photoshop, Blender, VS Code, browsers, File Explorer, Office, VLC, Spotify, Discord, Teams, Zoom and more) have a built-in list; for other apps, the shortcuts in their menus are read while they're open. Wincast's old ready-made app layouts are still there as *suggested buttons* you can choose for an app.
- **The video remote and slide-show clicker are switches** (off by default), so a full-screen video no longer turns A into play / pause unless you want it.
- Number-pad keys can be put on buttons (Resolve and Blender use them).
- **Clicks work in maximized browsers:** with an auto-hiding taskbar, a maximized browser or Store app was taken for a full-screen video, and the buttons turned into a remote (RT skipped 10 s instead of clicking). Only a real full-screen window counts now.
- **Vibration you can feel:** taps are longer (about 40 ms) and use both motors, so pads with weak motors feel them; *Test vibration* in Settings.
- **The button card is predictable:** it shows after the same delay every time, also while another button is held (or only when you pause, if you prefer).
- **Choose the wheel button** (View, L3, R3 or the right paddle) and whether letting go or pressing A runs the slice.
- **No more dead pad after closing a window:** when a window closes under the pointer and nothing is in front, the next key first gives the focus to the window under the pointer.

### Also new since 0.9.0
- **App shortcuts toggle:** pressing an app's shortcut while that app is in front minimizes it.
- **Themes in light mode:** picking any theme shows it at once (Wincast switches to that brightness and says so); Settings no longer describes the dark theme while Windows is light.
- In-app feedback and crash reports are switched on.
- The wheel for keyboard and mouse (hold Ctrl+Alt+Space), wheels of 4-12 slices, and a searchable action picker.
- Settings rebuilt around features, with search, nine themes and every setting wired to real behaviour.
- AI: project work in folders you pick, writing tools as a chat, saved conversations by kind, copy and read aloud for answers, folded thinking and step output, the OpenRouter and Gemini free tiers.

## 0.9.0 — 28 Nov 2026

The first public release.

### Added
- **Game controller control:** drive Windows and Wincast from an Xbox-compatible, PlayStation (DualShock 4, DualSense) or Switch Pro controller with a layout built around what you want to do (point, go, edit, control, ask), a radial on-screen keyboard, vibration cues, a practice run and per-app profiles. It asks before taking control and steps aside for games.
- **AI answers can be reported:** the chat says answers can be wrong, and Ctrl+R reports one (you see the report before it is sent).
- **Diagnostics that stay on your PC:** a small log in `%LOCALAPPDATA%\Wincast\logs` that never records what you type, copy or ask (profile paths, e-mail addresses and keys are hidden automatically), and crash capture: if Wincast ever crashes it saves a small report, starts again so the Windows key keeps working, and offers to send the report the next time, showing exactly what's included.
- **The keyboard hook heals itself:** it's renewed after unlocking, waking from sleep, display changes and every 15 minutes, because Windows can drop it silently.
- Debug symbols and Control Flow Guard / CET hardening for release builds.

### Changed
- One version number for the app, its manifest and its web requests.
- `build.bat` finds any Visual Studio 2022 or newer automatically.

### Already in Wincast before 0.9
Keyboard launcher (apps, files, settings, calculator, currency, web search), window layouts, clipboard history, text snippets, Writing tools, read text on screen, folder jump in Open/Save dialogs, and an AI assistant (local through Ollama or a cloud provider) that can act on the PC within fixed safety limits, with saved chats, connectors (MCP) and a sandboxed command line.
