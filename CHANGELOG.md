# Changelog

All notable changes to Wincast. Versions follow the Microsoft Store releases.

## 0.9.0 — unreleased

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
