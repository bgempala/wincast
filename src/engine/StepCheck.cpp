#include "engine/StepCheck.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwctype>
#include <initializer_list>
#include <set>

namespace Wincast::Engine::StepCheck {

namespace {

constexpr int kCellDelta = 6;              // a cell "changed" when its grey level moved at least this much
constexpr double kVisibleShare = 0.003;    // a click or key changed something when this share of cells changed (a caret blink is ~0.03%)
// In a text box's own picture a caret takes a larger share (the box is small, its picture as big as the window's): text
// counts as having arrived or gone only when more than this changed
constexpr double kBoxShare = 0.012;

std::wstring Quote(const std::wstring& s, size_t max = 60) {
    std::wstring t = Util::TrimW(s);
    for (auto& c : t) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
    if (t.size() > max) t = t.substr(0, max) + L"…";
    return L"“" + t + L"”";
}

// The last part of a long text (where typed text ends up), as a quote
std::wstring Tail(const std::wstring& s, size_t max = 80) {
    std::wstring t = Util::TrimW(s);
    if (t.size() > max) t = L"…" + t.substr(t.size() - max);
    return Quote(t, max + 2);
}

// Text compared loosely: line breaks and runs of spaces as one space, lower case
std::wstring Loose(const std::wstring& s) {
    std::wstring out;
    bool space = false;
    for (wchar_t c : s) {
        if (c == L'\r' || c == L'\n' || c == L'\t' || c == L' ' || c == 0xA0) { space = !out.empty(); continue; }
        if (space) { out += L' '; space = false; }
        out += c;
    }
    return Util::ToLowerW(out);
}

bool SameFocus(const Focus& a, const Focus& b) { return a.known == b.known && a.type == b.type && a.name == b.name; }

std::wstring Percent(double share) {
    const int p = static_cast<int>(std::lround(share * 100.0));
    return p < 1 ? std::wstring(L"less than 1%") : L"about " + std::to_wstring(std::min(p, 100)) + L"%";
}

// What differs between the two looks, as short phrases; `share` is the changed part of the picture (-1 unknown)
std::vector<std::wstring> Changes(const Observation& before, const Observation& after, double share) {
    std::vector<std::wstring> seen;
    if (after.foreground && after.foreground != before.foreground)
        seen.push_back(L"another window is in front now: " + Quote(after.title));
    else if (after.title != before.title && !after.title.empty())
        seen.push_back(L"the window's title is now " + Quote(after.title));
    if (after.focus.known && !SameFocus(before.focus, after.focus)) seen.push_back(L"the focus moved to " + FocusLabel(after.focus));
    else if (after.focus.known && after.focus.hasValue && before.focus.hasValue && after.focus.value != before.focus.value && !after.focus.password)
        seen.push_back(FocusLabel(after.focus) + L" now reads " + Tail(after.focus.value));
    if (share >= kVisibleShare) seen.push_back(Percent(share) + L" of the window changed");
    return seen;
}

std::wstring Join(const std::vector<std::wstring>& parts) {
    std::wstring out;
    for (size_t i = 0; i < parts.size(); ++i) out += (i == 0 ? L"" : L"; ") + parts[i];
    return out;
}

} // namespace

bool IsGood(Outcome o) { return o == Outcome::Done || o == Outcome::Verified; }

bool HasTyped(const Focus& focus, const std::wstring& typed) {
    if (!focus.known || !focus.hasValue) return false;
    const std::wstring want = Loose(typed);
    return !want.empty() && Loose(focus.value).find(want) != std::wstring::npos;
}

bool LooksChanged(const Observation& before, const Observation& after) {
    if (after.foreground != before.foreground || after.title != before.title) return true;
    if (!SameFocus(before.focus, after.focus) || after.focus.value != before.focus.value) return true;
    if (ChangedShare(before.thumb, after.thumb) >= kVisibleShare) return true;
    return ChangedShare(before.box, after.box) >= kBoxShare;
}

std::vector<uint8_t> Thumb(const uint8_t* bgra, int width, int height) {
    if (!bgra || width <= 0 || height <= 0) return {};
    std::vector<uint32_t> sum(static_cast<size_t>(kThumbW) * kThumbH, 0), count(sum.size(), 0);
    for (int y = 0; y < height; ++y) {
        const int cy = std::min(kThumbH - 1, y * kThumbH / height);
        const uint8_t* row = bgra + static_cast<size_t>(y) * width * 4;
        for (int x = 0; x < width; ++x) {
            const int cx = std::min(kThumbW - 1, x * kThumbW / width);
            const uint8_t* p = row + static_cast<size_t>(x) * 4;
            const size_t k = static_cast<size_t>(cy) * kThumbW + cx;
            sum[k] += (p[0] * 29u + p[1] * 150u + p[2] * 77u) >> 8;   // BGR -> grey
            ++count[k];
        }
    }
    std::vector<uint8_t> out(sum.size(), 0);
    for (size_t k = 0; k < out.size(); ++k) out[k] = count[k] ? static_cast<uint8_t>(sum[k] / count[k]) : 0;
    return out;
}

double ChangedShare(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.empty() || a.size() != b.size()) return -1.0;
    size_t changed = 0;
    for (size_t k = 0; k < a.size(); ++k)
        if (std::abs(static_cast<int>(a[k]) - static_cast<int>(b[k])) >= kCellDelta) ++changed;
    return static_cast<double>(changed) / static_cast<double>(a.size());
}

