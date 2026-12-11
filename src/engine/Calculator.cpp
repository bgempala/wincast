#include "engine/Calculator.h"
#include "engine/Units.h"
#include "utils/StringUtil.h"
#include "Config.h"
#include <windows.h>
#include <cmath>
#include <cwchar>
#include <vector>
#include <sstream>
#include <iomanip>
#include <bitset>
#include <cctype>
#include <algorithm>

namespace Wincast::Engine {

namespace {
    constexpr double PI_VAL = 3.14159265358979323846;
    constexpr double E_VAL  = 2.71828182845904523536;
    constexpr double TAU_VAL = 6.28318530717958647692;

    std::wstring FormatDouble(double val) {
        if (std::isnan(val)) return L"NaN";
        if (std::isinf(val)) return val > 0 ? L"Infinity" : L"-Infinity";

        // Check if value is very close to an integer
        double intPart;
        if (std::abs(val) < 9e14 && std::modf(val, &intPart) == 0.0) {
            return std::to_wstring(static_cast<long long>(val));
        }

        // Settings > Search > Decimal places: at most that many, without trailing zeros
        const int decimals = ConfigManager::Instance().GetConfig().calcDecimals;
        if (decimals >= 0 && std::abs(val) < 1e15) {
            std::wostringstream fx;
            fx << std::fixed << std::setprecision(decimals) << val;
            std::wstring s = fx.str();
            if (s.find(L'.') != std::wstring::npos) {
                while (!s.empty() && s.back() == L'0') s.pop_back();
                if (!s.empty() && s.back() == L'.') s.pop_back();
            }
            if (s == L"-0") s = L"0";
            return s;
        }

        std::wostringstream ss;
        ss << std::setprecision(10) << val;
        std::wstring s = ss.str();
        return s;
    }

    std::wstring ToHex(long long val) {
        std::wostringstream ss;
        ss << L"0x" << std::uppercase << std::hex << val;
        return ss.str();
    }

    std::wstring ToBin(long long val) {
        if (val == 0) return L"0b0";
        if (val < 0) return L"-" + ToBin(-val);
        std::wstring b;
        while (val > 0) {
            b += (val & 1) ? L'1' : L'0';
            val >>= 1;
        }
        std::reverse(b.begin(), b.end());
        return L"0b" + b;
    }

    // Tokenizer and Recursive-Descent Parser for Arithmetic
    enum class TokenType {
        Number,
        Ident,
        Plus,
        Minus,
        Star,
        Slash,
        Percent,
        Caret,
        LParen,
        RParen,
        Comma,
        End
    };

    struct Token {
        TokenType type;
        double num = 0.0;
        std::wstring text;
    };

    class Parser {
        std::vector<Token> tokens;
        size_t current = 0;

    public:
        Parser(std::vector<Token> toks) : tokens(std::move(toks)) {}

        const Token& peek() const {
            if (current < tokens.size()) return tokens[current];
            static Token endTok{ TokenType::End, 0.0, L"" };
            return endTok;
        }

        Token advance() {
            if (current < tokens.size()) return tokens[current++];
            return Token{ TokenType::End, 0.0, L"" };
        }

        bool match(TokenType t) {
            if (peek().type == t) {
                advance();
                return true;
            }
            return false;
        }

        std::optional<double> parse() {
            auto res = parseExpression();
            if (res && peek().type == TokenType::End) {
                return res;
            }
            return std::nullopt;
        }

    private:
        std::optional<double> parseExpression() {
            return parseAdditive();
        }

        std::optional<double> parseAdditive() {
            auto left = parseMultiplicative();
            if (!left) return std::nullopt;

            while (peek().type == TokenType::Plus || peek().type == TokenType::Minus) {
                TokenType op = advance().type;
                auto right = parseMultiplicative();
                if (!right) return std::nullopt;
                if (op == TokenType::Plus) *left += *right;
                else *left -= *right;
            }
            return left;
        }

        std::optional<double> parseMultiplicative() {
            auto left = parsePower();
            if (!left) return std::nullopt;

            while (peek().type == TokenType::Star || peek().type == TokenType::Slash || peek().type == TokenType::Percent) {
                TokenType op = advance().type;
                auto right = parsePower();
                if (!right) return std::nullopt;
                if (op == TokenType::Star) {
                    *left *= *right;
                } else if (op == TokenType::Slash) {
                    if (*right == 0.0) return std::nullopt;
                    *left /= *right;
                } else if (op == TokenType::Percent) {
                    if (*right == 0.0) return std::nullopt;
                    *left = std::fmod(*left, *right);
                }
            }
            return left;
        }

