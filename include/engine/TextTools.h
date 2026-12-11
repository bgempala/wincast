#pragma once

#include <string>
#include <vector>

namespace Wincast::Engine { struct ChatMessage; }

namespace Wincast::Engine::TextTools {

// One entry of the Writing Tools menu (the Notepad-style list: Rewrite, Summarize, Change tone ▸ ...).
struct Command {
    std::wstring id;              // "rewrite", "tone:friendly", "custom:Reply politely"
    std::wstring title;
    std::wstring hint;
    std::wstring glyph;
    std::wstring instruction;     // what the model must do with the text
    std::vector<Command> children;  // non-empty: opens a submenu instead of running
    bool summarize = false;       // long text is summarised part by part, then the parts are summarised again
    bool answer = false;          // the reply is about the text (Explain), not a new version of it: never pasted over it
};

// The built-in menu only (no configuration involved).
std::vector<Command> BuiltinMenu();
// Built-in menu plus the user's own commands from config.json ("text_commands").
std::vector<Command> Menu();
const Command* FindById(const std::vector<Command>& menu, const std::wstring& id);

// Text too long for one reply of the main AI is worked on part by part, one narrow TASK per part: small models do best
// with one job and a strict output format (only the resulting text back, or a short answer for Explain).
std::wstring SystemPrompt();
// "TASK: ... TEXT: <<< ... >>>". With no selection the model writes from scratch.
std::wstring TaskMessage(const std::wstring& instruction, const std::wstring& text, bool hasSelection);

// Long text is cut at paragraph / sentence boundaries so every piece fits the model's context, and comes back within
// its reply limit (`replyTokens`, 0 = none but the context).
size_t MaxChunkChars(int numCtx, int replyTokens = 0);
std::vector<std::wstring> SplitIntoChunks(const std::wstring& text, size_t maxChars);

// ---- The writing chat: the main AI, with the text attached ----
// One AI: in a Writing tools or Screen text chat the main AI (tools, Personal, the whole chat) answers every message. It
// answers a change with a version to paste between <version> tags, a question in words, and does what is asked with
// its tools. Added to its instructions. `whole`: the latest text fits one reply; when it doesn't, it never writes a
// version (it may have only part of the text) and points to the part-by-part "Change all of it".
std::wstring WritingAddendum(bool hasText, bool whole);
// The version a reply carries between <version> and </version> (to the end when the closing tag never came: `closed`
// says which). False when there is none, or it is empty.
bool ExtractVersion(const std::wstring& reply, std::wstring& version, bool* closed = nullptr);
// A reply as it is shown while it streams: the tags taken out, also one still arriving at the end ("<vers")
std::wstring HideVersionTags(const std::wstring& text);
// A version as the model reads it in later turns: in the same tags it was asked to write
std::wstring VersionForModel(const std::wstring& version);
// The longest text (characters) the main AI is given whole: the room the model profile gives, less its instructions and
// tools, half of the rest left for a version as long, and no longer than its reply limit. Longer text is worked on part
// by part.
size_t WholeTextChars(int roomTokens, int replyTokens);
// Follow-ups Wincast handles itself, without the model: 1 = "undo" / "go back" (the previous version), 2 = "original" /
// "start over" (the text the session started from), 0 = anything else
int LocalStep(const std::wstring& followUp);
// The pasteable versions of a session, oldest first (replies that aren't answers or errors)
std::vector<std::wstring> Versions(const std::vector<ChatMessage>& messages);

// Removes the chatter models add around the result ("Here is the rewritten text:", wrapping quotes / fences).
std::wstring CleanOutput(const std::wstring& raw, const std::wstring& original);

// Word-level changes between two texts. kind: 0 unchanged, 1 added, 2 removed. Empty when the texts are
// too long to compare cheaply.
struct DiffSpan {
    int kind = 0;
    std::wstring text;
};
std::vector<DiffSpan> DiffWords(const std::wstring& before, const std::wstring& after);

// ---- Files ("Summarize with Wincast" in the Explorer menu) ----

// Plain-text kinds Wincast can read: .txt .md .csv .json .xml .html .log .srt, source code...
bool IsReadableTextFile(const std::wstring& path);
// Reads up to `maxChars` characters (UTF-8, UTF-16 with BOM, or the ANSI code page). False with a
// reason for binary files and unreadable paths. `truncated` says the file was longer.
bool ReadTextFile(const std::wstring& path, size_t maxChars, std::wstring& text, bool& truncated, std::wstring& error);

int WordCount(const std::wstring& text);
// First `maxChars` characters on one line, with an ellipsis when cut.
std::wstring Preview(const std::wstring& text, size_t maxChars);

} // namespace Wincast::Engine::TextTools