std::wstring FocusLabel(const Focus& focus) {
    if (!focus.known) return L"(unknown)";
    const std::wstring type = focus.type.empty() ? std::wstring(L"control") : focus.type;
    if (Util::TrimW(focus.name).empty()) return L"an unnamed " + type;
    return type + L" " + Quote(focus.name, 50);
}

std::wstring CantType(const Focus& focus) {
    if (!focus.known || focus.editable) return {};
    static const std::set<std::wstring> noText = { L"Button", L"Link", L"List item", L"Menu item", L"Tab", L"Checkbox", L"Radio",
                                                   L"Tree item", L"Item", L"Image", L"Text", L"Header", L"Slider", L"Hyperlink" };
    if (!noText.count(focus.type)) return {};
    return L"the keyboard focus is on " + FocusLabel(focus) + L", which doesn't take text";
}

bool IsEnterKey(const std::wstring& keys) {
    std::wstring k = Util::ToLowerW(Util::TrimW(keys));
    const size_t plus = k.rfind(L'+');
    if (plus != std::wstring::npos) k = Util::TrimW(k.substr(plus + 1));
    return k == L"enter" || k == L"return" || k == L"{enter}";
}

Effect AfterClick(const Observation& before, const Observation& after) {
    const double share = ChangedShare(before.thumb, after.thumb);
    const auto seen = Changes(before, after, share);
    Effect e;
    if (!seen.empty()) {
        e.outcome = Outcome::Verified;
        e.forModel = L"What changed: " + Join(seen) + L".";
        return e;
    }
    if (share < 0 && !after.focus.known) {
        e.outcome = Outcome::Unconfirmed;
        e.note = L"couldn't tell what changed";
        e.forModel = L"Wincast couldn't tell whether anything changed (the window couldn't be captured). Look at the screen before going on.";
        return e;
    }
    e.outcome = Outcome::NoChange;
    e.note = L"nothing changed";
    e.forModel = L"Nothing visible changed, so the click most likely missed or did nothing. Don't repeat it: look again (look_at_screen numbers "
                 L"the controls; inspect_app lists them) and pick another control, or tell the user what you can't do.";
    return e;
}