        std::optional<double> parsePower() {
            auto base = parseUnary();
            if (!base) return std::nullopt;

            if (match(TokenType::Caret)) {
                auto exp = parsePower(); // right-associative
                if (!exp) return std::nullopt;
                return std::pow(*base, *exp);
            }
            return base;
        }

        std::optional<double> parseUnary() {
            if (match(TokenType::Plus)) {
                return parseUnary();
            }
            if (match(TokenType::Minus)) {
                auto val = parseUnary();
                if (val) return -(*val);
                return std::nullopt;
            }
            return parsePostfix();
        }

        std::optional<double> parsePostfix() {
            auto val = parsePrimary();
            if (!val) return std::nullopt;

            // Handle postfix percentage (e.g. 15%, 50% * 120)
            while (peek().type == TokenType::Percent) {
                // If token after % can start a primary expression, treat % as binary modulo for parseMultiplicative
                size_t nextIdx = current + 1;
                if (nextIdx < tokens.size()) {
                    TokenType nextType = tokens[nextIdx].type;
                    if (nextType == TokenType::Number || nextType == TokenType::LParen || nextType == TokenType::Ident) {
                        break;
                    }
                }
                advance(); // Consume %
                *val = *val / 100.0;
            }

            return val;
        }

        std::optional<double> parsePrimary() {
            const auto& tok = peek();
            if (tok.type == TokenType::Number) {
                advance();
                return tok.num;
            }
            if (tok.type == TokenType::LParen) {
                advance();
                auto val = parseExpression();
                if (!val || !match(TokenType::RParen)) return std::nullopt;
                return val;
            }
            if (tok.type == TokenType::Ident) {
                std::wstring name = Util::ToLowerW(advance().text);
                if (match(TokenType::LParen)) {
                    // Function call
                    std::vector<double> args;
                    if (!match(TokenType::RParen)) {
                        do {
                            auto arg = parseExpression();
                            if (!arg) return std::nullopt;
                            args.push_back(*arg);
                        } while (match(TokenType::Comma));
                        if (!match(TokenType::RParen)) return std::nullopt;
                    }

                    if (args.size() == 1) {
                        double x = args[0];
                        if (name == L"sqrt") return (x >= 0) ? std::optional(std::sqrt(x)) : std::nullopt;
                        if (name == L"cbrt") return std::cbrt(x);
                        if (name == L"abs") return std::abs(x);
                        if (name == L"sin") return std::sin(x);
                        if (name == L"cos") return std::cos(x);
                        if (name == L"tan") return std::tan(x);
                        if (name == L"asin") return (x >= -1.0 && x <= 1.0) ? std::optional(std::asin(x)) : std::nullopt;
                        if (name == L"acos") return (x >= -1.0 && x <= 1.0) ? std::optional(std::acos(x)) : std::nullopt;
                        if (name == L"atan") return std::atan(x);
                        if (name == L"log" || name == L"ln") return (x > 0) ? std::optional(std::log(x)) : std::nullopt;
                        if (name == L"log10") return (x > 0) ? std::optional(std::log10(x)) : std::nullopt;
                        if (name == L"log2") return (x > 0) ? std::optional(std::log2(x)) : std::nullopt;
                        if (name == L"exp") return std::exp(x);
                        if (name == L"floor") return std::floor(x);
                        if (name == L"ceil") return std::ceil(x);
                        if (name == L"round") return std::round(x);
                    } else if (args.size() == 2) {
                        if (name == L"pow") return std::pow(args[0], args[1]);
                        if (name == L"atan2") return std::atan2(args[0], args[1]);
                        if (name == L"min") return std::min(args[0], args[1]);
                        if (name == L"max") return std::max(args[0], args[1]);
                    }
                    return std::nullopt;
                }

                // Constants
                if (name == L"pi") return PI_VAL;
                if (name == L"e") return E_VAL;
                if (name == L"tau") return TAU_VAL;

                return std::nullopt;
            }

            return std::nullopt;
        }
    };

