#include "engine/PadMacros.h"
#include "engine/Actions.h"
#include "utils/JsonUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>

namespace Wincast::Engine::Pad::Macros {

namespace {

const wchar_t* KindId(Step::Kind k) {
    switch (k) {
        case Step::Kind::Text: return L"text";
        case Step::Kind::Action: return L"action";
        case Step::Kind::Wait: return L"wait";
        default: return L"keys";
    }
}

std::wstring PrettyChord(const std::wstring& chord) {
    // "ctrl+shift+s" -> "Ctrl+Shift+S"
    std::wstring out;
    bool start = true;
    for (wchar_t c : chord) {
        out += start ? static_cast<wchar_t>(towupper(c)) : c;
        start = c == L'+';
    }
    return out;
}

} // namespace

std::vector<Macro> Parse(const std::string& json) {
    std::vector<Macro> out;
    auto parsed = Util::JsonValue::parse(json);
    if (!parsed || !parsed->is_array()) return out;
    for (size_t i = 0; i < parsed->size() && out.size() < 100; ++i) {
        const auto& m = (*parsed)[i];
        if (!m.is_object() || !m.contains("id") || !m["id"].is_string()) continue;
        Macro macro;
        macro.id = Util::ToWide(m["id"].as_string());
        if (macro.id.empty() || macro.id.size() > 16) continue;
        if (m.contains("name") && m["name"].is_string()) macro.name = Util::ToWide(m["name"].as_string()).substr(0, 60);
        if (macro.name.empty()) macro.name = L"Macro";
        if (m.contains("steps") && m["steps"].is_array()) {
            const auto& steps = m["steps"];
            for (size_t s = 0; s < steps.size() && macro.steps.size() < kMaxSteps; ++s) {
                const auto& st = steps[s];
                if (!st.is_object()) continue;
                Step step;
                if (st.contains("keys") && st["keys"].is_string()) { step.kind = Step::Kind::Keys; step.value = Util::ToWide(st["keys"].as_string()); }
                else if (st.contains("text") && st["text"].is_string()) { step.kind = Step::Kind::Text; step.value = Util::ToWide(st["text"].as_string()).substr(0, kMaxText); }
                else if (st.contains("action") && st["action"].is_string()) { step.kind = Step::Kind::Action; step.value = Util::ToWide(st["action"].as_string()); }
                else if (st.contains("wait") && st["wait"].is_number()) { step.kind = Step::Kind::Wait; step.ms = std::clamp(st["wait"].as_int(0), 0, kMaxWaitMs); }
                else continue;
                macro.steps.push_back(std::move(step));
            }
        }
        out.push_back(std::move(macro));
    }
    return out;
}

std::string Serialize(const std::vector<Macro>& macros) {
    Util::JsonValue::ArrayType arr;
    for (const auto& m : macros) {
        Util::JsonValue::ObjectType o;
        o["id"] = Util::ToUtf8(m.id);
        o["name"] = Util::ToUtf8(m.name);
        Util::JsonValue::ArrayType steps;
        for (const auto& s : m.steps) {
            Util::JsonValue::ObjectType so;
            if (s.kind == Step::Kind::Wait) so["wait"] = s.ms;
            else so[Util::ToUtf8(KindId(s.kind))] = Util::ToUtf8(s.value);
            steps.emplace_back(so);
        }
        o["steps"] = steps;
        arr.emplace_back(o);
    }
    return Util::JsonValue(arr).serialize(false);
}

std::wstring StepText(const Step& step) {
    switch (step.kind) {
        case Step::Kind::Keys: return L"Keys " + PrettyChord(step.value);
        case Step::Kind::Text: return L"Type “" + (step.value.size() > 40 ? step.value.substr(0, 40) + L"…" : step.value) + L"”";
        case Step::Kind::Wait: {
            wchar_t buf[32];
            swprintf_s(buf, L"Wait %.1f s", step.ms / 1000.0);
            return buf;
        }
        default: return Actions::Title(step.value);
    }
}

std::wstring Summary(const Macro& macro) {
    if (macro.steps.empty()) return L"No steps yet";
    std::wstring out = std::to_wstring(macro.steps.size()) + (macro.steps.size() == 1 ? L" step: " : L" steps: ");
    for (size_t i = 0; i < macro.steps.size() && i < 3; ++i) {
        if (i) out += L", ";
        out += StepText(macro.steps[i]);
    }
    if (macro.steps.size() > 3) out += L"…";
    return out;
}

bool Validate(const Macro& macro, std::wstring& why) {
    if (macro.steps.empty()) { why = L"The macro has no steps."; return false; }
    if (macro.steps.size() > kMaxSteps) { why = L"A macro can have at most " + std::to_wstring(kMaxSteps) + L" steps."; return false; }
    for (const auto& s : macro.steps) {
        switch (s.kind) {
            case Step::Kind::Keys:
                if (Actions::ParseChord(s.value).empty()) { why = L"“" + s.value + L"” isn't a key combination."; return false; }
                if (Actions::IsDestructive(L"keys:" + s.value)) { why = PrettyChord(s.value) + L" can close or delete things, so a button never sends it."; return false; }
                break;
            case Step::Kind::Text:
                if (s.value.empty() || s.value.size() > kMaxText) { why = L"Typed text must be 1 to " + std::to_wstring(kMaxText) + L" characters."; return false; }
                break;
            case Step::Kind::Action:
                if (s.value.rfind(L"macro:", 0) == 0) { why = L"A macro can't run another macro."; return false; }
                if (s.value.rfind(L"keys:", 0) != 0 && !Actions::Find(s.value)) { why = L"Unknown action “" + s.value + L"”."; return false; }
                if (Actions::IsDestructive(s.value)) { why = L"That action can close or delete things."; return false; }
                break;
            case Step::Kind::Wait:
                if (s.ms < 0 || s.ms > kMaxWaitMs) { why = L"A pause can be at most 5 seconds."; return false; }
                break;
        }
    }
    return true;
}

std::wstring NewId(const std::vector<Macro>& macros) {
    for (int i = 1; i < 1000; ++i) {
        const std::wstring id = L"m" + std::to_wstring(i);
        if (!Find(macros, id)) return id;
    }
    return L"m0";
}

const Macro* Find(const std::vector<Macro>& macros, const std::wstring& id) {
    for (const auto& m : macros) if (m.id == id) return &m;
    return nullptr;
}

void Run(const Macro& macro, const Runner& runner) {
    for (const auto& s : macro.steps) {
        if (runner.cancelled && runner.cancelled()) return;
        switch (s.kind) {
            case Step::Kind::Keys:
                if (!Actions::ParseChord(s.value).empty() && !Actions::IsDestructive(L"keys:" + s.value) && runner.keys) runner.keys(s.value);
                break;
            case Step::Kind::Text:
                if (!s.value.empty() && runner.type) runner.type(s.value.substr(0, kMaxText));
                break;
            case Step::Kind::Action:
                if (s.value.rfind(L"macro:", 0) != 0 && !Actions::IsDestructive(s.value) && runner.action) runner.action(s.value);
                break;
            case Step::Kind::Wait: {
                // sleep in small slices so a cancel (control handed back, controller gone) is quick
                int left = std::clamp(s.ms, 0, kMaxWaitMs);
                while (left > 0) {
                    if (runner.cancelled && runner.cancelled()) return;
                    const int slice = std::min(left, 50);
                    Sleep(static_cast<DWORD>(slice));
                    left -= slice;
                }
                break;
            }
        }
        Sleep(15);   // let the app in front take each step in before the next
    }
}

} // namespace Wincast::Engine::Pad::Macros
