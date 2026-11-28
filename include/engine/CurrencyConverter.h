#pragma once

#include <string>
#include <string_view>
#include <map>
#include <optional>
#include <shared_mutex>
#include <atomic>
#include <chrono>

namespace Wincast::Engine {

struct CurrencyResult {
    double fromAmount = 0.0;
    std::wstring fromCode;
    double toAmount = 0.0;
    std::wstring toCode;
    double rate = 0.0;
    std::wstring displayValue; // e.g. "100 USD = 8,350.00 INR"
    std::wstring subtitle;     // e.g. "1 USD = 83.50 INR • Enter to copy"
};

class CurrencyConverter {
public:
    static CurrencyConverter& Instance();

    void Initialize();
    void RefreshRatesAsync();
    void RefreshIfStale(std::chrono::minutes maxAge = std::chrono::minutes(60));

    std::optional<CurrencyResult> Convert(std::wstring_view input);

    bool LoadCache();
    bool SaveCache();

    // Your currency (Settings > Search), else the region's: "100 usd" alone converts into it
    static std::wstring HomeCode();

private:
    CurrencyConverter();
    void LoadDefaults();

    std::wstring NormalizeCode(std::wstring_view raw) const;
    std::optional<CurrencyResult> BuildResult(double amount, const std::wstring& fromCode, const std::wstring& toCode);

    std::map<std::wstring, double> m_rates; // Base USD = 1.0
    std::map<std::wstring, std::wstring> m_aliases;
    mutable std::shared_mutex m_mutex;
    bool m_initialized = false;
    bool m_live = false;                 // true once rates were refreshed from the network (or a fresh cache)
    std::atomic<bool> m_refreshing{false};
    std::chrono::steady_clock::time_point m_lastRefresh{};
};

} // namespace Wincast::Engine
