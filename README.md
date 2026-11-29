# Wincast

Use your whole Windows PC from a game controller. Free, open source, about 10 MB.

It's also a keyboard launcher for Windows 11 (press one key, type, press **Enter**) with an optional AI that can run privately on your PC.

[![Wincast: plugging in a controller, switching apps, the wheel and typing with the sticks](docs/media/demo.gif)](https://bgempala.github.io/wincast/#trailer)

[Watch the 23-second demo with sound](https://bgempala.github.io/wincast/#trailer) (real Wincast screens with sample data, sped up).

- **Game controller:** point, click, scroll, switch apps, type on a radial keyboard and use each app's own shortcuts from an Xbox-compatible, PlayStation (DualShock 4, DualSense) or Switch Pro controller. Nothing extra to install, and it steps aside while a game runs.
- **Launcher and tools:** apps, files, Settings pages and system actions, maths and currency, web search, window layouts, clipboard history, writing tools and reading text on screen.
- **Optional AI:** a local [Ollama](https://ollama.com) model or a cloud provider you choose, which can chat, rewrite text, organize files and carry out tasks in other apps. Its limits are enforced in Wincast's code, not in the prompt: there is no delete tool, its command line runs in a Windows sandbox, and serious steps wait for your OK.

**[Get Wincast Launcher from the Microsoft Store](https://apps.microsoft.com/detail/9N3SW138BSC0?cid=gh-readme)** (free, updates itself), or [build it from source](#build-from-source).

Designed and directed by Bharath Gempala, built with AI.

No account, no telemetry. [Privacy](#privacy) lists exactly what goes online, and when.

## Install

Install it from the [Microsoft Store](https://apps.microsoft.com/detail/9N3SW138BSC0?cid=gh-readme). A short welcome asks how you want to open Wincast (a tap of the Windows key, Alt+Space or Ctrl+Space), sets up AI or skips it, and asks whether it starts with Windows. The [changelog](CHANGELOG.md) lists what each version changed.

### Build from source

1. Install the Visual Studio 2026 Build Tools (C++ workload) and CMake.
2. Run `build.bat`, then `install.bat`.

This installs to `%LOCALAPPDATA%\Programs\Wincast`, adds a Start Menu entry and starts Wincast hidden at every sign-in through a Task Scheduler task named `Wincast` (more reliable than the Run key, which Explorer sometimes skips). To stop it starting with Windows, disable that task in Task Scheduler. To remove it, run `uninstall.bat` in the install folder. Your settings and history in `%APPDATA%\Wincast` are kept.

### AI (optional)

The controller, the launcher and the tools need no AI. For the AI features, install Ollama and pull a model (`ollama pull gemma3:4b`, for example), or add a cloud provider's key in Settings > AI. Wincast starts Ollama in the background when needed and picks an installed model if you haven't chosen one.

## Shortcuts

| Keys | What it does |
|---|---|
| Tap **Win** (or the key you chose) | Open or close Wincast (Win + another key still works as usual) |
| **Alt+Shift+W** | Writing tools on the text selected in any app |
| **Alt+Shift+T** | Read text on screen: drag a box, then copy, translate or explain it |
| **Ctrl+Alt+J** | In an Open or Save dialog: jump to a folder open in File Explorer |
| **Alt+Win+←/→/↑/↓**, **Alt+Win+C** | Snap the active window left or right, maximise, minimise, or centre it |
| **Ctrl+Alt+V** | Clipboard history (Enter pastes, Ctrl+C copies, Ctrl+P pins, Shift+Del removes) |

If another program already owns one of the feature shortcuts, Wincast picks a free alternative and Settings shows which one. Change them in Settings, or turn one off by setting it to an empty string in `config.json`.

**Inside Wincast:** ↑/↓ to move, Enter to open, Ctrl+Shift+Enter to run as administrator, Ctrl+O to show in File Explorer, Ctrl+C to copy the path, Ctrl+K for all actions, Esc to close. Drag a file result into another app to copy it there.

## What you can type

| Type | Result |
|---|---|
| `chrome`, `notepad` | Apps (Start Menu and Store apps), ordered by how often you pick them |
| `report.pdf` | Files: whole drive with [Everything](https://www.voidtools.com) running, otherwise the Windows Search index and your own folders |
| `find quarterly budget` | Documents that *contain* those words (Windows Search index) |
| `bluetooth`, `display`, `lock`, `restart`, `empty recycle bin` | Settings pages and system actions. Restart, shut down, sleep and sign out ask for a second Enter. |
| `next song`, `mute`, `volume up`, `play` | Media and volume |
| `left third`, `top right`, `almost maximize`, `next display`, `always on top` | Window layouts (thirds, two-thirds, quarters, other monitor) for the window you came from |
| `quit spotify`, `close chrome` | Ask a running app's windows to close (the app may ask to save) |
| `clip`, `clip invoice` | Clipboard history, searchable |
| `undo ai` | Put back the AI's last file change |
| `12*(3+4)`, `15% of 2340` | Maths |
| `100 usd to inr` | Currency |
| `g pizza`, `yt lofi`, `gh ollama`, `wiki rust` | Web search with a prefix (edit `web_engines` to add your own) |
| `/ai <question>` | Chat with the local model. With "Let the AI do things" on it can also use your PC: open and arrange apps, read the screen, selection or clipboard, check battery and disk, control music, set timers, and click or type inside apps (see **The AI** below). |
| `/ai` | Your saved chats, newest first, under the ask row. Type words after it to find a chat; Enter continues it |
| `wincast` | Settings |

## Game controller

Wincast reads Xbox-compatible (XInput) controllers, and DualShock 4, DualSense (including the Edge) and Switch Pro controllers over USB or Bluetooth. When you connect one, a card asks whether to control the PC with it. Hold **View+Menu** for a second to take control later or hand it back.

The default map is small: the left stick moves the pointer, the right stick scrolls, A or RT clicks, X or LT right-clicks, B is Esc and the D-pad is the arrow keys. Hold LB to switch apps, RB to copy, paste, cut or undo, both for media and volume, and View for the wheel. Hold R3 (the right stick) for the radial keyboard. Settings > Controller has the full map, per-app buttons picked from each app's own shortcuts, and every binding. On an ROG Ally, use Gamepad mode: in Desktop mode its controls send mouse and keyboard input, and Wincast can't see the controller. The [help page](https://bgempala.github.io/wincast/help.html#controller) has the details.

## The AI

Runs locally through [Ollama](https://ollama.com) unless you pick another provider (below). Models that support tool calling (Gemma 4, Qwen 3.5, GPT, Claude, Gemini and most current models) get 44 tools (plus your connectors' tools) and decide themselves when to use them. Try "open notepad and snap it left", "summarize this" with text selected, "what does this error mean", "what's using my memory", "pause the music", "set a timer for 10 minutes", "remind me to call mom at 6pm". Older models fall back to a simpler action list.

- **Organizes files:** "sort the videos in this folder into vertical and horizontal", "move the PDFs in Downloads into a folder called Docs", "how many vertical videos are in Videos\Trip?". It reads each video's and photo's size and rotation from the file itself (MP4/MOV, MKV/WebM, AVI, JPEG, PNG, HEIC…). "This folder" means the folder open in File Explorer. Nothing is deleted or overwritten, and "undo" puts the last change back.
- **Uses programs, in a sandbox:** "make a vertical 9:16 version of the first 3 seconds of clip.mp4 and save it in Videos\Shorts", "convert these to MP3", "how long is this video?". `run_command` runs PowerShell (ffmpeg, python, curl… whatever is installed) in a work folder at Windows' **low integrity level**, the mechanism browsers use to sandbox web pages: it can read your files, but Windows itself stops it from changing, renaming or deleting anything outside its folder, typing into your apps, using the clipboard or stopping your programs, whatever command a model writes. `save_work_files` then moves the results into your folders (never replacing a file; undo takes them back). Work folders live in `%USERPROFILE%\AppData\LocalLow\Wincast\work` and unsaved ones are removed after 7 days.
- **Uses apps without readable buttons** (video editors, canvases, games, some web pages): `click_at` a point of a screenshot (vision models), `click_text` on words it reads on screen (any model), `scroll` and `drag`. Clicks outside the app's window, in terminals, on Delete in File Explorer, and drags or double-clicks in File Explorer are refused; clicking something labelled Send, Delete, Pay… asks first.
- **Connectors** (Settings › AI › Connectors): other apps' tools through [MCP](https://modelcontextprotocol.io). Add one by the command that starts it (`npx @playwright/mcp@latest` gives the AI a browser), or press *Use connectors from Claude apps* to copy the ones set up in Claude Code or Claude Desktop (for example DaVinci Resolve's `ResolveMCP.exe`). Each runs as its own process only while it is used (stopped after 10 idle minutes); tool lists are cached in `%LOCALAPPDATA%\Wincast\connectors.json`. Wincast, not the connector or the model, decides what each tool may do: reading and ordinary steps run; deleting, sending, posting, buying, uploading, submitting and pressing Enter ask; code inside the app (a page's JavaScript, a Resolve script) asks unless you set that connector to *On, trusted*; tools with full access to the PC (shells, terminals, "unsafe" scripts) are refused.
- **Sees:** the window you opened Wincast from (and a browser's address or Explorer folder), your selection, the clipboard, the text on screen (Windows OCR), a screenshot for vision models, open windows, battery, Wi-Fi, disks, memory, CPU, the programs using the most memory, files by name or by content.
- **Does:** opens and switches apps, snaps or closes windows, opens links, app deep links and Settings pages, searches the web, controls playback and volume, sets timers and reminders (a Windows notification, kept across restarts in `%APPDATA%\Wincast\timers.json`), converts currency, calculates, copies, runs your Skills, locks the PC, switches dark mode, and clicks and types inside apps step by step.
- **Asks first** (Settings > AI > When the AI does things): **Auto** runs what you ask and stops for your Enter before serious steps: clicking Send / Delete / Pay and similar, typing that presses Enter, closing a window, a Skill that starts a program, and, after it has read text you didn't write (clipboard, a file, the screen, a web page, a connector's result), any file change and anything that opens a program, link or file, since that text could contain instructions. Ordinary clicks, typing without Enter, scrolling and the sandboxed command line don't ask: they can be seen and undone, or Windows keeps them inside the sandbox. **Always ask first** waits for Enter on every step that changes something. Reading never asks.
- **Never**, whatever the setting or model: delete files, overwrite files, run commands or scripts outside its sandbox, use a connector tool with full access to the PC, drag or double-click in File Explorer, shut down, restart, sleep, sign out, empty the recycle bin, open programs or scripts as files, type or click in terminals, the Run box, Registry Editor, Task Manager or disk tools, or press Delete in File Explorer. File changes only happen in your personal folders (Desktop, Documents, Downloads, Pictures, Videos, Music, OneDrive, and folders you add in Settings › AI), never in system or program folders, AppData, code repositories or through links, at most 1,000 items per step, and the AI can't read key or password files (.ssh, .env, browser profiles…). Changes of more than 5 items ask first. These rules are in Wincast's code, not in the prompt, so they hold for every model. Details: [docs/RAYCAST_PARITY.md](docs/RAYCAST_PARITY.md).

**Providers** (Settings › AI › AI provider): **Ollama** (local, default), **OpenAI**, **Anthropic (Claude)**, **Google Gemini**, **OpenRouter**, **Custom** (any OpenAI-compatible server: LM Studio, llama.cpp, vLLM, Groq…) and **Claude Code**. API keys are stored encrypted for your Windows account in `%APPDATA%\Wincast\keys.dat` (or read from `OPENAI_API_KEY`, `ANTHROPIC_API_KEY`, `GEMINI_API_KEY`, `OPENROUTER_API_KEY`); *List models* fetches what your key can use. With a cloud provider, your messages and whatever the AI reads on your PC go to that provider. **Claude Code** runs your installed Claude Code app hidden (`claude -p`; sign in once with `claude` then `/login`) with all of its own tools switched off and only Wincast's tools allowed, so it plans with Claude but acts under the same rules.

**Wincast's tools in other AI apps.** `Wincast.exe --mcp` is a [Model Context Protocol](https://modelcontextprotocol.io) server. Settings › AI › *Use Wincast's tools in other AI apps* copies the entry to paste into Claude Code (`claude mcp add wincast -- "…\Wincast.exe" --mcp`), Claude Desktop, Codex, Gemini CLI, Cursor or Goose. The same refusals apply there, and steps that need your OK show a Windows dialog (default: No).

**Saved chats.** Every `/ai` chat is saved on this PC after each answer and when you close it, in `%APPDATA%\Wincast\chats` (one JSON file per chat plus `index.json`). Type `/ai` to see them; Enter reopens one where it stopped, with the conversation the model saw. In a chat, **Ctrl+H** goes back to the list and **Ctrl+N** starts a new chat. In the list, **Shift+Del** (or Ctrl+K > Delete chat) deletes one. Settings > AI > Chats turns saving off and has *Delete all saved chats*, which needs a second press. Screenshots aren't kept, and approvals that were still waiting can't be given after reopening. Writing tools results aren't saved as chats. Text the AI read in a chat that you didn't write (clipboard, a file, the screen) keeps counting as such for the rest of that chat, also after reopening it, so in Auto mode later steps that change something wait for your Enter.

When Wincast starts Ollama itself it turns on flash attention and an 8-bit KV cache (unless you set `OLLAMA_FLASH_ATTENTION` / `OLLAMA_KV_CACHE_TYPE` yourself), which lets a 12B model fit in 8 GB of video memory. On a laptop with switchable graphics, hybrid mode (the screen on the integrated GPU) leaves the whole NVIDIA memory to the model.

## Privacy

Wincast has no account, no analytics and no telemetry, and collects nothing. Your settings, chats and clipboard history stay on your PC. With Ollama the AI runs on your PC too.

What does go out:

- web searches you start (in your browser)
- currency rates (open.er-api.com and api.coingecko.com)
- requests to a cloud AI provider if you pick one, including any text, file or screenshot you ask it about
- connectors you add
- the network access of the AI's sandboxed command line

Crash reports and feedback are sent only when you press Send after seeing what's included. The [privacy policy](https://bgempala.github.io/wincast/privacy.html) lists every case.

## Writing tools

Select text anywhere and press **Alt+Shift+W**. You get Write, Rewrite, Summarize, Explain, Make shorter, Make longer, Fix spelling and grammar, Change tone, Change format and Translate, plus your own commands. You can also type any instruction ("make it sound less formal").

The result streams in. **Enter** replaces your selection (Ctrl+Z in that app undoes it), **Ctrl+C** copies, **Ctrl+R** retries, **Ctrl+D** shows what changed, and typing refines it. Wincast never sends Ctrl+C or Ctrl+V to a terminal window.

Add your own commands to `config.json`:

```json
"text_commands": [
  { "name": "Reply politely", "prompt": "Write a short, polite reply to this message." },
  { "name": "Explain like I'm 5", "prompt": "Explain this so a five-year-old would understand." }
]
```

## Skills: your own commands

Put one JSON file per skill (or an array of them) in `%APPDATA%\Wincast\skills\`. Type the trigger, then the rest of the query:

```json
[
  { "name": "Search Amazon", "trigger": "amz", "type": "open_url", "target": "https://www.amazon.in/s?k={query}", "icon": "🛒" },
  { "name": "Projects folder", "trigger": "proj", "type": "open", "target": "C:\\Users\\me\\Documents\\Projects" },
  { "name": "Ping", "trigger": "ping", "type": "run", "target": "cmd.exe", "args": "/k ping {query}" },
  { "name": "Email signature", "trigger": "sig", "type": "copy", "target": "Best regards,\nMe" },
  { "name": "Translate to Hindi", "trigger": "hi", "type": "ai_prompt", "target": "Translate to Hindi: {query}" }
]
```

| `type` | Does |
|---|---|
| `open_url` | Opens the address, with the query URL-encoded into `{query}` |
| `open` | Opens a file, folder or program |
| `run` | Runs `target` with `args`, `{query}` filled in |
| `copy` | Puts `target` on the clipboard |
| `ai_prompt` | Sends `target` to the local AI, `{query}` filled in |

Optional fields: `subtitle`, `icon` (an emoji).

## Text snippets

Off by default (Settings > General > Text snippets): while on, Wincast watches what you type for triggers. Type a trigger anywhere and it's replaced. Snippets never fire in password boxes.

Built in: `:date` (2026-10-21), `:time` (14:05), `:now` (both), `:shrug`. Add your own; `{date}`, `{time}`, `{datetime}` and `{clipboard}` are filled in:

```json
"snippets_enabled": true,
"snippets": [ { "trigger": ":addr", "text": "221B Baker Street\nLondon" } ]
```

A trigger that is the start of a longer one fires first (`:d` before `:date`), so give triggers distinct starts.

## Custom shortcuts

Settings > Shortcuts, or in `config.json`:

```json
"hotkeys": [
  { "keys": "Ctrl+Alt+Shift+W", "type": "open_app", "target": "WhatsApp" },
  { "keys": "Ctrl+Alt+Shift+Left", "type": "snap_window", "target": "left" }
]
```

`type` is `open_app`, `open_item` (path or URL), `snap_window`, `ask_ai` (target is the prompt) or `search` (opens Wincast with the query typed). Shortcuts Windows reserves, and everyday ones like Ctrl+C, are refused. Settings warns about ones that clash with common apps.

## File Explorer menu

Settings > AI > File Explorer right-click menu adds "Summarize with Wincast" and "Ask Wincast about this file" for text and code files (under "Show more options" on Windows 11). It only writes per-user registry keys. `Wincast.exe --install-shell` and `--uninstall-shell` do the same from a terminal.

## Look

The "Graphite" design: neutral frosted glass, one accent colour taken from your Windows accent, Segoe Fluent Icons instead of emoji, results grouped under headings (Best match, Apps & files, Settings, System, Ask & search), and keycap hints that show only what matters. Dark and light follow the Theme setting.

## Settings file

`config.json` in `%APPDATA%\Wincast` (a copy beside `Wincast.exe` from an older version is moved there once; dev builds with a `portable.txt` beside the exe keep it there instead). `config.example.json` in the repo shows every key. Most options are in Settings (type `wincast`); after editing the file by hand, use Settings > About > Reload. Options that are only in the file:

| Key | Default | Meaning |
|---|---|---|
| `ollama_endpoint` | `http://127.0.0.1:11434` | Where Ollama listens |
| `ollama_model` | empty | Model to use; empty picks an installed one |
| `ollama_num_ctx` | 4096 | Context size in tokens; older chat messages are dropped to fit |
| `ollama_keep_alive_minutes` | 3 | How long Ollama keeps the model loaded after an answer |
| `ai_permission` | `auto` | `auto`: asks before serious steps only; `always`: asks before every step that changes something (also in Settings > AI). Replaces `ai_confirm_automation` |
| `ai_save_chats` | true | Keep `/ai` chats in `%APPDATA%\Wincast\chats` so they can be reopened (also in Settings > AI) |
| `ai_provider` | `ollama` | `ollama`, `openai`, `anthropic`, `gemini`, `openrouter`, `custom`, `claude_code` (also in Settings > AI) |
| `cloud_model` | empty | Model for the cloud providers; empty = the provider's default or a pick from its list |
| `cloud_base_url` | empty | `custom` provider: e.g. `http://127.0.0.1:1234/v1` |
| `claude_code_path` | empty | `claude.exe` if it isn't in `%USERPROFILE%\.local\bin` or on PATH |
| `ai_folders` | [] | Extra folders the AI may organize (system folders and repositories stay off limits) |
| `clipboard_history` | true | Keep a clipboard history (encrypted, `%APPDATA%\Wincast\clipboard.dat`) |
| `clipboard_hotkey` | `Ctrl+Alt+V` | Opens the clipboard history; empty = off |
| `mcp_servers` | {} | Connectors, in Claude Desktop's `mcpServers` shape (`{"playwright": {"command": "npx", "args": ["@playwright/mcp@latest"]}}`) plus `enabled`, `trust` (`ask` / `trusted`), `allow` (full-access tools you unblock; they still ask), `only` (offer just these tools) and `timeout` (seconds). Local (stdio) servers only. Also in Settings > AI > Connectors |
| `ocr_language` | empty | OCR language tag such as `en-US`; empty uses your Windows languages |
| `index_folders` | Desktop, Downloads, Documents, Pictures, Music, Videos | Folders Wincast indexes itself |
| `index_depth` | 3 | How deep it looks in them |
| `web_engines` | g, yt, gh, wiki, w, ddg, b, maps, so, r | `{ "prefix", "name", "url" }` with `{query}` in the URL |
| `game_mode` | true | Leave the Win key alone while a full-screen game or presentation runs |
| `glass_background` | true | Frosted backdrop drawn by Windows 11 behind the window (also in Settings > General). Off, or when Windows transparency effects are off: a solid background |

Learned rankings, currency rates and history live in `%APPDATA%\Wincast`. Store-app icons are cached in `%LOCALAPPDATA%\Wincast\icons`.

## Command line

| Flag | Does |
|---|---|
| `--hidden` | Start in the background (used at sign-in; if the window or graphics can't be set up yet it tries again every 5 s for about a minute); without it the window opens at once |
| `--no-hook` | Don't take over the Win key (for running a second, test copy) |
| `--ai-file "<path>" summarize\|ask` | What the File Explorer menu runs |
| `--mcp` | Wincast's tools as an MCP server on stdin/stdout, for other AI apps (no window, no hook) |
| `--install-shell` / `--uninstall-shell` | Add or remove the File Explorer menu entries |

`--search-index` and `--icon-batch` are internal helper modes; don't run them by hand.

## Development

`build.bat` builds `Wincast.exe`, `WincastOcr.exe` (the OCR helper), `wincast_tests.exe`, `wincast_eval.exe`, `wincast_bench.exe` and `wincast_snap.exe` into `build\Release`.

- Unit tests: `build\Release\wincast_tests.exe`
- AI evaluation against your installed model (needs Ollama): `build\Release\wincast_eval.exe tests\ai_eval_cases.json --verbose`
- Real file tasks in a throw-away folder (sorting, undo, a delete request, planted instructions, this repository): `build\Release\wincast_eval.exe --file-tasks --model <name> --verbose`; add `--provider custom --base-url http://127.0.0.1:11434/v1 --cloud-model <name>` to go through the OpenAI-compatible client instead
- One request through the Claude Code bridge: `build\Release\wincast_eval.exe --claude-code "…"`
- One command in a fresh sandbox work folder (what the AI would see): `build\Release\wincast_eval.exe --sandbox "ffmpeg -version"`; only some file tasks: add `--only "<words of the request>"`
- Try a connector: `build\Release\wincast_eval.exe --connector "npx @playwright/mcp@latest"` starts it, lists its tools and shows for each whether Wincast runs it, asks first or refuses it (nothing is saved)
- Look of every screen in the dark and light theme, without opening the window: `build\Release\wincast_snap.exe <folder> [scale]` writes PNGs drawn by the real renderer.
- Live UI scripts: `tests\live\*.ps1`. They drive real windows on your desktop, check which window is in front before every keystroke, and take whole-screen screenshots, so keep those out of the repo.

Test-only environment variables: `WINCAST_TEST_LOG=<file>` (decision trace), `WINCAST_TEST_SNIP=x,y,w,h` (the screen picker selects that area by itself), `WINCAST_TEST_ACCEPT_INJECTED=1` (the keyboard hook accepts synthetic keys), `WINCAST_LIVE_TESTS=1` (also run the live typing test).

Memory matters here: heavy Windows components (Windows Search's OLE DB, shell icon extraction, WinRT OCR) run in short-lived helper processes, so the launcher itself stays around 10 MB. `tests\live\mem_probe.ps1` measures before and after.