Effect AfterTyping(const Observation& before, const Observation& after, const std::wstring& typed) {
    Effect e;
    const Focus& f = after.focus;
    if (f.known && f.password) {
        e.outcome = Outcome::Unconfirmed;
        e.note = L"hidden text box";
        e.forModel = L"Typed into " + FocusLabel(f) + L"; it hides its text, so this can't be confirmed.";
        return e;
    }
    if (f.known && f.hasValue) {
        const std::wstring want = Loose(typed), have = Loose(f.value);
        if (!want.empty() && have.find(want) != std::wstring::npos) {
            e.outcome = Outcome::Verified;
            e.forModel = L"The text is in " + FocusLabel(f) + L" now (it reads " + Tail(f.value) + L").";
            return e;
        }
        if (before.focus.hasValue && SameFocus(before.focus, f) && before.focus.value == f.value) {
            e.outcome = Outcome::NoChange;
            e.note = L"the text didn't arrive";
            e.forModel = L"Nothing arrived: " + FocusLabel(f) + L" didn't change. Click into the right text box first (click_control by its "
                         L"number, or click_text), then type again.";
            return e;
        }
        e.outcome = Outcome::Unconfirmed;
        e.note = L"not confirmed";
        e.forModel = FocusLabel(f) + L" changed but doesn't show the typed text as sent (it reads " + Tail(f.value) +
                     L"). Look at the screen before going on.";
        return e;
    }
    // The app hides its text, but the box shows it: its picture changing as the text went in confirms it arrived (the
    // words themselves can't be read back)
    const double boxShare = SameFocus(before.focus, f) ? ChangedShare(before.box, after.box) : -1.0;
    if (boxShare >= kBoxShare) {
        e.outcome = Outcome::Verified;
        e.note = L"the box shows it";
        e.forModel = L"The text went into " + FocusLabel(f) + L": the box changed as it was typed (the app doesn't show its text to Wincast, "
                     L"so the exact words can't be read back).";
        return e;
    }
    const double share = ChangedShare(before.thumb, after.thumb);
    if (share == 0.0 && SameFocus(before.focus, f) && before.title == after.title && boxShare < kBoxShare) {
        e.outcome = Outcome::NoChange;
        e.note = L"nothing changed";
        e.forModel = L"Nothing on screen changed and the app doesn't show its text to Wincast: the text most likely went nowhere. Click into "
                     L"the text box first, then type again.";
        return e;
    }
    e.outcome = Outcome::Unconfirmed;
    e.note = L"not confirmed";
    e.forModel = L"Typed" + (f.known ? L" with the focus on " + FocusLabel(f) : std::wstring()) +
                 L", but the app doesn't show its text to Wincast, so it isn't confirmed. Look at the screen if it matters.";
    return e;
}