    std::vector<Token> Tokenize(std::wstring_view expr) {
        std::vector<Token> tokens;
        size_t i = 0;
        size_t n = expr.size();

        while (i < n) {
            wchar_t c = expr[i];
            if (iswspace(c)) {
                i++;
                continue;
            }

            // Hex / Binary numbers or Standard numbers
            if (c == L'0' && i + 1 < n && (expr[i + 1] == L'x' || expr[i + 1] == L'X')) {
                i += 2;
                size_t start = i;
                while (i < n && iswxdigit(expr[i])) i++;
                if (i > start) {
                    std::wstring hexStr(expr.substr(start, i - start));
                    unsigned long long val = std::stoull(hexStr, nullptr, 16);
                    tokens.push_back({ TokenType::Number, static_cast<double>(val), L"" });
                    continue;
                }
            } else if (c == L'0' && i + 1 < n && (expr[i + 1] == L'b' || expr[i + 1] == L'B')) {
                i += 2;
                size_t start = i;
                while (i < n && (expr[i] == L'0' || expr[i] == L'1')) i++;
                if (i > start) {
                    std::wstring binStr(expr.substr(start, i - start));
                    unsigned long long val = std::stoull(binStr, nullptr, 2);
                    tokens.push_back({ TokenType::Number, static_cast<double>(val), L"" });
                    continue;
                }
            } else if (iswdigit(c) || (c == L'.' && i + 1 < n && iswdigit(expr[i + 1]))) {
                size_t start = i;
                bool hasDot = (c == L'.');
                i++;
                while (i < n && (iswdigit(expr[i]) || (!hasDot && expr[i] == L'.'))) {
                    if (expr[i] == L'.') hasDot = true;
                    i++;
                }
                // Exponent part
                if (i < n && (expr[i] == L'e' || expr[i] == L'E')) {
                    i++;
                    if (i < n && (expr[i] == L'+' || expr[i] == L'-')) i++;
                    while (i < n && iswdigit(expr[i])) i++;
                }
                std::wstring numStr(expr.substr(start, i - start));
                double val = std::stod(numStr);
                tokens.push_back({ TokenType::Number, val, numStr });
                continue;
            }

            // Identifiers / functions / constants
            if (iswalpha(c) || c == L'_') {
                size_t start = i;
                while (i < n && (iswalnum(expr[i]) || expr[i] == L'_')) i++;
                tokens.push_back({ TokenType::Ident, 0.0, std::wstring(expr.substr(start, i - start)) });
                continue;
            }

            // Multi-char operators
            if (c == L'*' && i + 1 < n && expr[i + 1] == L'*') {
                tokens.push_back({ TokenType::Caret, 0.0, L"**" });
                i += 2;
                continue;
            }

            // Single operators
            switch (c) {
                case L'+': tokens.push_back({ TokenType::Plus, 0.0, L"+" }); break;
                case L'-': tokens.push_back({ TokenType::Minus, 0.0, L"-" }); break;
                case L'*': tokens.push_back({ TokenType::Star, 0.0, L"*" }); break;
                case L'/': tokens.push_back({ TokenType::Slash, 0.0, L"/" }); break;
                case L'%': tokens.push_back({ TokenType::Percent, 0.0, L"%" }); break;
                case L'^': tokens.push_back({ TokenType::Caret, 0.0, L"^" }); break;
                case L'(': tokens.push_back({ TokenType::LParen, 0.0, L"(" }); break;
                case L')': tokens.push_back({ TokenType::RParen, 0.0, L")" }); break;
                case L',': tokens.push_back({ TokenType::Comma, 0.0, L"," }); break;
                default:
                    // Unknown token
                    return {};
            }
            i++;
        }
        tokens.push_back({ TokenType::End, 0.0, L"" });
        return tokens;
    }
}

std::optional<CalcResult> Calculator::TryBaseConversion(std::wstring_view input) {
    std::wstring lower = Util::ToLowerW(Util::TrimW(input));

    // Patterns:
    // "0x1A in dec", "0x1a to dec", "hex 1a in dec"
    // "255 in hex", "255 to hex"
    // "42 in bin", "42 to bin"
    // "0b1011 in dec"
    // "0xff", "0b1010"

    // Standalone hex literal
    if (Util::StartsWithW(lower, L"0x") && lower.size() > 2) {
        bool allHex = true;
        for (size_t i = 2; i < lower.size(); ++i) {
            if (!iswxdigit(lower[i])) { allHex = false; break; }
        }
        if (allHex) {
            try {
                unsigned long long val = std::stoull(std::wstring(lower.substr(2)), nullptr, 16);
                CalcResult res;
                res.numericValue = static_cast<double>(val);
                res.isBaseConversion = true;
                res.displayValue = std::to_wstring(val);
                res.expression = std::wstring(input);
                res.description = L"Hex: " + ToHex(val) + L" | Dec: " + std::to_wstring(val) + L" | Bin: " + ToBin(val);
                return res;
            } catch (...) {}
        }
    }

    // Standalone binary literal
    if (Util::StartsWithW(lower, L"0b") && lower.size() > 2) {
        bool allBin = true;
        for (size_t i = 2; i < lower.size(); ++i) {
            if (lower[i] != L'0' && lower[i] != L'1') { allBin = false; break; }
        }
        if (allBin) {
            try {
                unsigned long long val = std::stoull(std::wstring(lower.substr(2)), nullptr, 2);
                CalcResult res;
                res.numericValue = static_cast<double>(val);
                res.isBaseConversion = true;
                res.displayValue = std::to_wstring(val);
                res.expression = std::wstring(input);
                res.description = L"Bin: " + ToBin(val) + L" | Dec: " + std::to_wstring(val) + L" | Hex: " + ToHex(val);
                return res;
            } catch (...) {}
        }
    }

    // Regex-like check for "... in hex", "... to hex"
    auto checkTarget = [&](std::wstring_view target) -> std::optional<std::wstring> {
        size_t pos = lower.find(target);
        if (pos != std::wstring::npos) {
            return std::wstring(Util::TrimW(lower.substr(0, pos)));
        }
        return std::nullopt;
    };

    if (auto numPart = checkTarget(L" in hex")) {
        auto val = EvaluateExpression(*numPart);
        if (val) {
            long long intVal = static_cast<long long>(*val);
            CalcResult res;
            res.numericValue = *val;
            res.isBaseConversion = true;
            res.displayValue = ToHex(intVal);
            res.expression = std::wstring(input);
            res.description = L"Decimal " + FormatDouble(*val) + L" in Hexadecimal";
            return res;
        }
    }
    if (auto numPart = checkTarget(L" to hex")) {
        auto val = EvaluateExpression(*numPart);
        if (val) {
            long long intVal = static_cast<long long>(*val);
            CalcResult res;
            res.numericValue = *val;
            res.isBaseConversion = true;
            res.displayValue = ToHex(intVal);
            res.expression = std::wstring(input);
            res.description = L"Decimal " + FormatDouble(*val) + L" in Hexadecimal";
            return res;
        }
    }
    if (auto numPart = checkTarget(L" in bin")) {
        auto val = EvaluateExpression(*numPart);
        if (val) {
            long long intVal = static_cast<long long>(*val);
            CalcResult res;
            res.numericValue = *val;
            res.isBaseConversion = true;
            res.displayValue = ToBin(intVal);
            res.expression = std::wstring(input);
            res.description = L"Decimal " + FormatDouble(*val) + L" in Binary";
            return res;
        }
    }
    if (auto numPart = checkTarget(L" to bin")) {
        auto val = EvaluateExpression(*numPart);
        if (val) {
            long long intVal = static_cast<long long>(*val);
            CalcResult res;
            res.numericValue = *val;
            res.isBaseConversion = true;
            res.displayValue = ToBin(intVal);
            res.expression = std::wstring(input);
            res.description = L"Decimal " + FormatDouble(*val) + L" in Binary";
            return res;
        }
    }
    if (auto numPart = checkTarget(L" in dec")) {
        auto val = EvaluateExpression(*numPart);
        if (val) {
            CalcResult res;
            res.numericValue = *val;
            res.isBaseConversion = true;
            res.displayValue = FormatDouble(*val);
            res.expression = std::wstring(input);
            res.description = L"Result in Decimal";
            return res;
        }
    }

    return std::nullopt;
}

std::optional<CalcResult> Calculator::TryPercentageExpression(std::wstring_view input) {
    std::wstring lower = Util::ToLowerW(Util::TrimW(input));

    // Check for "X% of Y"
    size_t ofPos = lower.find(L"% of ");
    if (ofPos != std::wstring::npos) {
        std::wstring pctStr = lower.substr(0, ofPos);
        std::wstring baseStr = lower.substr(ofPos + 5);
        auto pctVal = EvaluateExpression(pctStr);
        auto baseVal = EvaluateExpression(baseStr);
        if (pctVal && baseVal) {
            double result = (*pctVal / 100.0) * (*baseVal);
            CalcResult res;
            res.numericValue = result;
            res.displayValue = FormatDouble(result);
            res.expression = std::wstring(input);
            res.description = FormatDouble(*pctVal) + L"% of " + FormatDouble(*baseVal);
            return res;
        }
    }

    // Check for "X + Y%" or "X - Y%"
    // Find '+' or '-' followed eventually by '%'
    size_t pctPos = lower.find(L'%');
    if (pctPos != std::wstring::npos && pctPos == lower.size() - 1) {
        // Find last '+' or '-'
        size_t plusPos = lower.rfind(L'+', pctPos);
        size_t minusPos = lower.rfind(L'-', pctPos);

        size_t opPos = std::wstring::npos;
        wchar_t op = L'\0';
        if (plusPos != std::wstring::npos && (minusPos == std::wstring::npos || plusPos > minusPos)) {
            opPos = plusPos;
            op = L'+';
        } else if (minusPos != std::wstring::npos) {
            opPos = minusPos;
            op = L'-';
        }

        if (opPos != std::wstring::npos && opPos > 0) {
            std::wstring leftStr = lower.substr(0, opPos);
            std::wstring rightStr = lower.substr(opPos + 1, pctPos - (opPos + 1));
            auto leftVal = EvaluateExpression(leftStr);
            auto rightVal = EvaluateExpression(rightStr);
            if (leftVal && rightVal) {
                double delta = *leftVal * (*rightVal / 100.0);
                double result = (op == L'+') ? (*leftVal + delta) : (*leftVal - delta);
                CalcResult res;
                res.numericValue = result;
                res.displayValue = FormatDouble(result);
                res.expression = std::wstring(input);
                res.description = FormatDouble(*leftVal) + (op == L'+' ? L" + " : L" - ") + FormatDouble(*rightVal) + L"% (" + FormatDouble(delta) + L")";
                return res;
            }
        }
    }

    return std::nullopt;
}

std::optional<double> Calculator::EvaluateExpression(std::wstring_view expr) {
    auto tokens = Tokenize(expr);
    if (tokens.empty()) return std::nullopt;
    Parser parser(std::move(tokens));
    return parser.parse();
}

// ---- Dates -----------------------------------------------------------------------------------------------------------

namespace {
// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm), and back
long long DaysFromCivil(int y, int m, int d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long long>(doe) - 719468;
}
void CivilFromDays(long long z, int& y, int& m, int& d) {
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    y = static_cast<int>(yoe + era * 400 + (m <= 2));
}
int DaysInMonth(int y, int m) {
    static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return m == 2 && leap ? 29 : days[m - 1];
}
int MonthFromName(const std::wstring& w) {
    static const wchar_t* names[] = { L"jan", L"feb", L"mar", L"apr", L"may", L"jun", L"jul", L"aug", L"sep", L"oct", L"nov", L"dec" };
    if (w.size() < 3) return 0;
    static const wchar_t* full[] = { L"january", L"february", L"march", L"april", L"may", L"june", L"july", L"august", L"september",
                                     L"october", L"november", L"december" };
    for (int i = 0; i < 12; ++i) {
        if (w.compare(0, 3, names[i]) != 0) continue;
        const std::wstring f = full[i];
        if (w.size() <= f.size() && f.compare(0, w.size(), w) == 0) return i + 1;
        if (w == L"sept") return 9;
    }
    return 0;
}
bool AllDigits(const std::wstring& s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](wchar_t c) { return iswdigit(c) != 0; }); }
int Number(const std::wstring& s) {   // "18", "18th", "1st"
    std::wstring n;
    for (wchar_t c : s) { if (iswdigit(c)) n += c; else break; }
    if (n.empty() || n.size() > 4) return -1;
    const std::wstring rest = s.substr(n.size());
    if (!rest.empty() && rest != L"st" && rest != L"nd" && rest != L"rd" && rest != L"th") return -1;
    return std::stoi(n);
}

