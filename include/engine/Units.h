#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace Wincast::Engine::Units {

// Unit conversion for the launcher's calculator: "10 km to mi", "5'' in cm" ("5 in in cm"), "72 f in c", "3 cups to ml",
// "1.5 GB in MB", "60 mph to km/h", "2 hours in minutes", "500 kcal to kJ". A number and a unit alone ("30 °C", "10 km")
// converts to the usual other unit (metric <-> imperial). Pure: no settings, no network.

struct Conversion {
    double amount = 0, result = 0;
    std::wstring from, to;        // display symbols: "km", "mi", "°F"
    std::wstring category;        // "Length", "Temperature", "Data"...
    std::wstring display;         // "6.2137 mi"
    std::wstring expression;      // "10 km = 6.2137 mi"
    std::wstring note;            // "Windows counts in 1024s: 1 GB = 1,024 MB that way" (empty = none)
};
std::optional<Conversion> Convert(std::wstring_view input);

// A number shown to a person: commas, at most 4 decimals (6 significant digits below 1), no trailing zeros
std::wstring FormatAmount(double value);

} // namespace Wincast::Engine::Units
