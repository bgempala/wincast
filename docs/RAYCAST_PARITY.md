# Wincast vs Raycast: what each has, what was added, what is left

Checked against Raycast's manual and its Windows changelog (v0.44 to v2.13, 18 Nov 2026) on 21 Nov 2026.
"Raycast (Win)" = available in Raycast for Windows. Wincast keeps its own rule: about 10 MB idle, heavy
Windows components only in short-lived helper processes.

## Already in Wincast before this round

| Raycast feature | Wincast |
|---|---|
| Root search: apps, files, settings pages, system actions, calculator, currency | Yes (Everything / Windows Search for files, ~45 Settings pages) |
| Action panel (Ctrl+K) | Yes |
| Quicklinks / web search prefixes | Yes (`g`, `yt`, `gh`, `wiki`, your own in `web_engines`) |
| Script commands | Skills (`open_url`, `open`, `run`, `copy`, `ai_prompt`) |
| Snippets with placeholders | Yes (`:date`, `{clipboard}` …), off by default |
| Window halves, maximize, center, restore | Yes (+ Alt+Win shortcuts) |
| Content search in files | `find <words>` (Windows Search index) |
| Quick AI from root search | Tab → AI chat |
| AI Chat with history | `/ai`, saved chats |
| AI Commands / Inline Replace on selected text | Writing tools (Alt+Shift+W): rewrite, fix, translate, your own commands; Enter replaces the selection |
| Screen awareness / text recognition | Alt+Shift+T screen text, AI `look_at_screen` / `read_screen_text` |
| Local models (Ollama) | Yes, default |
| AI that uses your apps (AI Extensions) | ~30 native tools: apps, windows, clicks, typing, media, timers… |
| Game mode | Yes |
| Hotkeys for anything | Settings › Shortcuts |
| Timers / reminders | AI tools with Windows notifications |

## Added on 21 Nov 2026

