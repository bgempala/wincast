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

## Added on 1 Dec 2026 (written, not built or tested yet)

| Raycast feature | Wincast now |
|---|---|
| **Calculator v2: units** | `engine/Units`: length, weight, volume, area, speed, data (KB…PB decimal, KiB…TiB binary, with a "Windows counts in 1024s" note), time, temperature, energy. "10 km to mi", "72f in c", "5 in in cm", "how many cm in 5 ft", "30 °C" alone (→ °F). Pure code, in the calculator, so the AI's `calculate` gets it too |
| **Calculator v2: time zones** | `WorldTime::AnswerQuery`: "time in tokyo", "india time", "5pm london in new york", "9:30 am in tokyo" (from here), "17:00 pst" (to here). Windows' own zone data, today's offsets; Enter copies hh:mm |
| **Calculator v2: dates** | Was already there ("days until 18 Dec", "today + 3 weeks") |
| **Emoji & symbols** | `engine/Emoji`: "emoji heart", "emoji" (popular), ":fire", "symbol arrow". Names from Windows' `icu.dll` (no table in the exe), plus everyday words (lol, thanks, party) and ~50 country flags. Enter pastes into the app you were in, Ctrl+C copies. Settings › Search › Emoji and symbols |
| **Hyper key** | Settings › Shortcuts › Hyper key: Caps Lock held = Ctrl+Alt+Shift+Win (or Ctrl+Alt+Shift); tapped alone = Caps Lock, Escape or nothing. Shortcuts accept "Hyper+K". The modifiers go down only when the next key comes, so a tap alone never fires Windows' Office key or Start |
| **Aliases** | Was already there (Settings › Shortcuts › Aliases, "ps" → Photoshop) |

## Not done yet (in the order I'd do them)

1. **Remote (HTTP) connectors** and connector sign-in (OAuth), for hosted MCP servers such as Notion or GitHub. Only local (stdio) servers work today.
2. **Floating notes** (Raycast Notes) and **Focus sessions** (block distracting apps/sites for N minutes).
3. **Search screenshots / recent downloads** with OCR text (Raycast "Search Screenshots").
4. Emoji skin tones and recently used emoji first (both need a little more data; not in the first version).
5. **Dictation** (Raycast Pro). Would need a local speech model (Whisper) in a helper process.
6. **Calendar / My Schedule**: Mac-only in Raycast's manual; would need Outlook or Google sign-in.
7. **Extensions store / themes / cloud sync**: out of scope for a ~10 MB launcher.

## Ideas from Raycast's Settings window (looked through on 28 Nov 2026, Raycast for Windows 2.14.1)

Nothing here is started. Graphite stays as it is (dark + light, glass, plain Fluent icons, not Raycast's coloured tiles).

### Settings design
1. **Search box at the top of the sidebar**: typing searches every setting on every tab (label, description, section);
   Enter jumps to the tab and selects the row. Results grouped by tab, "Nothing matches" when empty.
2. **Descriptions wrap to two lines** instead of being cut off with "…" (today: "Draw with the GPU", the Shortcuts
   intro, About's one-liner). Raycast wraps to two lines and then ends with "… Show more".
3. **Page header on About** (and perhaps AI / Controller / Wheel): the logo, name, version and one line, centred.
4. **Empty states in their own faded card** ("No connectors yet", "No projects") and a **+** at the right of a list's
   section heading to add one.
5. **Drill-in rows with a chevron** opening a sub-page, with the page name and a back arrow in the header, and a count
   badge on the row ("Connectors 2"). Would split the long AI tab: Provider & models, Connectors, Projects, Chats.
6. **Picture choices**: thumbnails for Theme or window size, a "− 100% +" stepper with a reset arrow, Aa/Aa/Aa text size.
7. **A commands table per feature**: name, alias, hotkey and an on/off tick for every command Wincast offers.
8. Small touches: a reset arrow next to a changed shortcut, a "Learn …" card with a short video, an on/off switch for
   a whole feature in its page header, a tinted card for an important notice.

### Launcher and keyboard
- **Fallback commands**: what Enter offers when nothing matches (web search, ask the AI, search files), user-ordered.
- **Back to the main search after N seconds** of being closed (Raycast "Pop to Root Search", default 90 s).
- **Search history**: Up arrow in an empty search box brings back recent searches; a Reset button in Settings.
- **Root search sensitivity** (Low / Medium / High), and toggles for including files / file contents in root search.
- **Which screen Wincast opens on** (screen with the mouse / with the active window / primary).
- **Escape behaviour** (clear the search → go back → close, or close at once).
- **Hyper key** (Caps Lock = Ctrl+Alt+Shift+Win) and **navigation bindings** (Alt+J/K or Emacs keys to move in lists).
- **Interface size** (small / medium / large text).

### Windows, text and files
- **Window snapping**: gap between windows, gap from the screen edge, pressing the same half again cycles ½ → ⅔ → ⅓,
  custom layouts, close empty virtual desktops automatically.
- **Snippets**: expansion mode, injection delay, a sound on expansion (Wincast has snippets, off by default).
- **Quicklinks**: pass the selected text into a link, link previews, export / import.
- **Clipboard history**: keep for 1 day / week / month / forever, text recognition in copied pictures, apps whose copies
  are never recorded.
- **Screenshots**: search screenshots by the text in them, folders to index, grid column count.
- **Emoji & symbols**: grid size, skin tone, paste or copy as the main action, `:` inline picker.
- **Applications**: extra folders to search for apps, "deep search" 3 levels down, quit apps automatically after you stop
  using them, what an app's hotkey does (open / toggle visibility).
- **File search**: folders to search, ignore patterns (`node_modules`, `*.tmp`, `.gitignore` rules).
- **Calculator**: colour conversion (#hex ↔ rgb), rem/em ↔ px, weather in search.
- **Floating notes** with a zoom setting and checked tasks moving to the bottom; **Focus sessions** (block apps and
  sites, snooze length, reopen closed apps afterwards).
- **Open folders in File Explorer tabs** instead of new windows.

### AI
- **Default model per place**: quick answers, the chat and the writing tools can each use a different model.
- **Models table**: speed, intelligence and context size per model; hide models from the picker; sort by maker.
- **Profile** (things the AI should always know about you) and **memory** ("remember I'm vegetarian"), with Show / Import.
- **Start a new chat after N minutes** away; **auto-archive** chats after N days (pinned ones stay).
- **Tool permissions**: Ask / Auto plus a **list of tools that always run without asking**, per chat overrides.
- **Warnings before deleting** chats, editing messages, deleting saved prompts.
- **Saved AI prompts** ("AI Commands") with a hotkey each, and **agents** (a prompt + tools for a recurring job).
- **Screen awareness commands**: send the element under the mouse, the focused window, an area, the whole screen or the
  selected text to the AI, each with its own hotkey.
- **Automations**: AI prompts that run on a schedule ("catch me up every morning").
- **Browser companion**: an extension so the AI can read and act in the open tab; a **blocked websites** list the AI
  may never read or control.
- **Sign in with a subscription**: Raycast connects Claude and ChatGPT accounts through their CLIs (Wincast has Claude
  Code; Codex CLI would be the ChatGPT equivalent). Ollama host, "install a model" box and a model library link.
- **Background notification** when a long AI task finishes while the window is hidden.

### Advanced and About
- **Export / import settings**, encrypted with a passphrase; scheduled backups.
- **Use the system proxy**; diagnostics that can be turned on when Wincast is slow.
- **About**: a health check ("All checks passed"), Check for updates, the changelog, "What's new" after an update.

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
