#include "engine/CurrencyConverter.h"
#include "utils/StringUtil.h"
#include "utils/JsonUtil.h"
#include "utils/HttpUtil.h"
#include "utils/PathUtil.h"
#include "Config.h"
#include <windows.h>
#include <fstream>
#include <thread>
#include <filesystem>
#include <cmath>
#include <cwctype>

namespace Wincast::Engine {

namespace {
    std::filesystem::path CachePath() {
        return std::filesystem::path(Util::ResolveUserFile(L"currency_rates.json"));
    }

    // Optional leading amount handling: "1,000" -> "1000"
    std::wstring StripThousandsSeparators(const std::wstring& text) {
        std::wstring cleaned;
        cleaned.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == L',' && i > 0 && i + 1 < text.size() && iswdigit(text[i - 1]) && iswdigit(text[i + 1])) {
                continue;
            }
            cleaned.push_back(text[i]);
        }
        return cleaned;
    }

    bool ParseDouble(const std::wstring& s, double& out) {
        if (s.empty()) return false;
        try {
            size_t used = 0;
            out = std::stod(s, &used);
            return used == s.size();
        } catch (...) {
            return false;
        }
    }
}

CurrencyConverter& CurrencyConverter::Instance() {
    static CurrencyConverter s_instance;
    return s_instance;
}

CurrencyConverter::CurrencyConverter() {
    LoadDefaults();
}

void CurrencyConverter::Initialize() {
    if (m_initialized) return;
    m_initialized = true;

    // Rates are fetched the first time a currency is converted, then at most hourly while in use: never at startup
    LoadCache();
}

void CurrencyConverter::LoadDefaults() {
    m_aliases = {
        { L"$",       L"USD" }, { L"DOLLAR",  L"USD" }, { L"DOLLARS", L"USD" }, { L"BUCKS",   L"USD" },
        { L"€",       L"EUR" }, { L"EURO",    L"EUR" }, { L"EUROS",   L"EUR" },
        { L"£",       L"GBP" }, { L"POUND",   L"GBP" }, { L"POUNDS",  L"GBP" },
        { L"₹",       L"INR" }, { L"RUPEE",   L"INR" }, { L"RUPEES",  L"INR" }, { L"RS", L"INR" },
        { L"¥",       L"JPY" }, { L"YEN",     L"JPY" }, { L"YUAN",    L"CNY" }, { L"RMB",     L"CNY" },
        { L"₩",       L"KRW" }, { L"WON",     L"KRW" },
        { L"R$",      L"BRL" }, { L"REAL",    L"BRL" },
        { L"C$",      L"CAD" }, { L"A$",      L"AUD" },
        { L"DIRHAM",  L"AED" }, { L"RIYAL",   L"SAR" }, { L"BAHT",    L"THB" }, { L"LIRA",    L"TRY" },
        { L"BITCOIN", L"BTC" }, { L"ETHEREUM",L"ETH" }
    };

    // Offline fallback rates against USD. Crypto has no sensible fallback, so it only works with live data.
    m_rates = {
        { L"USD", 1.0 },   { L"EUR", 0.92 },  { L"GBP", 0.79 },   { L"INR", 83.50 }, { L"JPY", 155.20 },
        { L"CAD", 1.37 },  { L"AUD", 1.53 },  { L"CHF", 0.91 },   { L"CNY", 7.24 },  { L"SGD", 1.35 },
        { L"NZD", 1.66 },  { L"HKD", 7.82 },  { L"BRL", 5.40 },   { L"KRW", 1375.0 },{ L"MXN", 18.20 },
        { L"SEK", 10.60 }, { L"NOK", 10.80 }, { L"AED", 3.67 },   { L"SAR", 3.75 },  { L"ZAR", 18.50 },
        { L"THB", 36.80 }, { L"IDR", 16200.0 },{ L"TRY", 32.80 }
    };
}

bool CurrencyConverter::LoadCache() {
    std::ifstream file(CachePath(), std::ios::binary);
    if (!file.is_open()) return false;

    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto parsed = Util::JsonValue::parse(content);
    if (!parsed || !parsed->is_object()) return false;

    std::unique_lock lock(m_mutex);
    if (parsed->contains("rates") && (*parsed)["rates"].is_object()) {
        for (const auto& [code, val] : (*parsed)["rates"].as_object()) {
            if (val.is_number() && val.as_double() > 0.0) {
                m_rates[Util::ToWide(code)] = val.as_double();
            }
        }
    }

    // A cache younger than a day counts as live data.
    if (parsed->contains("updated")) {
        long long updated = (*parsed)["updated"].as_int64(0);
        long long now = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        m_live = (now - updated) < 24 * 3600;
        if (now >= updated && now - updated < 3600) {
            m_lastRefresh = std::chrono::steady_clock::now() - std::chrono::seconds(now - updated);   // fresh enough
        }
    }
    return true;
}

