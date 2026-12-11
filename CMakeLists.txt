cmake_minimum_required(VERSION 3.20)
project(Wincast LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4 /permissive- /Zc:__cplusplus /utf-8 /DNOMINMAX /DWIN32_LEAN_AND_MEAN)

    # The Visual C++ runtime is built into each exe; only the Universal CRT (part of Windows 10/11, kept current by
    # Windows Update) stays a DLL. The Store package ships no runtime of its own, so Wincast used whatever msvcp140.dll
    # Windows had: on the Store's test laptop an old 14.24 copy, and our newer build crashed inside it at launch
    # (certification of submission 5, Dec 2026). A PC without that DLL couldn't start Wincast at all.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_link_options($<IF:$<CONFIG:Debug>,/NODEFAULTLIB:libucrtd.lib,/NODEFAULTLIB:libucrt.lib>
                     $<IF:$<CONFIG:Debug>,/DEFAULTLIB:ucrtd.lib,/DEFAULTLIB:ucrt.lib>)

    # Release: whole-program optimisation and removal of unused / duplicate code.
    add_compile_options($<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gy>)
    add_link_options($<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)

    # Release: separate debug symbols (PDB files, kept with each release to read crash reports; the .exe itself
    # stays the same size) and the exploit mitigations Windows expects from a public app: Control Flow Guard and
    # CET shadow stacks.
    add_compile_options($<$<CONFIG:Release>:/Zi> /guard:cf)
    add_link_options($<$<CONFIG:Release>:/DEBUG:FULL> /guard:cf /CETCOMPAT)
endif()

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

# One version number for everything: read from include/Version.h
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/include/Version.h _ver REGEX "#define WINCAST_VERSION_(MAJOR|MINOR|PATCH|BUILD) ")
foreach(_part MAJOR MINOR PATCH BUILD)
    string(REGEX REPLACE ".*#define WINCAST_VERSION_${_part} ([0-9]+).*" "\\1" WINCAST_VERSION_${_part} "${_ver}")
endforeach()
set(WINCAST_VERSION "${WINCAST_VERSION_MAJOR}.${WINCAST_VERSION_MINOR}.${WINCAST_VERSION_PATCH}.${WINCAST_VERSION_BUILD}")
configure_file(src/res/Wincast.manifest.in ${CMAKE_CURRENT_BINARY_DIR}/Wincast.manifest @ONLY)

set(COMMON_SOURCES
    src/Config.cpp
    src/SettingsSchema.cpp
    src/ui/Themes.cpp
    src/ui/Snow.cpp
    src/engine/Calculator.cpp
    src/engine/Units.cpp
    src/engine/Emoji.cpp
    src/engine/ResultGroups.cpp
    src/engine/CurrencyConverter.cpp
    src/engine/WebSearch.cpp
    src/engine/WindowManager.cpp
    src/engine/AppScanner.cpp
    src/engine/EverythingIPC.cpp
    src/engine/SearchEngine.cpp
    src/engine/OllamaClient.cpp
    src/engine/RoundLog.cpp
    src/engine/Harness.cpp
    src/engine/WebRead.cpp
    src/engine/HeadlessBrowser.cpp
    src/engine/WorldTime.cpp
    src/engine/AiActions.cpp
    src/engine/UsageStore.cpp
    src/engine/SearchHistory.cpp
    src/engine/Automation.cpp
    src/engine/IconCache.cpp
    src/engine/AiAgent.cpp
    src/engine/AiTools.cpp
    src/engine/StepCheck.cpp
    src/engine/FileOps.cpp
    src/engine/MediaProbe.cpp
    src/engine/CloudAi.cpp
    src/engine/SecretStore.cpp
    src/engine/McpServer.cpp
    src/engine/ClaudeCodeBridge.cpp
    src/engine/ClipboardHistory.cpp
    src/engine/McpClient.cpp
    src/engine/Sandbox.cpp
    src/engine/Workspace.cpp
    src/engine/ProjectRun.cpp
    src/engine/Checkpoints.cpp
    src/engine/Guardian.cpp
    src/engine/CodeTools.cpp
    src/engine/ChatStore.cpp
    src/engine/SystemInfo.cpp
    src/engine/Media.cpp
    src/engine/Timers.cpp
    src/engine/ScreenCapture.cpp
    src/engine/ScreenBorrow.cpp
    src/engine/Permissions.cpp
    src/engine/FolderJump.cpp
    src/engine/Ocr.cpp
    src/engine/Snippets.cpp
    src/engine/Skills.cpp
    src/engine/ShellIntegration.cpp
    src/engine/SystemCommands.cpp
    src/engine/WindowsSearch.cpp
    src/engine/TextTools.cpp
    src/engine/Speech.cpp
    src/engine/TextAccess.cpp
    src/engine/Feedback.cpp
    src/engine/PadInput.cpp
    src/engine/PadProfiles.cpp
    src/engine/Wheel.cpp
    src/engine/ActionRunner.cpp
    src/engine/PadSession.cpp
    src/engine/GameDetect.cpp
    src/engine/Actions.cpp
    src/engine/PadEngine.cpp
    src/engine/PadMacros.cpp
    src/engine/PadHop.cpp
    src/engine/PadLayoutAi.cpp
    src/engine/AppShortcuts.cpp
    src/engine/AppKnowledge.cpp
    src/engine/PadHaptics.cpp
    src/engine/PadKeyboard.cpp
    src/engine/PadHid.cpp
    src/hotkey/KeyboardHook.cpp
    src/hotkey/HotkeyManager.cpp
    src/hotkey/HotkeyRules.cpp
    src/hotkey/WheelHold.cpp
    src/utils/StringUtil.cpp
    src/utils/JsonUtil.cpp
    src/utils/HttpUtil.cpp
    src/utils/PathUtil.cpp
    src/utils/AutoStart.cpp
    src/utils/FileDrag.cpp
    src/utils/TextInput.cpp
    src/utils/Log.cpp
    src/utils/CrashReport.cpp
)

