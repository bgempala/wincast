#pragma once

#include <string>
#include <vector>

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
};

// The built-in menu only (no configuration involved).
std::vector<Command> BuiltinMenu();
// Built-in menu plus the user's own commands from config.json ("text_commands").
std::vector<Command> Menu();
const Command* FindById(const std::vector<Command>& menu, const std::wstring& id);

// Small models do best with one narrow job and a strict output format.
std::wstring SystemPrompt();
// "TASK: ... TEXT: <<< ... >>>". With no selection the model writes from scratch.
std::wstring TaskMessage(const std::wstring& instruction, const std::wstring& text, bool hasSelection);

// Long text is cut at paragraph / sentence boundaries so every piece fits the model's context.
size_t MaxChunkChars(int numCtx);
std::vector<std::wstring> SplitIntoChunks(const std::wstring& text, size_t maxChars);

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