bool CurrencyConverter::SaveCache() {
    Util::JsonValue root(Util::JsonValue::ObjectType{});
    Util::JsonValue ratesObj(Util::JsonValue::ObjectType{});

    {
        std::shared_lock lock(m_mutex);
        for (const auto& [code, val] : m_rates) {
            ratesObj[Util::ToUtf8(code)] = val;
        }
    }
    root["rates"] = ratesObj;
    root["updated"] = static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());

    std::ofstream file(CachePath(), std::ios::binary | std::ios::trunc);
    if (!file.is_open()) return false;

    std::string jsonStr = root.serialize(true);
    file.write(jsonStr.data(), static_cast<std::streamsize>(jsonStr.size()));
    return true;
}

void CurrencyConverter::RefreshIfStale(std::chrono::minutes maxAge) {
    if (m_refreshing) return;
    if (m_lastRefresh == std::chrono::steady_clock::time_point{} ||
        std::chrono::steady_clock::now() - m_lastRefresh > maxAge) {
        RefreshRatesAsync();
    }
}

void CurrencyConverter::RefreshRatesAsync() {
    bool expected = false;
    if (!m_refreshing.compare_exchange_strong(expected, true)) return;
    m_lastRefresh = std::chrono::steady_clock::now();

    std::thread([this]() {
        bool updated = false;

        // Fiat rates
        auto resp = Util::HttpGet(L"https://open.er-api.com/v6/latest/USD", 5000);
        if (resp && resp->statusCode == 200) {
            auto parsed = Util::JsonValue::parse(resp->body);
            if (parsed && parsed->is_object() && parsed->contains("rates") && (*parsed)["rates"].is_object()) {
                std::unique_lock lock(m_mutex);
                for (const auto& [code, val] : (*parsed)["rates"].as_object()) {
                    if (val.is_number() && val.as_double() > 0.0) {
                        m_rates[Util::ToWide(code)] = val.as_double();
                    }
                }
                updated = true;
            }
        }

        // Crypto (USD price -> units per USD)
        auto crypto = Util::HttpGet(L"https://api.coingecko.com/api/v3/simple/price?ids=bitcoin,ethereum&vs_currencies=usd", 5000);
        if (crypto && crypto->statusCode == 200) {
            auto parsed = Util::JsonValue::parse(crypto->body);
            if (parsed && parsed->is_object()) {
                std::unique_lock lock(m_mutex);
                double btc = (*parsed)["bitcoin"]["usd"].as_double(0.0);
                double eth = (*parsed)["ethereum"]["usd"].as_double(0.0);
                if (btc > 0.0) { m_rates[L"BTC"] = 1.0 / btc; updated = true; }
                if (eth > 0.0) { m_rates[L"ETH"] = 1.0 / eth; updated = true; }
            }
        }

        if (updated) {
            {
                std::unique_lock lock(m_mutex);
                m_live = true;
            }
            SaveCache();
        }
        m_refreshing = false;
    }).detach();
}

std::wstring CurrencyConverter::NormalizeCode(std::wstring_view raw) const {
    std::wstring upper = Util::TrimW(raw);
    for (auto& c : upper) c = static_cast<wchar_t>(towupper(c));

    auto it = m_aliases.find(upper);
    if (it != m_aliases.end()) {
        return it->second;
    }
    return upper;
}

std::optional<CurrencyResult> CurrencyConverter::BuildResult(double amount, const std::wstring& fromCode, const std::wstring& toCode) {
    if (fromCode.empty() || toCode.empty() || fromCode == toCode) return std::nullopt;

    std::shared_lock lock(m_mutex);
    auto itFrom = m_rates.find(fromCode);
    auto itTo = m_rates.find(toCode);
    if (itFrom == m_rates.end() || itTo == m_rates.end()) return std::nullopt;

    double exchangeRate = itTo->second / itFrom->second;
    double convertedAmount = amount * exchangeRate;
    // Tiny crypto amounts need more precision than 2 decimals
    int decimals = (std::fabs(convertedAmount) > 0 && std::fabs(convertedAmount) < 1.0) ? 6 : 2;

    CurrencyResult res;
    res.fromAmount = amount;
    res.fromCode = fromCode;
    res.toAmount = convertedAmount;
    res.toCode = toCode;
    res.rate = exchangeRate;
    std::wstring fromAmtStr = (amount == std::floor(amount)) ? Util::FormatNumberWithCommas(amount, 0) : Util::FormatNumberWithCommas(amount, 2);
    res.displayValue = fromAmtStr + L" " + fromCode + L" = " + Util::FormatNumberWithCommas(convertedAmount, decimals) + L" " + toCode;
    res.subtitle = L"1 " + fromCode + L" = " + Util::FormatNumberWithCommas(exchangeRate, exchangeRate < 1.0 ? 6 : 4) + L" " + toCode +
                   (m_live ? L" • Enter to copy" : L" • offline rates • Enter to copy");
    lock.unlock();
    RefreshIfStale();   // someone uses currencies: keep the rates fresh (in the background)
    return res;
}

