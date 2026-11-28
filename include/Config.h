#pragma once

#include "Types.h"
#include <map>
#include <string>

namespace Wincast {

struct WebEngine {
    std::wstring prefix;
    std::wstring name;
    std::wstring urlTemplate;
};

class ConfigManager {
public:
    static ConfigManager& Instance();

    bool Load();
    bool Save();

    const AppConfig& GetConfig() const { return m_config; }
    AppConfig& GetMutableConfig() { return m_config; }

    const std::map<std::wstring, WebEngine>& GetWebEngines() const { return m_webEngines; }
    void AddOrUpdateWebEngine(const WebEngine& engine);
    void RemoveWebEngine(const std::wstring& prefix);

    std::wstring GetConfigFilePath() const;

private:
    ConfigManager();
    void SetDefaults();

    AppConfig m_config;
    std::map<std::wstring, WebEngine> m_webEngines;
};

} // namespace Wincast