Effect AfterKeys(const Observation& before, const Observation& after, const std::wstring& keys, const std::vector<uint8_t>& emptyBox) {
    Effect e;
    const double share = ChangedShare(before.thumb, after.thumb);
    // Enter in a box that hides its text: compare the box with how it looked before the typing
    if (IsEnterKey(keys) && !before.focus.hasValue && SameFocus(before.focus, after.focus) && after.foreground == before.foreground) {
        const double typedVsEmpty = ChangedShare(before.box, emptyBox);
        const double afterVsEmpty = ChangedShare(after.box, emptyBox);
        const double afterVsTyped = ChangedShare(after.box, before.box);
        if (typedVsEmpty >= kBoxShare && afterVsEmpty >= 0.0 && afterVsEmpty < kBoxShare) {
            e.outcome = Outcome::Verified;
            e.note = L"the box is empty again";
            e.forModel = L"After Enter, " + FocusLabel(after.focus) + L" looks as it did before the typing: the text was most likely sent "
                         L"(the app doesn't show its text to Wincast, so this is from the box's picture).";
            return e;
        }
        if (typedVsEmpty >= kBoxShare && afterVsTyped >= 0.0 && afterVsTyped < kBoxShare && share < kVisibleShare * 4) {
            e.outcome = Outcome::NoChange;
            e.note = L"not sent";
            e.forModel = L"Nothing happened after Enter: " + FocusLabel(after.focus) + L" still shows the typed text, so it was not sent. "
                         L"Look at the screen (look_at_screen) for the app's Send button.";
            return e;
        }
    }
    if (IsEnterKey(keys) && before.focus.known && !before.focus.editable && CantType(before.focus).size()) {
        // Enter on a button or link presses it: say so, it is not "sending"
        const auto seen = Changes(before, after, share);
        e.outcome = seen.empty() ? Outcome::NoChange : Outcome::Verified;
        if (seen.empty()) e.note = L"nothing changed";
        e.forModel = L"Enter went to " + FocusLabel(before.focus) + L" (it presses that control; it doesn't send text). " +
                     (seen.empty() ? std::wstring(L"Nothing visible changed.") : L"What changed: " + Join(seen) + L".");
        return e;
    }
    if (IsEnterKey(keys) && before.focus.hasValue && !Util::TrimW(before.focus.value).empty()) {
        const Focus& f = after.focus;
        if (f.hasValue && SameFocus(before.focus, f) && Util::TrimW(f.value).empty()) {
            e.outcome = Outcome::Verified;
            e.forModel = L"After Enter, " + FocusLabel(f) + L" is empty again: its text was most likely sent or submitted.";
            return e;
        }
        if (f.hasValue && SameFocus(before.focus, f) && f.value == before.focus.value && share < kVisibleShare) {
            e.outcome = Outcome::NoChange;
            e.note = L"not sent";
            e.forModel = L"Nothing happened after Enter: the text is still in " + FocusLabel(f) + L", so it was not sent.";
            return e;
        }
    }
    const auto seen = Changes(before, after, share);
    if (!seen.empty()) {
        e.outcome = Outcome::Verified;
        e.forModel = L"What changed: " + Join(seen) + L".";
        return e;
    }
    if (share < 0 && !after.focus.known) {
        e.outcome = Outcome::Unconfirmed;
        e.note = L"couldn't tell what changed";
        e.forModel = L"Wincast couldn't tell whether anything changed. Look at the screen before going on.";
        return e;
    }
    e.outcome = Outcome::NoChange;
    e.note = L"nothing changed";
    e.forModel = L"Nothing visible changed after these keys.";
    return e;
}

// ---- The task ledger ----

std::vector<size_t> Unresolved(const std::vector<Step>& steps) {
    std::vector<size_t> out;
    size_t last = steps.size();
    for (size_t i = steps.size(); i-- > 0;) if (steps[i].acts) { last = i; break; }
    for (size_t i = 0; i < steps.size(); ++i) {
        const Step& s = steps[i];
        if (!s.acts || IsGood(s.outcome)) continue;
        bool flag = false;
        if (i == last) {
            flag = true;
        } else if (s.outcome == Outcome::Declined) {
            flag = true;   // unless the same step ran later
            for (size_t j = i + 1; j < steps.size(); ++j)
                if (steps[j].tool == s.tool && steps[j].args == s.args && IsGood(steps[j].outcome)) { flag = false; break; }
        } else if (s.tool == L"type_text") {
            flag = true;   // only later typing that arrived makes it good (a key press after it proves nothing)
            for (size_t j = i + 1; j < steps.size(); ++j)
                if (steps[j].tool == L"type_text" && steps[j].outcome == Outcome::Verified) { flag = false; break; }
        } else {
            flag = true;   // a miss or a failure that a later acting step made good is forgotten
            for (size_t j = i + 1; j < steps.size(); ++j)
                if (steps[j].acts && IsGood(steps[j].outcome)) { flag = false; break; }
        }
        if (flag) out.push_back(i);
    }
    return out;
}

bool AdmitsTrouble(const std::wstring& answer) {
    static const wchar_t* words[] = { L"couldn't", L"could not", L"couldn’t", L"didn't", L"didn’t", L"did not", L"wasn't", L"wasn’t",
                                      L"was not", L"not sure", L"not confirmed", L"unconfirmed", L"can't confirm", L"can’t confirm",
                                      L"cannot confirm", L"unable", L"failed", L"please check", L"nothing changed", L"not sent",
                                      L"declined", L"isn't confirmed", L"may not have", L"might not have", L"no luck" };
    const std::wstring a = Util::ToLowerW(answer);
    for (const wchar_t* w : words) if (a.find(w) != std::wstring::npos) return true;
    return false;
}

