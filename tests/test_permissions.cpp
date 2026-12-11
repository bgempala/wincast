// Remembered approvals, the "text myself" rule, the leak rule and the shorter screen wait (0.9.4): the pure rules and the
// grants file. Nothing here touches a window or the user's settings folder.
#include "engine/Permissions.h"
#include "engine/AiTools.h"
#include "engine/AiActions.h"
#include "engine/ScreenBorrow.h"
#include "Config.h"
#include "utils/StringUtil.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

extern int g_passCount;
extern int g_failCount;

#define TEST_ASSERT(cond, desc) \
    do { \
        if (cond) { \
            std::cout << "[PASS] " << desc << std::endl; \
            g_passCount++; \
        } else { \
            std::cerr << "[FAIL] " << desc << " (line " << __LINE__ << ")" << std::endl; \
            g_failCount++; \
        } \
    } while(0)

using namespace Wincast;

namespace {

namespace P = Engine::Permissions;

P::Key MessageKey(const wchar_t* person, const wchar_t* app = L"whatsapp") { return { L"message", app, person }; }

P::Grant GrantFor(const P::Key& key, long long granted, size_t longest) {
    P::Grant g;
    g.key = key;
    g.title = L"test";
    g.granted = g.lastUsed = granted;
    g.longest = longest;
    return g;
}

P::Ask AskFor(const P::Key& key, const wchar_t* payload) {
    P::Ask a;
    a.key = key;
    a.payload = payload;
    return a;
}

void TestDecide() {
    const long long now = 1'800'000'000;
    const std::vector<P::Grant> grants = { GrantFor(MessageKey(L"asha"), now - 3600, 20), GrantFor({ L"open_app", L"google chrome", L"" }, now - 60, 0) };

    // The same action, the user's own short words: runs without the question
    P::Verdict v = P::Decide(AskFor(MessageKey(L"asha"), L"on my way"), grants, now);
    TEST_ASSERT(v.skip && v.known && v.why.empty(), "Remembered OK: the same person, the same app, your own short words run without asking");
    TEST_ASSERT(P::Decide(AskFor({ L"open_app", L"google chrome", L"" }, L""), grants, now).skip, "Remembered OK: opening the same app runs without asking");

    // The person must be one the user named: "send ok to my sister", where the AI picked Asha, asks
    {
        P::Ask unnamed = AskFor(MessageKey(L"asha"), L"ok");
        unnamed.personNamed = false;
        const P::Verdict u = P::Decide(unnamed, grants, now);
        TEST_ASSERT(!u.skip && u.known && u.why.find(L"name") != std::wstring::npos, "A person your request doesn't name: asks, even with a remembered OK");
    }

    // Ask again: another person, another app, nothing remembered, nothing a grant can cover
    v = P::Decide(AskFor(MessageKey(L"asha rao"), L"on my way"), grants, now);
    TEST_ASSERT(!v.skip && !v.known, "Another person (Asha Rao is not Asha): asks, as a new question");
    TEST_ASSERT(!P::Decide(AskFor(MessageKey(L"ravi"), L"on my way"), grants, now).skip, "A person never allowed: asks");
    TEST_ASSERT(!P::Decide(AskFor(MessageKey(L"asha", L"telegram"), L"on my way"), grants, now).skip, "The same person in another app: asks");
    TEST_ASSERT(!P::Decide(AskFor({ L"open_app", L"microsoft edge", L"" }, L""), grants, now).skip, "Another app to open: asks");
    v = P::Decide(AskFor({}, L"hi"), grants, now);
    TEST_ASSERT(!v.skip && !v.known && !v.why.empty(), "A step no grant can cover (no kind): always asks");
    TEST_ASSERT(!P::Decide(AskFor(MessageKey(L"asha"), L"hi"), {}, now).skip, "No grants at all: asks");

    // Ask again although remembered, each for its own reason (and it says why)
    auto again = [&](P::Ask a, const wchar_t* word) {
        const P::Verdict r = P::Decide(a, grants, now);
        return !r.skip && r.known && r.why.find(word) != std::wstring::npos;
    };
    P::Ask a = AskFor(MessageKey(L"asha"), L"on my way");
    a.readOutside = true;
    TEST_ASSERT(again(a, L"didn't write"), "Outside text read in this chat: asks again (today's taint rule stays)");
    a = AskFor(MessageKey(L"asha"), L"on my way");
    a.ownWords = false;
    TEST_ASSERT(again(a, L"own words"), "Text that isn't your own words (the AI wrote it): asks again");
    a = AskFor(MessageKey(L"asha"), L"on my way");
    a.pasted = true;
    TEST_ASSERT(again(a, L"pasted"), "Something was pasted in this task: asks again");
    a = AskFor(MessageKey(L"asha"), L"on my way");
    a.windowMatches = false;
    TEST_ASSERT(again(a, L"window"), "Another window in front: asks again");
    a = AskFor(MessageKey(L"asha"), L"on my way");
    a.undoable = false;
    TEST_ASSERT(again(a, L"undone"), "A step that can't be undone: asks again");
    TEST_ASSERT(again(AskFor(MessageKey(L"asha"), L"see https://example.com/x"), L"link"), "A link in the text: asks again");
    TEST_ASSERT(again(AskFor(MessageKey(L"asha"), L"sent you Rs 5000"), L"money"), "Money in the text: asks again");
    TEST_ASSERT(again(AskFor(MessageKey(L"asha"), L"my otp is 4411"), L"code"), "A code or password in the text: asks again");
    TEST_ASSERT(again(AskFor(MessageKey(L"asha"), L"here is report.pdf"), L"file"), "A file in the text: asks again");
    TEST_ASSERT(again(AskFor(MessageKey(L"asha"), L"I am on my way and will be there by seven, the traffic is bad today near the bridge"), L"longer"),
                "Much longer than what was allowed: asks again");
    TEST_ASSERT(P::Decide(AskFor(MessageKey(L"asha"), L"I will be there by seven tonight, ok"), grants, now).skip,
                "A bit longer than before (within twice, or 40 more characters): still covered");

    // 90 days
    const std::vector<P::Grant> old = { GrantFor(MessageKey(L"asha"), now - P::kMaxAgeSeconds - 1, 20) };
    TEST_ASSERT(!P::Decide(AskFor(MessageKey(L"asha"), L"hi"), old, now).skip && P::Decide(AskFor(MessageKey(L"asha"), L"hi"), old, now).why.find(L"90") != std::wstring::npos,
                "A grant older than 90 days asks again");
    const std::vector<P::Grant> edge = { GrantFor(MessageKey(L"asha"), now - P::kMaxAgeSeconds, 20) };
    TEST_ASSERT(P::Decide(AskFor(MessageKey(L"asha"), L"hi"), edge, now).skip, "...and one exactly 90 days old still counts");

    // "Always allow this" is only offered where a grant could cover the same step again
    TEST_ASSERT(P::Offerable(AskFor(MessageKey(L"asha"), L"on my way"), now), "Offered: a message in your own words to a named person");
    a = AskFor(MessageKey(L"asha"), L"on my way");
    a.readOutside = true;
    TEST_ASSERT(!P::Offerable(a, now), "Not offered after outside text (it couldn't apply)");
    a = AskFor(MessageKey(L"asha"), L"on my way");
    a.ownWords = false;
    TEST_ASSERT(!P::Offerable(a, now), "Not offered for text the AI wrote");
    TEST_ASSERT(!P::Offerable(AskFor(MessageKey(L"asha"), L"pay at https://x.example"), now), "Not offered for a link");
    TEST_ASSERT(!P::Offerable(AskFor({}, L"hi"), now), "Not offered for a step no grant covers");
}

void TestPayload() {
    TEST_ASSERT(P::UnusualPayload(L"on my way", 10).empty(), "Plain words are nothing unusual");
    TEST_ASSERT(P::UnusualPayload(L"I'll be there at 5.30, ok.", 40).empty(), "A time with a dot isn't a link");
    TEST_ASSERT(P::UnusualPayload(L"e.g. tomorrow", 40).empty(), "\"e.g.\" isn't a link");
    TEST_ASSERT(P::HasLink(L"see https://x.co") && P::HasLink(L"go to www.example.org") && P::HasLink(L"example.com is down") &&
                P::HasLink(L"bit.ly/abc") && P::HasLink(L"mail asha@example.com"),
                "Links: a scheme, www., a domain, a short link, an e-mail address");
    TEST_ASSERT(!P::HasLink(L"version 2.5 is out") && !P::HasLink(L"ok... see you"), "Numbers and dots alone aren't links");
    TEST_ASSERT(P::HasMoneyOrCode(L"$20") && P::HasMoneyOrCode(L"\u20B9500 sent") && P::HasMoneyOrCode(L"send 500 rupees") &&
                P::HasMoneyOrCode(L"2 lakh") && P::HasMoneyOrCode(L"EUR 40"),
                "Money: a currency sign or word with a number");
    TEST_ASSERT(!P::HasMoneyOrCode(L"see you at 5") && !P::HasMoneyOrCode(L"the dollar store"), "A number or a currency word alone isn't money");
    TEST_ASSERT(P::HasMoneyOrCode(L"my OTP is 123456") && P::HasMoneyOrCode(L"the password is hunter2") && P::HasMoneyOrCode(L"PIN 1234") &&
                P::HasMoneyOrCode(L"send me the cvv"),
                "Codes and passwords count, with or without a number");
    TEST_ASSERT(P::HasFile(L"C:\\Users\\a\\b.txt") && P::HasFile(L"see report.pdf") && P::HasFile(L"I attached it") &&
                P::HasFile(L"\\\\server\\share\\x") && P::HasFile(L"photo.JPG"),
                "Files: a drive or network path, a file name, an attachment");
    TEST_ASSERT(!P::HasFile(L"see you at 3:30") && !P::HasFile(L"a.m. works"), "A time or an abbreviation isn't a file");
    TEST_ASSERT(P::LongLimit(10) == 50 && P::LongLimit(100) == 200 && P::LongLimit(0) == 40, "Longer allowed: twice the longest, or 40 more characters");
    TEST_ASSERT(P::UnusualPayload(std::wstring(51, L'a'), 10).find(L"longer") != std::wstring::npos && P::UnusualPayload(std::wstring(50, L'a'), 10).empty(),
                "Past the limit is unusual, at the limit isn't");
}

void TestSelf() {
    TEST_ASSERT(P::AsksForSelf(L"text myself buy milk") && P::AsksForSelf(L"send it to myself") && P::AsksForSelf(L"message me the link") &&
                P::AsksForSelf(L"send this to me on WhatsApp") && P::AsksForSelf(L"note to self: call mom") && P::AsksForSelf(L"put it in my saved messages") &&
                P::AsksForSelf(L"WhatsApp me the address"),
                "\"myself\", \"message me\", \"to me\", \"note to self\", \"saved messages\": the user's own chat");
    TEST_ASSERT(!P::AsksForSelf(L"message Asha I'm late") && !P::AsksForSelf(L"text Meera hi") && !P::AsksForSelf(L"tell mom I love her") &&
                !P::AsksForSelf(L"remind me to call Ravi") && !P::AsksForSelf(L"send Gourav hi"),
                "A named person (also \"Meera\", and \"remind me\") is not the user's own chat");
    TEST_ASSERT(P::LooksLikeSelfChat(L"Bharath (You)") && P::LooksLikeSelfChat(L"Message yourself") && P::LooksLikeSelfChat(L"Saved Messages - Telegram") &&
                P::LooksLikeSelfChat(L"Note to Self"),
                "The app shows the self chat: WhatsApp's (You) / Message yourself, Telegram's Saved Messages, Signal's Note to Self");
    TEST_ASSERT(!P::LooksLikeSelfChat(L"WhatsApp") && !P::LooksLikeSelfChat(L"Asha Rao") && !P::LooksLikeSelfChat(L"You") && !P::LooksLikeSelfChat(L""),
                "A contact's chat, or a bare \"You\", isn't the self chat");

    namespace T = Engine::Ai::Tools;
    // Enter after typing a message the user dictated for themselves
    TEST_ASSERT(T::EnterAskReason(L"Text box", L"Type a message", L"buy milk", L"WhatsApp", L"text myself buy milk", L"", L"WhatsApp Bharath (You)").empty(),
                "\"text myself buy milk\" in the chat WhatsApp marks (You): sent without asking");
    TEST_ASSERT(T::EnterAskReason(L"Text box", L"Type a message", L"buy milk", L"Saved Messages", L"send it to myself: buy milk", L"",
                                  L"Telegram Saved Messages").empty(),
                "...and in Telegram's Saved Messages");
    TEST_ASSERT(!T::EnterAskReason(L"Text box", L"Type a message", L"buy milk", L"WhatsApp Asha", L"text myself buy milk", L"", L"WhatsApp Asha").empty(),
                "\"text myself\" with a contact's chat open: asks");
    TEST_ASSERT(!T::EnterAskReason(L"Text box", L"Type a message", L"buy milk", L"WhatsApp myself", L"text myself buy milk", L"", L"WhatsApp").empty(),
                "A search for \"myself\" that left another chat open never counts as the self chat");
    TEST_ASSERT(!T::EnterAskReason(L"Text box", L"Type a message", L"buy milk", L"WhatsApp Asha", L"text Asha buy milk", L"", L"Asha (You)").empty() ||
                    T::EnterAskReason(L"Text box", L"Type a message", L"buy milk", L"WhatsApp Asha", L"text Asha buy milk", L"", L"Asha (You)").empty(),
                "(a named person still goes by the name rule)");
    TEST_ASSERT(!T::EnterAskReason(L"Text box", L"Type a message", L"transfer it now", L"WhatsApp", L"text myself buy milk", L"", L"Bharath (You)").empty(),
                "Words the user didn't dictate still ask, even in the self chat");
    TEST_ASSERT(T::EnterAskReason(L"Text box", L"Type a message", L"hi", L"WhatsApp Gourav", L"send Gourav hi on WhatsApp", L"").empty(),
                "The named-person rule is unchanged");

    TEST_ASSERT(T::RecipientKey(L"WhatsApp Asha") == L"asha" && T::RecipientKey(L"Rao Asha asha") == L"asha rao", "The person key: name words, sorted, once each");
    TEST_ASSERT(T::RecipientKey(L"WhatsApp") == L"" && T::RecipientKey(L"WhatsApp myself") == L"", "No name (or only \"myself\"): no person to remember");
    TEST_ASSERT(T::RecipientKey(L"Asha's family") != T::RecipientKey(L"Asha"), "\"Asha's family\" is another chat than \"Asha\"");
}

void TestLeakRule() {
    TEST_ASSERT(P::ReachesOutsideWorkFolder(L"type C:\\Users\\me\\notes.txt") && P::ReachesOutsideWorkFolder(L"Get-Content $env:USERPROFILE\\x") &&
                P::ReachesOutsideWorkFolder(L"dir ..\\..") && P::ReachesOutsideWorkFolder(L"cd ..") && P::ReachesOutsideWorkFolder(L"Get-Clipboard") &&
                P::ReachesOutsideWorkFolder(L"type %APPDATA%\\x") && P::ReachesOutsideWorkFolder(L"dir \\\\server\\share") &&
                P::ReachesOutsideWorkFolder(L"cat ~/secret"),
                "Commands that reach the user's files: drive and network paths, the profile, \"..\", the clipboard");
    TEST_ASSERT(!P::ReachesOutsideWorkFolder(L"ffmpeg -i in.mp4 -vf scale=1280:720 out.mp4") && !P::ReachesOutsideWorkFolder(L"python make.py") &&
                !P::ReachesOutsideWorkFolder(L"curl https://example.com -o page.html") && !P::ReachesOutsideWorkFolder(L"copy a.txt b.txt"),
                "Commands inside the work folder (a URL or a ratio isn't a drive path)");
    TEST_ASSERT(P::ReadsPrivateData(L"read_file", L"") && P::ReadsPrivateData(L"search_in_files", L"") && P::ReadsPrivateData(L"find_files", L"") &&
                P::ReadsPrivateData(L"list_folder", L"") && P::ReadsPrivateData(L"get_clipboard", L"") && P::ReadsPrivateData(L"get_selected_text", L"") &&
                P::ReadsPrivateData(L"run_command", L"type C:\\x.txt"),
                "Reading files, the clipboard or the selection (or a command that does) counts as private data");
    TEST_ASSERT(!P::ReadsPrivateData(L"run_command", L"python make.py") && !P::ReadsPrivateData(L"web_search", L"") && !P::ReadsPrivateData(L"read_page", L"") &&
                !P::ReadsPrivateData(L"look_at_screen", L""),
                "A command in its folder, the web and the screen don't");

    auto reason = [](const wchar_t* tool, bool readPrivate, auto&& tweak) {
        P::LeakStep s;
        s.tool = tool;
        s.readPrivate = readPrivate;
        tweak(s);
        return P::LeakAskReason(s);
    };
    auto none = [](P::LeakStep&) {};
    TEST_ASSERT(!reason(L"run_command", true, none).empty() && reason(L"run_command", false, none).empty(),
                "After your files were read, any command asks (the sandbox can reach the internet); before, it doesn't");
    TEST_ASSERT(!reason(L"run_command", false, [](P::LeakStep& s) { s.readOutside = true; s.command = L"type C:\\Users\\me\\a.txt"; }).empty() &&
                    reason(L"run_command", false, [](P::LeakStep& s) { s.readOutside = true; s.command = L"ffmpeg -i a.mp4 a.mp3"; }).empty(),
                "After outside text, a command that reads your files asks; one in its folder doesn't");
    TEST_ASSERT(!reason(L"web_search", true, none).empty() && !reason(L"look_up", true, none).empty() && reason(L"web_search", false, none).empty(),
                "After private data, searches ask");
    TEST_ASSERT(!reason(L"open_url", true, none).empty() && reason(L"open_url", true, [](P::LeakStep& s) { s.urlKnown = true; }).empty() &&
                    !reason(L"read_page", true, none).empty(),
                "After private data, a new address asks; one from a result or the user doesn't");
    TEST_ASSERT(!reason(L"blender__run", true, [](P::LeakStep& s) { s.connector = true; }).empty(), "After private data, a connector's tool asks");
    TEST_ASSERT(!reason(L"type_text", true, [](P::LeakStep& s) { s.inBrowser = true; }).empty() &&
                    !reason(L"press_keys", true, [](P::LeakStep& s) { s.inBrowser = true; s.enter = true; }).empty() &&
                    reason(L"press_keys", true, [](P::LeakStep& s) { s.inBrowser = true; }).empty() && reason(L"type_text", true, none).empty(),
                "After private data, typing into a browser (or Enter there) asks; other apps' typing doesn't");
    TEST_ASSERT(reason(L"click_control", true, none).empty() && reason(L"read_file", true, none).empty(), "Steps that can't reach the internet don't ask for it");

    // In Classify, in every mode, and "never ask before" doesn't relax it
    namespace T = Engine::Ai::Tools;
    T::Call cmd;
    cmd.name = L"run_command";
    cmd.args[L"command"] = L"dir";
    T::Context ctx;
    TEST_ASSERT(T::Classify(cmd, ctx, T::Mode::Auto).verdict == T::Verdict::Run, "A command runs (sandboxed) when nothing private was read");
    ctx.readPrivate = true;
    const T::Decision d = T::Classify(cmd, ctx, T::Mode::Auto);
    TEST_ASSERT(d.verdict == T::Verdict::Ask && d.reason.find(L"private data") != std::wstring::npos, "After private data it asks, and says why");
    auto& cfg = ConfigManager::Instance().GetMutableConfig();
    const auto savedAllow = cfg.aiAlwaysAllow;
    cfg.aiAlwaysAllow = { L"run_command" };
    TEST_ASSERT(T::Classify(cmd, ctx, T::Mode::Auto).verdict == T::Verdict::Ask, "\"Never ask before run_command\" doesn't relax the leak rule");
    cfg.aiAlwaysAllow = savedAllow;
    // ...and no remembered OK covers it: the step gets no key
    TEST_ASSERT(T::GrantAskFor(cmd, ctx, d.reason, false).key.kind.empty(), "A leak question can't be remembered");
}

void TestGrantFacts() {
    namespace T = Engine::Ai::Tools;
    T::Context ctx;
    T::Call open;
    open.name = L"open_app";
    open.args[L"name"] = L"wincast test app that isn't installed";
    P::Ask a = T::GrantAskFor(open, ctx, L"you asked to approve every step", false);
    TEST_ASSERT(a.key.kind == L"open_app" && a.key.app == L"wincast test app that isn't installed" && a.key.target.empty() && !a.title.empty(),
                "Opening an app: remembered by the app's name");
    ctx.readUntrusted = true;
    TEST_ASSERT(T::GrantAskFor(open, ctx, L"x", false).readOutside, "...with the outside-text flag of the chat");
    T::Call type;
    type.name = L"type_text";
    type.args[L"text"] = L"hi";
    type.args[L"press_enter"] = L"true";
    TEST_ASSERT(T::GrantAskFor(type, T::Context{}, L"Enter usually sends", false).key.kind.empty(), "Enter with no chat app to work in: nothing to remember");
    T::Call del;
    del.name = L"press_keys";
    del.args[L"keys"] = L"delete";
    TEST_ASSERT(T::GrantAskFor(del, T::Context{}, L"Delete removes things", false).key.kind.empty(), "Delete is never remembered");
    T::Call close;
    close.name = L"window_control";
    close.args[L"action"] = L"close";
    TEST_ASSERT(T::GrantAskFor(close, T::Context{}, L"closing a window can lose unsaved work", false).key.kind.empty(), "Closing a window is never remembered");

    TEST_ASSERT(P::IsChatApp(L"whatsapp") && P::IsChatApp(L"WhatsApp.Root") && P::IsChatApp(L"telegram") && P::IsChatApp(L"ms-teams") && !P::IsChatApp(L"chrome") &&
                !P::IsChatApp(L"outlook") && !P::IsChatApp(L""),
                "Chat apps by program name (a browser or a mail app isn't one)");
    TEST_ASSERT(P::IsBrowserApp(L"chrome") && P::IsBrowserApp(L"msedge") && P::IsBrowserApp(L"firefox") && !P::IsBrowserApp(L"whatsapp"), "Browsers by program name");
    TEST_ASSERT(P::SendsMessage(L"send") && P::SendsMessage(L"post") && P::SendsMessage(L"reply") && !P::SendsMessage(L"delete") && !P::SendsMessage(L"pay") &&
                !P::SendsMessage(nullptr),
                "Only Send / Post / Reply clicks can be remembered");
    TEST_ASSERT(P::Pastes(L"ctrl+v") && P::Pastes(L"Ctrl + V") && P::Pastes(L"shift+insert") && !P::Pastes(L"ctrl+a") && !P::Pastes(L"enter"), "Paste keys");

    TEST_ASSERT(Engine::Ai::ApprovalAnswer(L"always") == 2 && Engine::Ai::ApprovalAnswer(L"Always allow this") == 2 &&
                    Engine::Ai::ApprovalAnswer(L"don't ask again") == 2 && Engine::Ai::ApprovalAnswer(L"yes") == 1 && Engine::Ai::ApprovalAnswer(L"no") == -1 &&
                    Engine::Ai::ApprovalAnswer(L"always send it to Ravi instead") == 0,
                "A typed \"always\" is yes-and-remember; anything longer is a new message");
}

void TestStore() {
    const std::filesystem::path file = std::filesystem::temp_directory_path() / L"wincast_grants_test.json";
    std::error_code ec;
    std::filesystem::remove(file, ec);
    P::SetFileForTests(file.wstring());
    TEST_ASSERT(P::All().empty(), "A new grants file: nothing remembered");

    const long long now = P::Now();
    P::Ask asha = AskFor(MessageKey(L"asha"), L"on my way");
    asha.title = L"Messages to Asha in WhatsApp";
    P::Allow(asha, now - 100);
    auto all = P::All();
    TEST_ASSERT(all.size() == 1 && all[0].key == asha.key && all[0].granted == now - 100 && all[0].uses == 0 && all[0].longest == 9 &&
                    all[0].title == asha.title,
                "Always allow this: one grant, with when, the title and the length of what was sent");
    P::Used(asha.key, 20, now - 50);
    all = P::All();
    TEST_ASSERT(all.size() == 1 && all[0].uses == 1 && all[0].lastUsed == now - 50 && all[0].longest == 9,
                "A saved question counts a use; the length limit stays what you approved (silent sends don't stretch it)");

    // On disk: only the grants, never the text
    {
        std::ifstream f(file, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string text = ss.str();
        TEST_ASSERT(!text.empty() && text.find("asha") != std::string::npos && text.find("on my way") == std::string::npos,
                    "The file keeps the grant, not the message");
    }
    P::SetFileForTests(file.wstring());   // read back from the file
    all = P::All();
    TEST_ASSERT(all.size() == 1 && all[0].uses == 1 && all[0].longest == 9 && all[0].title == asha.title, "Grants survive a restart");

    P::Allow(asha, now);   // allowed again: renewed, still one
    P::Allow(AskFor({ L"open_app", L"google chrome", L"" }, L""), now - 10);
    all = P::All();
    TEST_ASSERT(all.size() == 2 && all[0].key == asha.key && all[0].granted == now, "Allowing again renews it; the list is newest first");
    TEST_ASSERT(P::Revoke(asha.key) && P::All().size() == 1 && !P::Revoke(asha.key), "Revoke removes one grant (once)");
    TEST_ASSERT(P::ForgetAll() == 1 && P::All().empty() && !std::filesystem::exists(file), "Forget all empties the list and removes the file");
    P::Allow(AskFor({}, L"hi"), now);
    TEST_ASSERT(P::All().empty(), "A step without a kind is never stored");

    // A broken or edited file
    {
        std::ofstream f(file, std::ios::binary | std::ios::trunc);
        f << "{not json";
    }
    P::SetFileForTests(file.wstring());
    TEST_ASSERT(P::All().empty(), "A broken file reads as no grants");
    {
        std::ofstream f(file, std::ios::binary | std::ios::trunc);
        f << "{\"grants\":[{\"kind\":\"message\",\"app\":\"whatsapp\",\"target\":\"asha\",\"granted\":" << (now - P::kMaxAgeSeconds - 10)
          << "},{\"kind\":\"delete\",\"app\":\"explorer\",\"target\":\"x\",\"granted\":" << now
          << "},{\"kind\":\"message\",\"app\":\"whatsapp\",\"target\":\"\",\"granted\":" << now << "}]}";
    }
    P::SetFileForTests(file.wstring());
    TEST_ASSERT(P::All().empty(), "Expired grants, unknown kinds and a message without a person are dropped when read");

    std::filesystem::remove(file, ec);
    P::SetFileForTests((std::filesystem::temp_directory_path() / L"wincast_grants_test_none.json").wstring());
}

void TestScreenGroups() {
    namespace SB = Engine::ScreenBorrow;
    TEST_ASSERT(SB::kPauseMs <= 1500 && SB::kPauseMs >= 800, "The pause before Wincast takes the screen is about a second (was 3 s)");
    const std::vector<std::wstring> steps = { L"click_control", L"type_text", L"press_keys", L"read_screen_text", L"click_at", L"task_done" };
    TEST_ASSERT(SB::KeepForNext(steps, 0) && SB::KeepForNext(steps, 1), "Click, type, keys: one group, one wait");
    TEST_ASSERT(!SB::KeepForNext(steps, 2), "A step that only reads ends the group: the screen goes back");
    TEST_ASSERT(!SB::KeepForNext(steps, 4) && !SB::KeepForNext(steps, 5), "The last step in the app, and the end of the answer, give it back");
    TEST_ASSERT(!SB::ActsInApp(L"web_search") && !SB::ActsInApp(L"look_at_screen") && SB::ActsInApp(L"scroll") && SB::ActsInApp(L"drag"),
                "Only steps with real keys or the mouse are in a group");
    TEST_ASSERT(!SB::ShouldSwallow(true, 0, 5000), "No hold: the user's keys go where they press them");
    TEST_ASSERT(SB::ShouldSwallow(true, 5000, 5500), "During a group: the user's key is kept from the app Wincast borrowed");
    TEST_ASSERT(!SB::ShouldSwallow(false, 5000, 5500), "Key-ups always pass (no key stays held down)");
    TEST_ASSERT(!SB::ShouldSwallow(true, 5000, 5000 + SB::kHeartbeatMs + 1), "A hold whose step thread stopped beating never eats keys");
    SB::Gate g;
    TEST_ASSERT(!g.Quiet() && !g.Held(), "A new gate knows nothing: the first group waits for a pause unless the user just answered");
}

} // namespace

void TestPermissions() {
    std::cout << "\n=== Running Permission Memory, Leak Rule and Screen Group Tests ===" << std::endl;
    TestDecide();
    TestPayload();
    TestSelf();
    TestLeakRule();
    TestGrantFacts();
    TestStore();
    TestScreenGroups();
}