set(UI_SOURCES
    src/App.cpp
    src/ui/SnipOverlay.cpp
    src/ui/Renderer.cpp
    src/ui/RendererTour.cpp
    src/ui/RendererSnow.cpp
    src/ui/Tour.cpp
    src/ui/MainWindow.cpp
    src/ui/SettingsController.cpp
    src/ui/SettingsPages.cpp
    src/ui/PadVisuals.cpp
    src/ui/PadOverlay.cpp
    src/ui/TaskCard.cpp
    src/ui/DesktopWheel.cpp
    src/ui/Accessibility.cpp
)

set(WIN32_LIBS
    sapi
    d2d1
    dwrite
    dwmapi
    winhttp
    shcore
    shell32
    shlwapi
    ole32
    oleaut32
    user32
    gdi32
    advapi32
    windowscodecs
)

# Main Application Executable (WIN32 GUI)
# Version info + manifest: unlabelled programs that hook the keyboard get flagged by antivirus scanners
add_executable(Wincast WIN32 src/main.cpp ${COMMON_SOURCES} ${UI_SOURCES}
    src/res/Wincast.rc ${CMAKE_CURRENT_BINARY_DIR}/Wincast.manifest)
target_link_libraries(Wincast PRIVATE ${WIN32_LIBS})

# Text recognition helper: its own small program so the Windows Runtime libraries it needs never load into the launcher
add_executable(WincastOcr src/helpers/ocr_helper.cpp src/res/WincastOcr.rc)
# The Store package's sign-in starter (runs Wincast.exe --hidden; see start_stub.cpp)
add_executable(WincastStart WIN32 src/helpers/start_stub.cpp src/res/WincastStart.rc)
target_link_libraries(WincastOcr PRIVATE windowsapp)

# Unit and Regression Test Suite (Console)
add_executable(wincast_tests tests/test_main.cpp tests/test_permissions.cpp src/ui/SettingsController.cpp src/ui/SettingsPages.cpp src/ui/Tour.cpp src/ui/PadVisuals.cpp ${COMMON_SOURCES})
target_link_libraries(wincast_tests PRIVATE ${WIN32_LIBS})

# AI evaluation: runs sample requests against the installed Ollama model (needs Ollama running)
add_executable(wincast_eval tests/ai_eval.cpp ${COMMON_SOURCES})
target_link_libraries(wincast_eval PRIVATE ${WIN32_LIBS})

# AI scenario benchmark: realistic requests for every AI feature, scored per category (needs Ollama running)
add_executable(wincast_bench tests/ai_bench.cpp ${COMMON_SOURCES})
target_link_libraries(wincast_bench PRIVATE ${WIN32_LIBS})

# Offscreen screenshots of every screen in both themes (checks the look without opening the window)
add_executable(wincast_snap tests/snap_main.cpp src/ui/Renderer.cpp src/ui/RendererTour.cpp src/ui/RendererSnow.cpp src/ui/Tour.cpp src/ui/SettingsController.cpp src/ui/SettingsPages.cpp src/ui/PadVisuals.cpp src/ui/PadOverlay.cpp ${COMMON_SOURCES})
target_link_libraries(wincast_snap PRIVATE ${WIN32_LIBS} windowscodecs)
add_executable(wincast_film tests/film_main.cpp src/ui/Renderer.cpp src/ui/RendererTour.cpp src/ui/RendererSnow.cpp src/ui/Tour.cpp src/ui/SettingsController.cpp src/ui/SettingsPages.cpp src/ui/PadVisuals.cpp src/ui/PadOverlay.cpp ${COMMON_SOURCES})
target_link_libraries(wincast_film PRIVATE ${WIN32_LIBS} windowscodecs)

# Shortcut probe: runs the real shortcut readers on every open app window and checks every built-in shortcut (read-only)
add_executable(wincast_shortcut_probe tests/shortcut_probe.cpp ${COMMON_SOURCES})
target_link_libraries(wincast_shortcut_probe PRIVATE ${WIN32_LIBS})

# Background probe: what Chromium, Edge and WebView2 pages do through UI Automation while covered (its own windows only)
add_executable(wincast_background_probe tests/background_probe.cpp)
target_link_libraries(wincast_background_probe PRIVATE ${WIN32_LIBS})

# Post-Enter probe (0.9.4): does Enter posted to a window (no real input, no focus change) work? Its own windows only
add_executable(wincast_postenter_probe tests/postenter_probe.cpp)
target_link_libraries(wincast_postenter_probe PRIVATE ${WIN32_LIBS})

# App-driving bench: Wincast's real click / type tools (no model) against test windows of its own that imitate hard cases
# (names in child elements, near-duplicates, scrolled-away rows, lists that change, labelled boxes, covered and drawn windows)
add_executable(wincast_app_bench tests/app_bench.cpp ${COMMON_SOURCES})
target_link_libraries(wincast_app_bench PRIVATE ${WIN32_LIBS} uiautomationcore comctl32)

enable_testing()
add_test(NAME wincast_tests COMMAND wincast_tests)