// A date written in `text` -> days since 1970; `hasYear` says if the year was written. "today", "tomorrow", "yesterday",
// "18 dec", "dec 18", "18 december 2026", "2026-12-18", "18/12/2026" (day first), "christmas", "new year".
std::optional<long long> ParseDate(std::wstring text, long long today, bool& hasYear) {
    hasYear = false;
    text = Util::TrimW(text);
    for (wchar_t& c : text) if (c == L',' || c == L'.') c = L' ';
    if (text == L"today" || text == L"now") return today;
    if (text == L"tomorrow") return today + 1;
    if (text == L"yesterday") return today - 1;
    int ty, tm, td;
    CivilFromDays(today, ty, tm, td);
    if (text == L"christmas" || text == L"xmas") text = L"25 dec";
    if (text == L"new year" || text == L"new year's day" || text == L"new years") text = L"1 jan";
    // 2026-12-18 or 18/12/2026, 18-12-2026
    for (wchar_t sep : { L'-', L'/' }) {
        if (text.find(sep) == std::wstring::npos) continue;
        std::vector<std::wstring> parts;
        std::wstring cur;
        for (wchar_t c : text) { if (c == sep) { parts.push_back(cur); cur.clear(); } else cur += c; }
        parts.push_back(cur);
        if (parts.size() != 3 || !AllDigits(parts[0]) || !AllDigits(parts[1]) || !AllDigits(parts[2])) return std::nullopt;
        int y, m, d;
        if (parts[0].size() == 4) { y = std::stoi(parts[0]); m = std::stoi(parts[1]); d = std::stoi(parts[2]); }
        else { d = std::stoi(parts[0]); m = std::stoi(parts[1]); y = std::stoi(parts[2]); if (y < 100) y += 2000; }
        if (m < 1 || m > 12 || d < 1 || d > DaysInMonth(y, m)) return std::nullopt;
        hasYear = true;
        return DaysFromCivil(y, m, d);
    }
    // Words: a month name, a day number and maybe a year, in either order
    std::vector<std::wstring> words;
    std::wstringstream ss(text);
    for (std::wstring w; ss >> w;) if (w != L"of" && w != L"the") words.push_back(w);
    if (words.size() < 2 || words.size() > 3) return std::nullopt;
    int month = 0, day = -1, year = -1;
    for (const auto& w : words) {
        if (int mo = MonthFromName(w); mo && !month) { month = mo; continue; }
        const int n = Number(w);
        if (n < 0) return std::nullopt;
        if (n >= 1000 && year < 0) year = n;
        else if (n >= 1 && n <= 31 && day < 0) day = n;
        else return std::nullopt;
    }
    if (!month || day < 0) return std::nullopt;
    const int y = year > 0 ? year : ty;
    if (day > DaysInMonth(y, month)) return std::nullopt;
    hasYear = year > 0;
    return DaysFromCivil(y, month, day);
}