std::wstring CurrencyConverter::HomeCode() {
    // Settings > Search > Your currency, else the one Windows' region uses
    std::wstring code = ConfigManager::Instance().GetConfig().homeCurrency;
    if (code.empty()) {
        wchar_t buf[16] = {};
        if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SINTLSYMBOL, buf, 16) > 0) code = buf;
    }
    for (auto& c : code) c = static_cast<wchar_t>(towupper(c));
    return code.size() == 3 ? code : L"USD";
}

std::optional<CurrencyResult> CurrencyConverter::Convert(std::wstring_view input) {
    std::wstring text = Util::TrimW(input);
    if (text.empty()) return std::nullopt;

    std::wstring cleaned = StripThousandsSeparators(text);

    // Pattern 1: symbol prefix - "$50 in eur", "€100 to inr", "£20 = usd"
    std::wstring symStr(1, cleaned[0]);
    auto symIt = m_aliases.find(symStr);
    if (symIt != m_aliases.end()) {
        size_t numStart = 1;
        while (numStart < cleaned.size() && iswspace(cleaned[numStart])) numStart++;
        size_t numEnd = numStart;
        while (numEnd < cleaned.size() && (iswdigit(cleaned[numEnd]) || cleaned[numEnd] == L'.')) numEnd++;

        double amount = 0.0;
        if (numEnd > numStart && ParseDouble(cleaned.substr(numStart, numEnd - numStart), amount)) {
            std::wstring rest = Util::TrimW(cleaned.substr(numEnd));
            std::wstring targetCode;
            if (Util::StartsWithW(rest, L"in ") || Util::StartsWithW(rest, L"to ")) {
                targetCode = Util::TrimW(rest.substr(3));
            } else if (Util::StartsWithW(rest, L"= ")) {
                targetCode = Util::TrimW(rest.substr(2));
            }
            if (!targetCode.empty()) {
                if (auto res = BuildResult(amount, symIt->second, NormalizeCode(targetCode))) return res;
            } else if (rest.empty()) {
                if (auto res = BuildResult(amount, symIt->second, HomeCode())) return res;   // "$50" alone
            }
        }
    }

    // Pattern 2: "100 usd to inr", "100 usd inr", "100usd to inr"
    std::vector<std::wstring> tokens;
    for (const auto& raw : Util::SplitW(cleaned, L' ')) {
        auto tr = Util::TrimW(raw);
        if (tr.empty()) continue;

        // Split attached digits and letters ("100usd" -> "100", "usd")
        size_t splitIdx = 0;
        while (splitIdx < tr.size() && (iswdigit(tr[splitIdx]) || tr[splitIdx] == L'.')) splitIdx++;
        if (splitIdx > 0 && splitIdx < tr.size() && iswalpha(tr[splitIdx])) {
            tokens.push_back(tr.substr(0, splitIdx));
            tokens.push_back(tr.substr(splitIdx));
        } else {
            tokens.push_back(tr);
        }
    }

    double amount = 0.0;
    if (tokens.size() == 4) {
        std::wstring sep = Util::ToLowerW(tokens[2]);
        if ((sep == L"to" || sep == L"in" || sep == L"into" || sep == L"=" || sep == L"->" || sep == L"as") &&
            ParseDouble(tokens[0], amount)) {
            return BuildResult(amount, NormalizeCode(tokens[1]), NormalizeCode(tokens[3]));
        }
    } else if (tokens.size() == 3 && ParseDouble(tokens[0], amount)) {
        return BuildResult(amount, NormalizeCode(tokens[1]), NormalizeCode(tokens[2]));
    } else if (tokens.size() == 2 && ParseDouble(tokens[0], amount)) {
        return BuildResult(amount, NormalizeCode(tokens[1]), HomeCode());   // "100 usd" alone: into your currency
    }

    return std::nullopt;
}

} // namespace Wincast::Engine
