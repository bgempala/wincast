#pragma once

#include <string>
#include <vector>

// Remembered approvals ("ask less", 0.9.4). When the AI asks before a step, the user can answer Allow once, Always allow
// this, or No. "Always allow this" keeps a grant for exactly that action: open a named app, or send a message to one
// person in one chat app. The same action later runs without the question, unless deterministic rules here say this time
// is different (another person, text that isn't the user's own words, outside text read, a link or money in it, much
// longer than before, another window in front, a grant older than 90 days). Grants only relax these low-risk questions:
// deleting, closing windows, many files, settings changes and the leak rule below always ask, and no model is ever asked
// whether something is fine (text the AI read could talk it into anything).
//
// Kept in %APPDATA%\Wincast\ai_grants.json, its own small file, never inside the chats: only the grants (what, when,
// how often), not a log of steps.
//
// Also here: the leak rule for the command sandbox and the web tools. The sandbox fences writes but can read the user's
// files and reach the internet; once a step has read the user's files or private data in a chat, a later step that can
// reach the internet needs the user's OK. No grant ever relaxes it.
namespace Wincast::Engine::Permissions {

// ---- What a grant covers ----
struct Key {
    std::wstring kind;     // "open_app" or "message"; empty: nothing a grant can cover
    std::wstring app;      // open_app: the app's name, lower case ("google chrome"); message: the program ("whatsapp")
    std::wstring target;   // message: the person's name words, lower case and sorted ("asha rao"); open_app: empty
    bool operator==(const Key& o) const { return kind == o.kind && app == o.app && target == o.target; }
};

struct Grant {
    Key key;
    std::wstring title;          // as the user saw it: "Open Google Chrome", "Messages to Asha in WhatsApp"
    long long granted = 0;       // Unix seconds: when "Always allow this" was chosen
    long long lastUsed = 0;      // when it last saved a question (granted, if never)
    int uses = 0;                // questions it saved
    size_t longest = 0;          // the longest text the user approved for it, in characters (sends under the grant don't raise it)
};

// ---- The facts about one question, gathered by code (AiTools::GrantAskFor) ----
struct Ask {
    Key key;
    std::wstring title;          // what "Always allow this" would remember, in words
    std::wstring payload;        // the text the step sends ("" for none)
    bool ownWords = true;        // the payload is the user's own words from their request (not the model's, not outside text)
    bool personNamed = true;     // message: the user's request names the person (not "my sister", which the AI turned into a name)
    bool readOutside = false;    // text the user didn't write was read in this chat (today's rule; never relaxed)
    bool pasted = false;         // keys pasted something in this task: what goes out may not be what Wincast typed
    bool windowMatches = true;   // the window in front belongs to the app the key names
    bool undoable = true;        // false: the step can't be taken back
    bool ruleAllows = false;     // the base rule itself lets it run once it can see more (a message to the user's own chat)
};

constexpr long long kMaxAgeSeconds = 90LL * 24 * 3600;   // a grant this old asks again (and is renewed by the answer)

struct Verdict {
    bool skip = false;           // run without asking
    bool known = false;          // a grant for this key exists (even if it didn't apply this time)
    std::wstring why;            // why it asks again, for the question and the log ("" when skipped)
};

// ---- Pure rules (unit tested) ----
Verdict Decide(const Ask& ask, const std::vector<Grant>& grants, long long now);
// Whether "Always allow this" is worth offering: a grant made now would cover the same step next time
bool Offerable(const Ask& ask, long long now);
// Why `text` looks unlike what the grant was given for, or "": a link, money or a code, a file, or much longer than
// `longestBefore` characters
std::wstring UnusualPayload(const std::wstring& text, size_t longestBefore);
bool HasLink(const std::wstring& text);
bool HasMoneyOrCode(const std::wstring& text);
bool HasFile(const std::wstring& text);
size_t LongLimit(size_t longestBefore);   // how long a text may be under a grant whose longest was `longestBefore`

// "text myself", "message me", "send it to myself", "my saved messages": the user means their own chat
bool AsksForSelf(const std::wstring& request);
// Text the app itself shows (window title, the focused box's name) says the open chat is the user's own: WhatsApp's
// "(You)" / "Message yourself", Telegram's "Saved Messages", Signal's "Note to Self"
bool LooksLikeSelfChat(const std::wstring& appShown);

// Chat apps, where Enter or a Send button sends to the person whose chat is open (program names, lower case)
bool IsChatApp(const std::wstring& exe);
bool IsBrowserApp(const std::wstring& exe);
// Click words that send a message (only these can be remembered, and only in chat apps, keyed by the person)
bool SendsMessage(const wchar_t* seriousWord);
// press_keys that paste (Ctrl+V, Shift+Insert): after one, what a message sends isn't only what Wincast typed
bool Pastes(const std::wstring& keys);

// ---- The leak rule (never relaxed by a grant) ----
// A command that names a place outside its work folder (a drive or network path, the user's profile, "..", the
// clipboard): it reads the user's own files
bool ReachesOutsideWorkFolder(const std::wstring& command);
// The step reads the user's files or private data: read_file, search_in_files, find_files, list_folder, get_clipboard,
// get_selected_text, and run_command when its command reaches outside its folder. (The screen is outside text, not
// counted here; project tools have their own guard.)
bool ReadsPrivateData(const std::wstring& tool, const std::wstring& command);
struct LeakStep {
    std::wstring tool;
    bool readPrivate = false;    // a step in this chat read the user's files or private data
    bool readOutside = false;    // text the user didn't write was read in this chat
    std::wstring command;        // run_command's command
    bool urlKnown = false;       // open_url / read_page: the address came from the user or a result (it can't carry data)
    bool connector = false;      // a connector's tool (another app's server)
    bool inBrowser = false;      // type_text / press_keys in a web browser
    bool enter = false;          // ...with Enter
};
// Why this step needs the user's OK because it could carry private data out of the PC, or ""
std::wstring LeakAskReason(const LeakStep& s);

// ---- The store (%APPDATA%\Wincast\ai_grants.json); any thread ----
std::vector<Grant> All();                        // newest first; grants older than 90 days are dropped
void Allow(const Ask& ask, long long now);       // "Always allow this" (renews an existing grant)
void Used(const Key& key, size_t payloadChars, long long now);   // a grant saved a question
bool Revoke(const Key& key);
int ForgetAll();
long long Now();                                 // Unix seconds
void SetFileForTests(const std::wstring& path);  // empty = the real file

} // namespace Wincast::Engine::Permissions