// "3 weeks", "10 days", "2 months", "1 year", "a week" -> amount and unit ('d', 'w', 'm', 'y')
bool ParseSpan(const std::wstring& text, int& amount, wchar_t& unit) {
    std::wstringstream ss(Util::TrimW(text));
    std::wstring a, u, extra;
    if (!(ss >> a >> u) || (ss >> extra)) return false;
    if (a == L"a" || a == L"an" || a == L"one") amount = 1;
    else if (AllDigits(a) && a.size() <= 5) amount = std::stoi(a);
    else return false;
    if (u.rfind(L"day", 0) == 0) unit = L'd';
    else if (u.rfind(L"week", 0) == 0 || u == L"wk" || u == L"wks") unit = L'w';
    else if (u.rfind(L"month", 0) == 0 || u == L"mo" || u == L"mos") unit = L'm';
    else if (u.rfind(L"year", 0) == 0 || u == L"yr" || u == L"yrs") unit = L'y';
    else return false;
    return true;
}

long long AddSpan(long long date, int amount, wchar_t unit) {
    if (unit == L'd') return date + amount;
    if (unit == L'w') return date + 7LL * amount;
    int y, m, d;
    CivilFromDays(date, y, m, d);
    int total = y * 12 + (m - 1) + (unit == L'm' ? amount : 12 * amount);
    y = total / 12;
    m = total % 12 + 1;
    d = std::min(d, DaysInMonth(y, m));   // 31 Jan + 1 month = 28/29 Feb
    return DaysFromCivil(y, m, d);
}