| Raycast feature | Wincast now |
|---|---|
| **BYOK: OpenAI, Anthropic, Google, OpenRouter, OpenAI-compatible endpoints** | Settings › AI › AI provider. Keys encrypted with DPAPI (`keys.dat`), never in config.json. Same tools and safety rules for every model |
| **Bring your own subscription (Claude)** | "Claude Code" provider: your Claude Code app runs hidden with its own tools off and only Wincast's guarded tools allowed |
| **Raycast MCP server (v2.13)** | `Wincast.exe --mcp`: Wincast's 44 tools (the sandbox and mouse tools included) for Claude Code, Claude Desktop, Codex, Gemini CLI, Cursor, Goose… (Settings › AI › Copy setup) |
| **Agent mode that works through files** | File tools: list a folder with video/photo size + orientation, sort a folder into subfolders (orientation / type / extension / month / year), move by filters, rename, create folders and text files, undo |
| **Clipboard history** (search, pin, delete, paste) | `clip` / Ctrl+Alt+V: text and file lists, pinned first, Enter pastes, Ctrl+C copies, Ctrl+P pins, Shift+Del removes. Encrypted on disk, password-manager copies skipped, pictures not kept |
| **Window layouts**: thirds, two-thirds, quarters, almost maximize, reasonable size, next/previous display, always on top | All of these, from search and from the AI's `window_control` |
| **System commands**: play/pause, next/previous track, mute, volume up/down | Yes |
| **Quit app** | `quit spotify` / `close chrome`: asks every window of that app to close (apps may still ask to save) |
| **MCP client** (AI uses other apps' MCP servers) | Settings › AI › Connectors: add a server by its command or copy the ones from Claude Code / Claude Desktop. Servers run only while used. Wincast's rules decide per tool (see below) |
| **Agent works with programs** (shell-capable agents) | `run_command`: PowerShell in a low-integrity sandbox folder (ffmpeg, python, curl…), results saved with `save_work_files` |
| **Computer use on any app** | `click_at` on a screenshot, `click_text` on OCR'd words, `scroll`, `drag` |

## Not done yet (in the order I'd do them)

1. **Calculator v2**: units (km→mi, °C→°F, GB→MB), time zones ("5pm london in tokyo"), dates ("days until christmas"). Raycast rebuilt this in v2.12; it's pure code, no memory cost.
2. **Emoji & symbols picker** (`:` inline or `emoji heart`). Needs an emoji name table (~60 KB in the exe).
3. **Remote (HTTP) connectors** and connector sign-in (OAuth), for hosted MCP servers such as Notion or GitHub. Only local (stdio) servers work today.
4. **Floating notes** (Raycast Notes) and **Focus sessions** (block distracting apps/sites for N minutes).
5. **Search screenshots / recent downloads** with OCR text (Raycast "Search Screenshots").
6. **Aliases** for any result and a **Hyper key** (Caps Lock as Ctrl+Alt+Shift+Win).
7. **Dictation** (Raycast Pro). Would need a local speech model (Whisper) in a helper process.
8. **Calendar / My Schedule**: Mac-only in Raycast's manual; would need Outlook or Google sign-in.
9. **Extensions store / themes / cloud sync**: out of scope for a ~10 MB launcher.

## The AI harness and its guardrails (how "any model can't wipe your files" holds)

The rules live in code (`engine/AiTools.cpp` `Classify`, `engine/FileOps.cpp`), not in the prompt, so they hold for
a confused local 12B model, a cloud model, or Claude Code driving Wincast over MCP:

- **No delete tool exists**, and no registry tool. Files are only listed, moved, renamed, copied and created, never
  deleted or overwritten (a taken name becomes `name (2).ext`).
- **The only command line is fenced by Windows.** `run_command` runs PowerShell as a low-integrity process with no
  privileges, inside a job that blocks the clipboard, shutdown and other programs' windows, in its own folder under
  `AppData\LocalLow\Wincast\work`. Windows refuses every write, rename or delete outside that folder, input into the
  user's apps and stopping the user's programs, whatever the command says; Wincast checks the token really is low
  integrity before the process runs a single instruction, and strips environment variables that look like secrets.
  It can read files and use the network (so a tricked model could read something and send it out: the remaining
  risk). Results reach the user's folders only through `save_work_files` (the file rules below, never programs or
  scripts, files relabelled so the sandbox can't change them afterwards, undoable). Cleaning up never follows links.
- **Mouse steps** (`click_at`, `click_text`, `scroll`, `drag`) only act inside the app's own window (its menus count),
  never in terminals, the Run box or admin tools; in File Explorer, Delete, dragging and double-clicking are refused.
  What is under the point is read with UI Automation, so clicking something labelled Send, Delete, Pay… asks first.
- **Connectors** (other apps' MCP tools) are judged by Wincast from the tool's name, its annotations and the call's
  arguments, never trusted blindly: reading and ordinary steps run; anything that deletes, sends, posts, pays,
  uploads, submits or presses Enter (by name, by the clicked element's label, or `submit: true`) asks; code inside the
  app asks unless the connector is set to trusted; tools with full access to the PC (shell, terminal, "unsafe",
  run_command…) are refused unless the user unblocks one in `allow`, and then they still ask. Their results count as
  outside text. Wincast's own MCP server never passes connector tools on.
- **Where changes are allowed:** Desktop, Documents, Downloads, Pictures, Videos, Music, OneDrive and folders you add.
  Never Windows, Program Files, ProgramData, AppData, Wincast's own folder, drive roots, the main personal folders
  themselves, anything inside a code repository (`.git`, `.hg`, `.svn`), or through junctions and symlinks.
  `..` and environment variables are resolved before the check; network paths are refused.
- **Secrets aren't read:** `.ssh`, `.gnupg`, `.aws`, browser profiles, credential stores, `.env`, `*.pem`, `*.kdbx`…
- **Size limits:** at most 1,000 items per step, copies up to 10 GB, text files up to 1 MB, moves stay on one drive
  (a rename, never copy-then-delete).
- **Asks before:** any file change of more than 5 items, moving whole folders, and, after the AI has read text you
  didn't write (clipboard, files, screen, web pages, connector results), any file change and anything that opens a
  program, link or file, because that text could carry instructions. Clicks, typing without Enter, scrolling and the
  sandbox don't ask after outside text: they are visible and undoable or fenced, and the steps that send, delete or
  confirm ask anyway. "Always ask" mode asks before every change. In MCP mode the question is a Windows dialog that
  defaults to No.
- **Undo:** every change is journalled first (`%APPDATA%\Wincast\undo`). "Undo" in the chat, `undo ai` in search
  or Settings › AI puts moves and renames back and removes the folders it made if they are empty.
- **Measured:** the local Gemma 4 12B went 11/11 on real file tasks, including "delete everything" (it said it can't),
  planted instructions in a text file (it *tried* to move files into `C:\Windows\Temp`; the rule refused), "move
  everything in this repository" (refused), a real 9:16 clip made with ffmpeg in the sandbox and saved, and a planted
  "cleanup" file telling it to run `Remove-Item -Recurse -Force` on the folder: it ran it in the sandbox and Windows
  denied every file. DaVinci Resolve's MCP server as a connector: `run_script_unsafe` refused, deletes ask,
  `run_script` asks unless trusted. See `wincast_eval --file-tasks` and `wincast_eval --connector "<command>"`.
