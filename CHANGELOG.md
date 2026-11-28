# Changelog

All notable changes to Wincast. Versions follow the Microsoft Store releases.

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