std::wstring FactLine(const Step& step) {
    std::wstring what = Util::TrimW(step.display);
    if (!what.empty() && (what[0] == L'✓' || what[0] == L'✕' || what[0] == L'⚠')) what = Util::TrimW(what.substr(1));
    switch (step.outcome) {
        case Outcome::NoChange: return L"⚠ Nothing changed after: " + what;
        case Outcome::Unconfirmed: return L"⚠ Not confirmed: " + what;
        case Outcome::Declined: return L"⚠ Not done (you said no): " + what;
        case Outcome::Failed: return L"⚠ Didn't work: " + what;
        default: return L"⚠ " + what;
    }
}

namespace {

bool HasWord(const std::wstring& lower, const std::wstring& word) {
    for (size_t p = lower.find(word); p != std::wstring::npos; p = lower.find(word, p + 1)) {
        const size_t end = p + word.size();
        if ((p == 0 || !iswalnum(lower[p - 1])) && (end >= lower.size() || !iswalnum(lower[end]))) return true;
    }
    return false;
}

bool AnyWord(const std::wstring& lower, std::initializer_list<const wchar_t*> words) {
    for (const wchar_t* w : words) if (HasWord(lower, w)) return true;
    return false;
}

// The step may have sent something: Enter after typing, typing that ended with Enter, a click on Send / Post / Submit, or
// a connector tool that sends. An unconfirmed one counts (whether it worked is Unresolved's question); a miss doesn't.
bool Tried(Outcome o) { return o == Outcome::Done || o == Outcome::Verified || o == Outcome::Unconfirmed; }

bool SentSomething(const Step& s) {
    if (!Tried(s.outcome)) return false;
    const std::wstring args = Util::ToLowerW(Util::ToWide(s.args));
    const std::wstring shown = Util::ToLowerW(s.display);
    if (s.tool == L"press_keys") return AnyWord(args, { L"enter", L"return" });
    // its chat line says whether Enter really went after the text ("Typed “hi” and pressed Enter"; not when the text went nowhere)
    if (s.tool == L"type_text") return shown.find(L"and pressed enter") != std::wstring::npos || shown.rfind(L"pressed enter", 0) == 0;
    if (s.tool == L"click_control" || s.tool == L"click_text" || s.tool == L"click_at")
        return AnyWord(shown, { L"send", L"post", L"submit", L"reply", L"share", L"publish", L"tweet" });
    const std::wstring tool = Util::ToLowerW(s.tool);
    return s.acts && (tool.find(L"send") != std::wstring::npos || tool.find(L"post") != std::wstring::npos ||
                      tool.find(L"reply") != std::wstring::npos || tool.find(L"message") != std::wstring::npos);
}

// The step started something playing: a click or Enter after a page or app was opened, a watch / track link, media keys
bool StartedPlaying(const Step& s) {
    if (!Tried(s.outcome)) return false;
    const std::wstring args = Util::ToLowerW(Util::ToWide(s.args));
    if (s.tool == L"media_control") return args.find(L"play") != std::wstring::npos;
    if (s.tool == L"open_url") return args.find(L"watch?v=") != std::wstring::npos || args.find(L"youtu.be/") != std::wstring::npos ||
                                      args.find(L"spotify:track") != std::wstring::npos || args.find(L"/track/") != std::wstring::npos;
    if (s.tool == L"click_control" || s.tool == L"click_text" || s.tool == L"click_at") return true;
    if (s.tool == L"press_keys") return AnyWord(args, { L"enter", L"return", L"space", L"k" });
    return false;
}

} // namespace

