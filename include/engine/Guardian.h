#pragma once

// The decision model behind the AI's project work. Every step goes through four layers:
//  1. Hard rules: never, in any mode (registry and security changes, piping a download into a shell, changing files
//     outside the project, permanent deletes...).
//  2. A risk rating: commands are split into their parts (pipes, ;, &&, script blocks, redirections) and each part is
//     rated by what it is: Free (only looks), Low (builds, tests, the AI's own checkpointed edits), Medium (changes files
//     or installs), High (destroys work or reaches outside: rm, git push, reset --hard, publish).
//  3. Taint: after the AI read text the user didn't write, every rating goes up one level.
//  4. An intent check for Medium steps in Balanced mode: the same AI is asked, separately and with no tools, whether the
//     step is what the user asked for and whether it could lose or expose data. A "no" turns the step into a question.
// The mode sets what still asks: Careful (Medium and up), Balanced (High, and Medium the intent check doesn't clear),
// Hands-off (High only).

#include <functional>
#include <string>
#include <vector>

namespace Wincast::Engine::Guardian {

enum class Risk { Free = 0, Low = 1, Medium = 2, High = 3, Forbidden = 4 };
const wchar_t* RiskName(Risk r);   // "free", "low", "medium", "high", "forbidden"

enum class Mode { Careful, Balanced, HandsOff };
Mode ModeFromConfig(const std::wstring& name);   // "careful", "balanced" (default), "hands_off"

struct Rating {
    Risk risk = Risk::Free;
    std::wstring reason;          // for the user: "it deletes files (Remove-Item)"
    bool changesFiles = false;    // checkpoint the repository first
};

// One simple command of a command line
struct Segment {
    std::vector<std::wstring> words;            // unquoted
    bool piped = false;                         // its input is the previous segment's output
    std::vector<std::wstring> redirects;        // files its output is written to (> / >>)
};
std::vector<Segment> Split(const std::wstring& command);

// `projectRoot` decides what "outside the project" means; `cmdShell` true when it runs in cmd.exe (sc is a service tool
// there, Set-Content in PowerShell)
Rating RateCommand(const std::wstring& command, const std::wstring& projectRoot, bool cmdShell = false);

// The AI read text it didn't get from the user: one level up (Forbidden stays, High stays)
Rating Raise(Rating r, bool tainted);

struct IntentAnswer {
    bool answered = false;        // false: no reply, a timeout or something unreadable
    bool aligned = true;
    Risk risk = Risk::Low;
    std::wstring reason;
};
// {"aligned": true, "risk": "low", "reason": "..."} anywhere in the reply (code fences, extra words are fine)
IntentAnswer ParseIntent(const std::string& reply);
// The question for the intent check
std::wstring IntentPrompt(const std::wstring& request, const std::vector<std::wstring>& stepsSoFar, const std::wstring& step,
                          const std::wstring& rating);

// The function that asks the AI (set by the app; the MCP server process has none, and Medium steps then run, guarded
// by the checkpoints). It blocks for at most a few seconds.
using Checker = std::function<IntentAnswer(const std::wstring& prompt)>;
void SetChecker(Checker checker);
bool HasChecker();
IntentAnswer Check(const std::wstring& prompt);

struct Verdict {
    enum class Kind { Run, Ask, Block } kind = Kind::Run;
    std::wstring reason;
};
// `intent` is only called for a Medium step in Balanced mode
Verdict Decide(const Rating& rating, Mode mode, const std::function<IntentAnswer()>& intent);

} // namespace Wincast::Engine::Guardian
