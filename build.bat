@echo off
setlocal

echo ========================================================
echo               Building Wincast (C++20)
echo ========================================================

rem Find any Visual Studio 2022 or newer (or Build Tools) with the C++ workload, wherever it is installed
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :no_vs
set "VSINSTALL="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL goto :no_vs

call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :vcvars_fail

if not exist build mkdir build
cd build

rem No -G: CMake uses the newest Visual Studio it finds; an existing build folder keeps the one it was made with
cmake .. -A x64
if errorlevel 1 goto :cmake_fail

cmake --build . --config Release
if errorlevel 1 goto :build_fail

rem Dev builds are portable: their config.json stays beside the exe, apart from the installed copy's settings
if not exist Release\portable.txt echo This build keeps config.json beside the exe. Delete this file to use %%APPDATA%%\Wincast instead.> Release\portable.txt
if not exist Release\config.json copy ..\config.example.json Release\config.json >nul 2>&1

echo.
echo ========================================================
echo              Build Completed Successfully!
echo ========================================================
echo Output: build\Release\Wincast.exe
echo Tests:  build\Release\wincast_tests.exe
echo.

cd ..
exit /b 0

:no_vs
echo [ERROR] Visual Studio 2022 or newer with "Desktop development with C++" was not found.
exit /b 1

:vcvars_fail
echo [ERROR] Failed to initialize the Visual Studio build environment.
exit /b 1

:cmake_fail
echo [ERROR] CMake configuration failed.
cd ..
exit /b 1

:build_fail
echo [ERROR] Build failed.
cd ..
exit /b 1
