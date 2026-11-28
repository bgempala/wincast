#include "engine/Calculator.h"
#include "utils/StringUtil.h"
#include "Config.h"
#include <cmath>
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

std::optional<CalcResult> Calculator::Evaluate(std::wstring_view input) {
    std::wstring trimmed = Util::TrimW(input);
    if (trimmed.empty()) return std::nullopt;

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