std::wstring FormatDate(long long days) {
    static const wchar_t* weekdays[] = { L"Thursday", L"Friday", L"Saturday", L"Sunday", L"Monday", L"Tuesday", L"Wednesday" };   // 1970-01-01 was a Thursday
    static const wchar_t* months[] = { L"January", L"February", L"March", L"April", L"May", L"June", L"July", L"August", L"September",
                                       L"October", L"November", L"December" };
    int y, m, d;
    CivilFromDays(days, y, m, d);
    const long long wd = ((days % 7) + 7) % 7;
    return std::wstring(weekdays[wd]) + L", " + std::to_wstring(d) + L" " + months[m - 1] + L" " + std::to_wstring(y);
}

std::wstring DaysText(long long n) {
    std::wstring s = std::to_wstring(n) + (n == 1 ? L" day" : L" days");
    if (n >= 14) {
        const long long w = n / 7, r = n % 7;
        s += L" (" + std::to_wstring(w) + L" weeks" + (r ? L" " + std::to_wstring(r) + (r == 1 ? L" day" : L" days") : L"") + L")";
    }
    return s;
}

bool StartsWith(const std::wstring& s, const wchar_t* prefix, std::wstring& rest) {
    const size_t n = wcslen(prefix);
    if (s.compare(0, n, prefix) != 0) return false;
    rest = Util::TrimW(s.substr(n));
    return true;
}
} // namespace

