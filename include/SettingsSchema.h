#pragma once

#include "Types.h"
#include "utils/JsonUtil.h"
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Wincast::Schema {

// One table for Wincast's simple settings: each is declared once with its config.json key, its label and help text,
// its allowed values and what has to happen when it changes. Loading, saving, the Settings rows, Settings search and
// "Reset this page" all read this table, so a redesign of the Settings window can't lose or mis-wire a setting.
// (Lists, keys and settings with their own editors stay in Config.cpp / SettingsController.cpp.)

enum class Kind { Toggle, Choice, Number };
enum class Apply { Theme, Activation, Hotkeys, Layout, Rendering, Other };

struct Option {
    std::wstring value;   // Choice on a text field: what is saved
    std::wstring label;   // what the user sees
    int number = 0;       // Choice on a number field: what is saved
};

struct Setting {
    std::string key;                 // "dark_theme"
    std::wstring page;               // "appearance": the Settings page that owns it ("Reset this page")
    std::wstring label;
    std::wstring hint;
    Kind kind = Kind::Toggle;
    bool AppConfig::* flag = nullptr;
    std::wstring AppConfig::* text = nullptr;
    int AppConfig::* number = nullptr;
    std::vector<Option> options;                       // fixed choices
    std::function<std::vector<Option>()> moreOptions;  // choices known only at run time (themes, models)
    bool segmented = false;          // drawn as a segmented control (few short choices)
    int min = 0, max = 0, step = 1;  // Number
    std::wstring unit;               // Number: " px"
    Apply apply = Apply::Other;
    bool legacy = false;             // loaded and saved by Config.cpp already (listed here for the UI, search and reset)
};

const std::vector<Setting>& All();
const Setting* Find(std::string_view key);
std::vector<const Setting*> OnPage(const std::wstring& page);

std::vector<Option> OptionsOf(const Setting& s);
int IndexOf(const Setting& s, const AppConfig& c);      // the current choice (-1 when not a choice / unknown)
std::wstring ValueText(const Setting& s, const AppConfig& c);
bool IsOn(const Setting& s, const AppConfig& c);
void Step(const Setting& s, AppConfig& c, int dir);     // toggle flips, choice cycles, number steps (clamped)
void Pick(const Setting& s, AppConfig& c, int index);   // a choice by position
void Reset(const Setting& s, AppConfig& c);             // back to the default
bool IsDefault(const Setting& s, const AppConfig& c);

// config.json (non-legacy settings): reads what is there (bad values fall back), writes all of them
void Load(const Util::JsonValue& root, AppConfig& c);
void Save(const AppConfig& c, Util::JsonValue& root);
void Normalize(AppConfig& c);   // clamp numbers, unknown fixed choices back to the default

// Lists of text kept by key ("index_excludes"): the same load / save for every simple list
struct ListSetting { std::string key; std::vector<std::wstring> AppConfig::* field; size_t maxItems; };
const std::vector<ListSetting>& Lists();

} // namespace Wincast::Schema
