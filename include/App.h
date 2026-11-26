#pragma once

#include <windows.h>
#include <string>

namespace Wincast {

struct AppOptions {
    bool startHidden = false; // --hidden : stay in the background until the activation key is pressed
    bool noHook = false;      // --no-hook: don't install the global Win-key hook (development / testing)
    std::wstring aiFile;      // --ai-file "<path>" <summarize|ask> : from the File Explorer right-click menu
    std::wstring aiMode = L"summarize";
};

class App {
public:
    static App& Instance();

    bool Initialize(HINSTANCE hInstance, const AppOptions& options);
    int Run();
    void Shutdown();
    // Initialize() returned false because this copy of Wincast is already running (not because something failed)
    bool AlreadyRunning() const { return m_alreadyRunning; }

private:
    App();
    ~App();

    HANDLE m_hMutex = nullptr;
    bool m_alreadyRunning = false;
    HINSTANCE m_hInstance = nullptr;
    bool m_initialized = false;
};

} // namespace Wincast