std::optional<CalcResult> Calculator::EvaluateDate(std::wstring_view input, int year, int month, int day) {
    std::wstring t = Util::ToLowerW(Util::TrimW(input));
    while (!t.empty() && (t.back() == L'?' || t.back() == L'.')) t.pop_back();
    if (t.size() < 6) return std::nullopt;
    const long long today = DaysFromCivil(year, month, day);
    auto result = [](std::wstring value, std::wstring expression, std::wstring description, double number) {
        CalcResult r;
        r.displayValue = std::move(value);
        r.expression = std::move(expression);
        r.description = std::move(description);
        r.numericValue = number;
        return r;
    };
    std::wstring rest;
    if (StartsWith(t, L"how many days", rest)) t = L"days " + rest;   // "how many days until christmas"
    if (StartsWith(t, L"how long until ", rest) || StartsWith(t, L"how long till ", rest)) t = L"days until " + rest;

    // days until / till / to <date>
    for (const wchar_t* p : { L"days until ", L"days till ", L"days to ", L"days left until ", L"days left till ", L"days left to " }) {
        if (!StartsWith(t, p, rest)) continue;
        bool hasYear = false;
        auto date = ParseDate(rest, today, hasYear);
        if (!date) return std::nullopt;
        if (!hasYear && *date < today) *date = AddSpan(*date, 1, L'y');   // "18 Dec" in late December means next year's
        const long long n = *date - today;
        return result(DaysText(n), t, L"Until " + FormatDate(*date), static_cast<double>(n));
    }
    // days since / from <date>
    for (const wchar_t* p : { L"days since ", L"days from " }) {
        if (!StartsWith(t, p, rest)) continue;
        bool hasYear = false;
        auto date = ParseDate(rest, today, hasYear);
        if (!date) return std::nullopt;
        if (!hasYear && *date > today) *date = AddSpan(*date, -1, L'y');
        const long long n = today - *date;
        return result(DaysText(n), t, L"Since " + FormatDate(*date), static_cast<double>(n));
    }
    // days between <date> and <date>
    if (StartsWith(t, L"days between ", rest)) {
        const size_t andAt = rest.find(L" and ");
        if (andAt == std::wstring::npos) return std::nullopt;
        bool y1 = false, y2 = false;
        auto a = ParseDate(rest.substr(0, andAt), today, y1);
        auto b = ParseDate(rest.substr(andAt + 5), today, y2);
        if (!a || !b) return std::nullopt;
        const long long n = *b > *a ? *b - *a : *a - *b;
        return result(DaysText(n), t, FormatDate(std::min(*a, *b)) + L" to " + FormatDate(std::max(*a, *b)), static_cast<double>(n));
    }
    // in 3 weeks / 3 weeks from now / 3 weeks from today / 3 weeks ago
    int amount = 0;
    wchar_t unit = 0;
    if (StartsWith(t, L"in ", rest) && ParseSpan(rest, amount, unit)) {
        const long long d = AddSpan(today, amount, unit);
        return result(FormatDate(d), t, DaysText(d - today) + L" from today", static_cast<double>(d - today));
    }
    for (const wchar_t* suffix : { L" from now", L" from today", L" ago" }) {
        const size_t n = wcslen(suffix);
        if (t.size() <= n || t.compare(t.size() - n, n, suffix) != 0) continue;
        if (!ParseSpan(t.substr(0, t.size() - n), amount, unit)) return std::nullopt;
        if (wcscmp(suffix, L" ago") == 0) amount = -amount;
        const long long d = AddSpan(today, amount, unit);
        return result(FormatDate(d), t, DaysText(d > today ? d - today : today - d) + (d >= today ? L" from today" : L" ago"), static_cast<double>(d - today));
    }
    // <date> + / - <span>: "today + 3 weeks", "18 dec - 10 days"
    for (wchar_t op : { L'+', L'-' }) {
        const size_t at = t.rfind(std::wstring(L" ") + op + L" ");
        if (at == std::wstring::npos) continue;
        if (!ParseSpan(t.substr(at + 3), amount, unit)) continue;
        bool hasYear = false;
        auto date = ParseDate(t.substr(0, at), today, hasYear);
        if (!date) continue;
        const long long d = AddSpan(*date, op == L'+' ? amount : -amount, unit);
        return result(FormatDate(d), t, (d >= today ? DaysText(d - today) + L" from today" : DaysText(today - d) + L" ago"), static_cast<double>(d - today));
    }
    return std::nullopt;
}

