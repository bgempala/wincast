@echo off
if exist "build\Release\Wincast.exe" (
    start "" "build\Release\Wincast.exe" --show
) else if exist "build\Debug\Wincast.exe" (
    start "" "build\Debug\Wincast.exe" --show
) else (
    echo Wincast.exe not found. Run build.bat first.
)
