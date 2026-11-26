#pragma once

#include <string>
#include <string_view>
#include <optional>

namespace Wincast::Engine {

struct CalcResult {
    std::wstring displayValue; // e.g. "287.5" or "0xFF (255)"
    std::wstring expression;   // Clean expression
    std::wstring description;  // e.g. "Hex: 0xFF | Dec: 255 | Bin: 0b11111111"
    double numericValue = 0.0;
    bool isBaseConversion = false;
};

class Calculator {
public:
    static std::optional<CalcResult> Evaluate(std::wstring_view input);

private:
    static std::optional<CalcResult> TryBaseConversion(std::wstring_view input);
    static std::optional<CalcResult> TryPercentageExpression(std::wstring_view input);
    static std::optional<double> EvaluateExpression(std::wstring_view expr);
};

} // namespace Wincast::Engine