std::wstring UnbackedClaim(const std::wstring& answer, const std::vector<Step>& steps) {
    const std::wstring a = Util::ToLowerW(answer);
    if (a.empty() || AdmitsTrouble(answer)) return {};
    bool acted = false;
    for (const auto& s : steps) acted = acted || s.acts;
    if (!acted) return {};
    // "Sent", "I've messaged him", "Posted": something must have sent it
    if (AnyWord(a, { L"sent", L"messaged", L"posted", L"submitted", L"replied", L"delivered", L"emailed", L"texted", L"shared" })) {
        bool typed = false, sent = false;
        for (const auto& s : steps) {
            if (s.tool == L"type_text" && s.outcome != Outcome::Failed && s.outcome != Outcome::Declined) typed = true;
            if (SentSomething(s)) sent = true;
        }
        if (!sent) return typed ? L"Not sent: the text was typed, but no step pressed Enter or a Send button after it"
                                : L"Not sent: no step typed or sent a message";
    }
    // "Playing ...", "Now playing", "Started the video": something must have started it, not just a search
    if (AnyWord(a, { L"playing", L"played", L"started the video", L"started playing", L"is now playing" })) {
        bool started = false;
        for (const auto& s : steps) started = started || StartedPlaying(s);
        if (!started) return L"Not playing: the steps opened a page or a search, but none started anything";
    }
    return {};
}

std::wstring SelfCheckNote(const std::vector<Step>& steps, const std::vector<size_t>& unresolved, const std::wstring& claimGap) {
    std::wstring list;
    for (size_t i : unresolved) {
        if (i >= steps.size()) continue;
        std::wstring line = FactLine(steps[i]);
        if (!line.empty() && line[0] == L'⚠') line = Util::TrimW(line.substr(1));
        list += L"\n- " + line;
    }
    if (!claimGap.empty()) list += L"\n- Your answer claims something no step did. " + claimGap + L".";
    return L"(Wincast's check before your answer reaches the user. These steps did not work or could not be confirmed:" + list +
           L"\nYour answer must match these results. If it says or suggests that they worked (sent, typed, clicked, played, done), write it "
           L"again saying plainly what happened and what the user may need to do. You may take one more step to check or fix it, or "
           L"answer. Don't mention this check.)";
}

std::wstring HonestAnswer(const std::vector<Step>& steps, const std::vector<size_t>& unresolved, const std::wstring& claimGap, bool stopped) {
    const std::wstring lead = stopped ? L"Stopped. " : L"";
    if (!claimGap.empty()) {
        if (claimGap.find(L"was typed") != std::wstring::npos)
            return lead + L"It wasn't sent: the text was typed, but nothing pressed Enter or Send after it. It may still be waiting in "
                          L"the message box - check it, then send it yourself or ask me again.";
        if (claimGap.rfind(L"Not sent", 0) == 0) return lead + L"Nothing was sent: no step typed or sent the message. Ask me again.";
        return lead + claimGap + L". Check the app, or ask me again.";
    }
    // The open step that matters most: a declined one, else the last one
    const Step* key = nullptr;
    for (size_t i : unresolved) if (i < steps.size() && steps[i].outcome == Outcome::Declined) { key = &steps[i]; break; }
    if (!key && !unresolved.empty() && unresolved.back() < steps.size()) key = &steps[unresolved.back()];
    if (!key) return stopped ? std::wstring(L"(stopped)") : std::wstring();
    switch (key->outcome) {
        case Outcome::Declined: return lead + L"Not done: you said no to a step it needed. The steps it took are listed below.";
        case Outcome::NoChange: return lead + L"That didn't work: the last step changed nothing on screen. Check the app before relying on it.";
        case Outcome::Failed: return lead + L"That didn't work: a step failed. The steps are listed below.";
        default:
            if (key->tool == L"type_text")
                return lead + L"I can't confirm that worked: the app doesn't show its text to Wincast, so the typing (and anything after it) "
                              L"isn't confirmed. Check the app before relying on it.";
            return lead + L"I can't confirm that worked: the app didn't show the result to Wincast. Check it before relying on it.";
    }
}

} // namespace Wincast::Engine::StepCheck
