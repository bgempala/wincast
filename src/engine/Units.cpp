#include "engine/Units.h"
#include "utils/StringUtil.h"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <vector>

namespace Wincast::Engine::Units {

namespace {

enum class Cat { Length, Mass, Volume, Area, Speed, Data, Duration, Temperature, Energy };

const wchar_t* CatName(Cat c) {
    switch (c) {
        case Cat::Length: return L"Length";
        case Cat::Mass: return L"Weight";
        case Cat::Volume: return L"Volume";
        case Cat::Area: return L"Area";
        case Cat::Speed: return L"Speed";
        case Cat::Data: return L"Data";
        case Cat::Duration: return L"Time";
        case Cat::Temperature: return L"Temperature";
        case Cat::Energy: return L"Energy";
    }
    return L"";
}

// base = value * factor + offset (offset only for temperatures, whose base is kelvin)
struct Unit {
    Cat cat;
    const wchar_t* symbol;
    const wchar_t* plural;      // nullptr = same as symbol
    double factor;
    double offset;
    int binaryExp;              // decimal byte units: 1 KB = 1024^exp bytes the way Windows counts; -1 = not one
    std::vector<const wchar_t*> names;   // lower case, as typed
};

const std::vector<Unit>& Table() {
    static const std::vector<Unit> units = {
        // Length (metre)
        { Cat::Length, L"mm", nullptr, 0.001, 0, -1, { L"mm", L"millimeter", L"millimeters", L"millimetre", L"millimetres" } },
        { Cat::Length, L"cm", nullptr, 0.01, 0, -1, { L"cm", L"centimeter", L"centimeters", L"centimetre", L"centimetres" } },
        { Cat::Length, L"m", nullptr, 1, 0, -1, { L"m", L"meter", L"meters", L"metre", L"metres" } },
        { Cat::Length, L"km", nullptr, 1000, 0, -1, { L"km", L"kms", L"kilometer", L"kilometers", L"kilometre", L"kilometres" } },
        { Cat::Length, L"in", nullptr, 0.0254, 0, -1, { L"in", L"inch", L"inches", L"\"", L"''" } },
        { Cat::Length, L"ft", nullptr, 0.3048, 0, -1, { L"ft", L"foot", L"feet", L"'" } },
        { Cat::Length, L"yd", nullptr, 0.9144, 0, -1, { L"yd", L"yds", L"yard", L"yards" } },
        { Cat::Length, L"mi", nullptr, 1609.344, 0, -1, { L"mi", L"mile", L"miles" } },
        { Cat::Length, L"nmi", nullptr, 1852, 0, -1, { L"nmi", L"nautical mile", L"nautical miles" } },
        // Weight (kilogram)
        { Cat::Mass, L"mg", nullptr, 1e-6, 0, -1, { L"mg", L"milligram", L"milligrams" } },
        { Cat::Mass, L"g", nullptr, 0.001, 0, -1, { L"g", L"gm", L"gram", L"grams", L"gramme", L"grammes" } },
        { Cat::Mass, L"kg", nullptr, 1, 0, -1, { L"kg", L"kgs", L"kilo", L"kilos", L"kilogram", L"kilograms" } },
        { Cat::Mass, L"t", nullptr, 1000, 0, -1, { L"t", L"tonne", L"tonnes", L"metric ton", L"metric tons" } },
        { Cat::Mass, L"oz", nullptr, 0.028349523125, 0, -1, { L"oz", L"ounce", L"ounces" } },
        { Cat::Mass, L"lb", nullptr, 0.45359237, 0, -1, { L"lb", L"lbs", L"pound", L"pounds" } },
        { Cat::Mass, L"st", nullptr, 6.35029318, 0, -1, { L"st", L"stone", L"stones" } },
        // Volume (litre)
        { Cat::Volume, L"ml", nullptr, 0.001, 0, -1, { L"ml", L"milliliter", L"milliliters", L"millilitre", L"millilitres" } },
        { Cat::Volume, L"cl", nullptr, 0.01, 0, -1, { L"cl", L"centiliter", L"centiliters", L"centilitre", L"centilitres" } },
        { Cat::Volume, L"dl", nullptr, 0.1, 0, -1, { L"dl", L"deciliter", L"deciliters", L"decilitre", L"decilitres" } },
        { Cat::Volume, L"L", nullptr, 1, 0, -1, { L"l", L"ltr", L"liter", L"liters", L"litre", L"litres" } },
        { Cat::Volume, L"m³", nullptr, 1000, 0, -1, { L"m3", L"m³", L"cubic meter", L"cubic meters", L"cubic metre", L"cubic metres" } },
        { Cat::Volume, L"tsp", nullptr, 0.00492892159375, 0, -1, { L"tsp", L"teaspoon", L"teaspoons" } },
        { Cat::Volume, L"tbsp", nullptr, 0.01478676478125, 0, -1, { L"tbsp", L"tablespoon", L"tablespoons" } },
        { Cat::Volume, L"fl oz", nullptr, 0.0295735295625, 0, -1, { L"fl oz", L"floz", L"fluid ounce", L"fluid ounces" } },
        { Cat::Volume, L"cup", L"cups", 0.2365882365, 0, -1, { L"cup", L"cups" } },
        { Cat::Volume, L"pt", nullptr, 0.473176473, 0, -1, { L"pt", L"pint", L"pints" } },
        { Cat::Volume, L"qt", nullptr, 0.946352946, 0, -1, { L"qt", L"quart", L"quarts" } },
        { Cat::Volume, L"gal", nullptr, 3.785411784, 0, -1, { L"gal", L"gallon", L"gallons", L"us gallon", L"us gallons" } },
        { Cat::Volume, L"UK gal", nullptr, 4.54609, 0, -1, { L"uk gal", L"uk gallon", L"uk gallons", L"imperial gallon", L"imperial gallons" } },
        // Area (square metre)
        { Cat::Area, L"m²", nullptr, 1, 0, -1, { L"m2", L"m²", L"sqm", L"sq m", L"square meter", L"square meters", L"square metre", L"square metres" } },
        { Cat::Area, L"km²", nullptr, 1e6, 0, -1, { L"km2", L"km²", L"sq km", L"square kilometer", L"square kilometers", L"square kilometre", L"square kilometres" } },
        { Cat::Area, L"ft²", nullptr, 0.09290304, 0, -1, { L"ft2", L"ft²", L"sqft", L"sq ft", L"square foot", L"square feet" } },
        { Cat::Area, L"yd²", nullptr, 0.83612736, 0, -1, { L"yd2", L"yd²", L"sq yd", L"square yard", L"square yards" } },
        { Cat::Area, L"mi²", nullptr, 2589988.110336, 0, -1, { L"mi2", L"mi²", L"sq mi", L"square mile", L"square miles" } },
        { Cat::Area, L"acre", L"acres", 4046.8564224, 0, -1, { L"acre", L"acres" } },
        { Cat::Area, L"ha", nullptr, 10000, 0, -1, { L"ha", L"hectare", L"hectares" } },
        // Speed (metre per second)
        { Cat::Speed, L"m/s", nullptr, 1, 0, -1, { L"m/s", L"mps", L"meters per second", L"metres per second" } },
        { Cat::Speed, L"km/h", nullptr, 1.0 / 3.6, 0, -1, { L"km/h", L"kmh", L"kph", L"kmph", L"kilometers per hour", L"kilometres per hour" } },
        { Cat::Speed, L"mph", nullptr, 0.44704, 0, -1, { L"mph", L"miles per hour" } },
        { Cat::Speed, L"kn", nullptr, 1852.0 / 3600.0, 0, -1, { L"kn", L"kt", L"knot", L"knots" } },
        { Cat::Speed, L"ft/s", nullptr, 0.3048, 0, -1, { L"ft/s", L"fps", L"feet per second" } },
        // Data (byte). KB, MB... are decimal (as drives are sold); KiB, MiB... binary
        { Cat::Data, L"bit", L"bits", 0.125, 0, -1, { L"bit", L"bits" } },
        { Cat::Data, L"bytes", nullptr, 1, 0, 0, { L"b", L"byte", L"bytes" } },
        { Cat::Data, L"KB", nullptr, 1e3, 0, 1, { L"kb", L"kilobyte", L"kilobytes" } },
        { Cat::Data, L"MB", nullptr, 1e6, 0, 2, { L"mb", L"megabyte", L"megabytes" } },
        { Cat::Data, L"GB", nullptr, 1e9, 0, 3, { L"gb", L"gigabyte", L"gigabytes", L"gig", L"gigs" } },
        { Cat::Data, L"TB", nullptr, 1e12, 0, 4, { L"tb", L"terabyte", L"terabytes" } },
        { Cat::Data, L"PB", nullptr, 1e15, 0, 5, { L"pb", L"petabyte", L"petabytes" } },
        { Cat::Data, L"KiB", nullptr, 1024.0, 0, -1, { L"kib", L"kibibyte", L"kibibytes" } },
        { Cat::Data, L"MiB", nullptr, 1048576.0, 0, -1, { L"mib", L"mebibyte", L"mebibytes" } },
        { Cat::Data, L"GiB", nullptr, 1073741824.0, 0, -1, { L"gib", L"gibibyte", L"gibibytes" } },
        { Cat::Data, L"TiB", nullptr, 1099511627776.0, 0, -1, { L"tib", L"tebibyte", L"tebibytes" } },
        { Cat::Data, L"kbit", nullptr, 125, 0, -1, { L"kbit", L"kbits", L"kilobit", L"kilobits" } },
        { Cat::Data, L"Mbit", nullptr, 125000, 0, -1, { L"mbit", L"mbits", L"megabit", L"megabits" } },
        { Cat::Data, L"Gbit", nullptr, 125000000, 0, -1, { L"gbit", L"gbits", L"gigabit", L"gigabits" } },
        // Time (second)
        { Cat::Duration, L"ms", nullptr, 0.001, 0, -1, { L"ms", L"millisecond", L"milliseconds" } },
        { Cat::Duration, L"s", nullptr, 1, 0, -1, { L"s", L"sec", L"secs", L"second", L"seconds" } },
        { Cat::Duration, L"min", nullptr, 60, 0, -1, { L"min", L"mins", L"minute", L"minutes" } },
        { Cat::Duration, L"h", nullptr, 3600, 0, -1, { L"h", L"hr", L"hrs", L"hour", L"hours" } },
        { Cat::Duration, L"day", L"days", 86400, 0, -1, { L"day", L"days" } },
        { Cat::Duration, L"week", L"weeks", 604800, 0, -1, { L"week", L"weeks", L"wk", L"wks" } },
        { Cat::Duration, L"year", L"years", 31557600, 0, -1, { L"year", L"years", L"yr", L"yrs" } },   // 365.25 days
        // Temperature (kelvin)
        { Cat::Temperature, L"°C", nullptr, 1, 273.15, -1, { L"°c", L"c", L"celsius", L"centigrade", L"deg c", L"degc", L"degrees c", L"degree c", L"degrees celsius", L"° c" } },
        { Cat::Temperature, L"°F", nullptr, 5.0 / 9.0, 273.15 - 32.0 * 5.0 / 9.0, -1, { L"°f", L"f", L"fahrenheit", L"deg f", L"degf", L"degrees f", L"degree f", L"degrees fahrenheit", L"° f" } },
        { Cat::Temperature, L"K", nullptr, 1, 0, -1, { L"k", L"kelvin", L"kelvins" } },
        // Energy (joule)
        { Cat::Energy, L"J", nullptr, 1, 0, -1, { L"j", L"joule", L"joules" } },
        { Cat::Energy, L"kJ", nullptr, 1000, 0, -1, { L"kj", L"kilojoule", L"kilojoules" } },
        { Cat::Energy, L"cal", nullptr, 4.184, 0, -1, { L"cal", L"calorie", L"calories" } },
        { Cat::Energy, L"kcal", nullptr, 4184, 0, -1, { L"kcal", L"kilocalorie", L"kilocalories" } },
        { Cat::Energy, L"Wh", nullptr, 3600, 0, -1, { L"wh", L"watt hour", L"watt hours" } },
        { Cat::Energy, L"kWh", nullptr, 3.6e6, 0, -1, { L"kwh", L"kilowatt hour", L"kilowatt hours" } },
    };
    return units;
}

struct Name { std::wstring text; size_t unit; };

// Every name, longest first, so "km/h" wins over "km" and "min" over "mi"
const std::vector<Name>& Names() {
    static const std::vector<Name> names = [] {
        std::vector<Name> v;
        const auto& t = Table();
        for (size_t i = 0; i < t.size(); ++i)
            for (const wchar_t* n : t[i].names) v.push_back({ n, i });
        std::stable_sort(v.begin(), v.end(), [](const Name& a, const Name& b) { return a.text.size() > b.text.size(); });
        return v;
    }();
    return names;
}

std::optional<size_t> UnitNamed(const std::wstring& text) {
    for (const auto& n : Names()) if (n.text == text) return n.unit;
    return std::nullopt;
}

// The unit `text` starts with (followed by its end, a space or a sign), and how many characters it took
std::optional<size_t> LeadingUnit(const std::wstring& text, size_t& used) {
    for (const auto& n : Names()) {
        if (text.compare(0, n.text.size(), n.text) != 0) continue;
        if (text.size() > n.text.size()) {
            const wchar_t next = text[n.text.size()];
            if (iswalnum(next) || next == L'²' || next == L'³') continue;   // "mi" is not "min", "m" is not "m2"
        }
        used = n.text.size();
        return n.unit;
    }
    return std::nullopt;
}

// A number and a unit alone: the usual other unit
const wchar_t* DefaultTarget(const std::wstring& symbol) {
    static const std::pair<const wchar_t*, const wchar_t*> pairs[] = {
        { L"km", L"mi" }, { L"mi", L"km" }, { L"m", L"ft" }, { L"ft", L"m" }, { L"cm", L"in" }, { L"mm", L"in" }, { L"in", L"cm" },
        { L"yd", L"m" }, { L"kg", L"lb" }, { L"lb", L"kg" }, { L"g", L"oz" }, { L"oz", L"g" }, { L"st", L"kg" },
        { L"°C", L"°F" }, { L"°F", L"°C" }, { L"K", L"°C" }, { L"L", L"gal" }, { L"gal", L"L" }, { L"ml", L"fl oz" },
        { L"fl oz", L"ml" }, { L"km/h", L"mph" }, { L"mph", L"km/h" }, { L"m²", L"ft²" }, { L"ft²", L"m²" },
        { L"acre", L"ha" }, { L"ha", L"acre" }, { L"kcal", L"kJ" }, { L"kJ", L"kcal" },
    };
    for (const auto& p : pairs) if (symbol == p.first) return p.second;
    return nullptr;
}

double ToBase(const Unit& u, double v) { return v * u.factor + u.offset; }
double FromBase(const Unit& u, double b) { return (b - u.offset) / u.factor; }

std::wstring WithUnit(double v, const Unit& u) {
    const bool one = std::abs(std::abs(v) - 1.0) < 1e-12;
    return FormatAmount(v) + L" " + (u.plural && !one ? u.plural : u.symbol);
}

// "1,500.25", "-40", ".5" -> the number and the characters used
bool LeadingNumber(const std::wstring& s, double& value, size_t& used) {
    size_t i = 0;
    std::wstring digits;
    if (i < s.size() && (s[i] == L'-' || s[i] == L'−')) { digits += L'-'; ++i; }
    bool any = false, dot = false;
    for (; i < s.size(); ++i) {
        const wchar_t c = s[i];
        if (iswdigit(c)) { digits += c; any = true; }
        else if (c == L'.' && !dot) { digits += c; dot = true; }
        else if (c == L',' && any && !dot && i + 3 < s.size() && iswdigit(s[i + 1]) && iswdigit(s[i + 2]) && iswdigit(s[i + 3]) &&
                 (i + 4 >= s.size() || !iswdigit(s[i + 4]))) { continue; }   // thousands separator: ",500"
        else break;
    }
    if (!any) return false;
    value = _wtof(digits.c_str());
    used = i;
    return true;
}

} // namespace

std::wstring FormatAmount(double value) {
    if (std::isnan(value) || std::isinf(value)) return L"?";
    const double a = std::abs(value);
    wchar_t buf[64];
    if (a != 0 && (a >= 1e15 || a < 1e-6)) {
        swprintf_s(buf, L"%.4g", value);
        return buf;
    }
    int decimals = 4;
    if (a < 1 && a > 0) decimals = std::min(10, 5 - static_cast<int>(std::floor(std::log10(a))));   // 6 significant digits
    swprintf_s(buf, L"%.*f", decimals, value);
    std::wstring s = buf;
    if (s.find(L'.') != std::wstring::npos) {
        while (s.back() == L'0') s.pop_back();
        if (s.back() == L'.') s.pop_back();
    }
    if (s == L"-0") s = L"0";
    // Thousands separators in the whole part
    const size_t start = s[0] == L'-' ? 1 : 0;
    size_t end = s.find(L'.');
    if (end == std::wstring::npos) end = s.size();
    for (size_t at = end; at > start + 3; at -= 3) s.insert(at - 3, L",");
    return s;
}

std::optional<Conversion> Convert(std::wstring_view input) {
    std::wstring s = Util::ToLowerW(Util::TrimW(input));
    while (!s.empty() && (s.back() == L'?' || s.back() == L'.' || s.back() == L' ')) s.pop_back();
    for (const wchar_t* lead : { L"convert ", L"how many " }) {
        if (s.rfind(lead, 0) == 0) s = Util::TrimW(s.substr(wcslen(lead)));
    }
    if (s.empty() || s.size() > 80) return std::nullopt;

    // "how many cm in 5 ft" / "how many cm is 5 ft": target first
    std::optional<size_t> targetFirst;
    {
        size_t used = 0;
        if (!iswdigit(s[0]) && s[0] != L'-' && s[0] != L'.') {
            auto u = LeadingUnit(s, used);
            if (!u) return std::nullopt;
            std::wstring rest = Util::TrimW(s.substr(used));
            bool joined = false;
            for (const wchar_t* c : { L"in ", L"is ", L"are ", L"= " }) {
                if (rest.rfind(c, 0) == 0) { rest = Util::TrimW(rest.substr(wcslen(c))); joined = true; break; }
            }
            if (!joined) return std::nullopt;
            targetFirst = u;
            s = rest;
        }
    }

    double amount = 0;
    size_t used = 0;
    if (!LeadingNumber(s, amount, used)) return std::nullopt;
    std::wstring rest = Util::TrimW(s.substr(used));
    if (rest.empty()) return std::nullopt;
    size_t unitLen = 0;
    auto fromIdx = LeadingUnit(rest, unitLen);
    if (!fromIdx) return std::nullopt;
    const std::wstring fromName = rest.substr(0, unitLen);
    rest = Util::TrimW(rest.substr(unitLen));

    const auto& t = Table();
    std::optional<size_t> toIdx = targetFirst;
    if (!toIdx) {
        if (rest.empty()) {
            // Alone ("10 km", "30 °c"): only names that can't be an ordinary word or a stray letter
            if (fromName.size() < 2 || fromName == L"in" || fromName == L"st" || fromName == L"pt") return std::nullopt;
            const wchar_t* target = DefaultTarget(t[*fromIdx].symbol);
            if (!target) return std::nullopt;
            for (size_t i = 0; i < t.size(); ++i) if (wcscmp(t[i].symbol, target) == 0) toIdx = i;
        } else {
            bool joined = false;
            for (const wchar_t* c : { L"into", L"to", L"in", L"as", L"=", L"->", L"→" }) {
                const size_t n = wcslen(c);
                if (rest.compare(0, n, c) != 0) continue;
                if (rest.size() > n && iswalpha(c[0]) && rest[n] != L' ') continue;   // "to" isn't "tons"
                rest = Util::TrimW(rest.substr(n));
                joined = true;
                break;
            }
            if (!joined || rest.empty()) return std::nullopt;
            toIdx = UnitNamed(rest);
        }
    } else if (!rest.empty()) {
        return std::nullopt;
    }
    if (!toIdx) return std::nullopt;
    const Unit& from = t[*fromIdx];
    const Unit& to = t[*toIdx];
    if (from.cat != to.cat || *fromIdx == *toIdx) return std::nullopt;
    if (from.cat != Cat::Temperature && amount < 0 && from.cat != Cat::Duration) return std::nullopt;

    Conversion c;
    c.amount = amount;
    c.result = FromBase(to, ToBase(from, amount));
    c.from = from.symbol;
    c.to = to.symbol;
    c.category = CatName(from.cat);
    c.display = WithUnit(c.result, to);
    c.expression = WithUnit(amount, from) + L" = " + c.display;
    if (from.binaryExp >= 0 && to.binaryExp >= 0 && (from.binaryExp > 0 || to.binaryExp > 0)) {
        // Windows shows sizes in 1024s while drives are sold in 1000s
        const double binary = amount * std::pow(1024.0, from.binaryExp) / std::pow(1024.0, to.binaryExp);
        c.note = L"Windows counts in 1024s: " + WithUnit(amount, from) + L" = " + WithUnit(binary, to) + L" that way";
    }
    return c;
}

} // namespace Wincast::Engine::Units