std::optional<CalcResult> Calculator::Evaluate(std::wstring_view input) {
    std::wstring trimmed = Util::TrimW(input);
    if (trimmed.empty()) return std::nullopt;

    // 0. Dates ("days until 18 Dec", "today + 3 weeks")
    {
        SYSTEMTIME now;
        GetLocalTime(&now);
        if (auto dateRes = EvaluateDate(trimmed, now.wYear, now.wMonth, now.wDay)) return dateRes;
    }

    // 0b. Units ("10 km to mi", "72 f in c", "1.5 GB in MB")
    if (auto conv = Units::Convert(trimmed)) {
        CalcResult res;
        res.displayValue = conv->display;
        res.expression = conv->expression;
        res.description = conv->category + L": " + conv->expression + (conv->note.empty() ? L"" : L" · " + conv->note);
        res.numericValue = conv->result;
        return res;
    }

    // 1. Try base conversion
    if (auto baseRes = TryBaseConversion(trimmed)) {
        return baseRes;
    }

    // 2. Try percentage expressions
    if (auto pctRes = TryPercentageExpression(trimmed)) {
        return pctRes;
    }

    // 3. Try standard mathematical expression
    // Don't evaluate pure single words as calculations unless they are functions/constants or valid math
    auto val = EvaluateExpression(trimmed);
    if (!val) return std::nullopt;

    // Reject trivial inputs like single letters or empty
    if (trimmed.size() == 1 && (iswalpha(trimmed[0]) || trimmed[0] == L'_')) {
        return std::nullopt;
    }

    // Reject standalone single-digit numbers if user is just typing a search query, UNLESS it's an operator expression
    bool hasOperatorOrFunc = false;
    for (wchar_t c : trimmed) {
        if (c == L'+' || c == L'-' || c == L'*' || c == L'/' || c == L'^' || c == L'%' || c == L'(') {
            hasOperatorOrFunc = true;
            break;
        }
    }
    if (!hasOperatorOrFunc) {
        // Check if it's a known function or constant
        std::wstring lower = Util::ToLowerW(trimmed);
        if (lower != L"pi" && lower != L"e" && lower != L"tau" &&
            lower.rfind(L"0x", 0) != 0 && lower.rfind(L"0b", 0) != 0) {
            return std::nullopt;
        }
    }

    CalcResult res;
    res.numericValue = *val;
    res.displayValue = FormatDouble(*val);
    res.expression = trimmed;

    // If result is integer, add Hex and Binary representation in description!
    double intPart;
    if (std::abs(*val) < 9e14 && std::modf(*val, &intPart) == 0.0 && *val >= 0) {
        long long intVal = static_cast<long long>(*val);
        res.description = L"Hex: " + ToHex(intVal) + L" | Bin: " + ToBin(intVal);
    } else {
        res.description = L"Math Calculation Result";
    }

    return res;
}

} // namespace Wincast::Engine
