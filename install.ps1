# Wincast Installer Script
$ErrorActionPreference = "Stop"

$installDir = "$env:LOCALAPPDATA\Programs\Wincast"
$binSource = "$PSScriptRoot\build\Release\Wincast.exe"
$ocrSource = "$PSScriptRoot\build\Release\WincastOcr.exe"   # reads text on screen; runs only while it works

Write-Host "==========================================" -ForegroundColor Cyan
Write-Host "         Installing Wincast               " -ForegroundColor Cyan
Write-Host "==========================================" -ForegroundColor Cyan

foreach ($f in $binSource, $ocrSource) {
    if (-not (Test-Path $f)) { throw "$f not found. Run build.bat first." }
}

# 1. Stop the installed copy (only that one: a copy running from build\ is left alone)
$running = Get-Process -Name "Wincast", "WincastOcr" -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and $_.Path.StartsWith("$installDir\", [StringComparison]::OrdinalIgnoreCase) }
if ($running) {
    Write-Host "Stopping running Wincast instance..." -ForegroundColor Yellow
    $running | Stop-Process -Force
    Start-Sleep -Milliseconds 500
}

# 2. Create destination directory
if (-not (Test-Path $installDir)) {
    New-Item -ItemType Directory -Path $installDir -Force | Out-Null
}

# 3. Copy the binaries. Settings live in %APPDATA%\Wincast (Wincast moves an older config.json from here once).
Write-Host "Copying files to: $installDir" -ForegroundColor Green
Copy-Item -Path $binSource -Destination "$installDir\Wincast.exe" -Force
Copy-Item -Path $ocrSource -Destination "$installDir\WincastOcr.exe" -Force
Remove-Item "$installDir\portable.txt" -ErrorAction SilentlyContinue   # an installed copy is never portable

# 4. Create Start Menu shortcut
$startMenuPath = "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\Wincast.lnk"
$wsh = New-Object -ComObject WScript.Shell
$shortcut = $wsh.CreateShortcut($startMenuPath)
$shortcut.TargetPath = "$installDir\Wincast.exe"
$shortcut.WorkingDirectory = $installDir
$shortcut.Description = "Wincast - keyboard launcher for Windows"
$shortcut.Save()
Write-Host "Created Start Menu shortcut: $startMenuPath" -ForegroundColor Green

# 5. Start at every sign-in (in --hidden mode) through a Task Scheduler logon task.
# The HKCU Run key used before is best-effort: Explorer skipped Wincast's entry silently on many sign-ins (valid and
# enabled, nothing in any log). The Task Scheduler service starts logon tasks itself, without Explorer.
$runKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
$taskName = "Wincast"
$me = [System.Security.Principal.WindowsIdentity]::GetCurrent().Name
try {
    $action = New-ScheduledTaskAction -Execute "$installDir\Wincast.exe" -Argument "--hidden" -WorkingDirectory $installDir
    $trigger = New-ScheduledTaskTrigger -AtLogOn -User $me
    $principal = New-ScheduledTaskPrincipal -UserId $me -LogonType Interactive -RunLevel Limited
    # Priority 4 = normal: the Task Scheduler default (7) runs the launcher at below-normal CPU, I/O and memory priority.
    # No time limit (a launcher runs all day), runs on battery, and catches up if the sign-in trigger was missed.
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable `
        -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew -Priority 4 `
        -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1)
    Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings `
        -Description "Starts Wincast in the background when you sign in." -Force | Out-Null
    Remove-ItemProperty -Path $runKey -Name "Wincast" -ErrorAction SilentlyContinue   # one start-up path, not two
    Write-Host "Registered auto-start at every sign-in (Task Scheduler task '$taskName', --hidden mode)." -ForegroundColor Green
} catch {
    # Fallback: the Run key is better than nothing
    Set-ItemProperty -Path $runKey -Name "Wincast" -Value "`"$installDir\Wincast.exe`" --hidden"
    Write-Host "Couldn't create the sign-in task ($($_.Exception.Message)); used the Run key instead." -ForegroundColor Yellow
}

# 6. Create uninstaller
$uninstallContent = @"
@echo off
echo ==========================================
echo        Uninstalling Wincast...
echo ==========================================
if exist "$installDir\Wincast.exe" "$installDir\Wincast.exe" --uninstall-shell
powershell -NoProfile -Command "Get-Process Wincast,WincastOcr -ErrorAction SilentlyContinue | Where-Object { `$_.Path -like '$installDir\*' } | Stop-Process -Force"
reg delete "HKCU\Software\Microsoft\Windows\CurrentVersion\Run" /v "Wincast" /f 2>nul
schtasks /Delete /TN "Wincast" /F >nul 2>nul
del /f /q "%APPDATA%\Microsoft\Windows\Start Menu\Programs\Wincast.lnk" 2>nul
echo Removing installed files...
rmdir /s /q "%LOCALAPPDATA%\Wincast" 2>nul
echo Your settings and history in %APPDATA%\Wincast were kept. Delete that folder to remove them too.
echo Wincast has been uninstalled successfully.
pause
rmdir /s /q "$installDir" 2>nul & exit /b
"@
Set-Content -Path "$installDir\uninstall.bat" -Value $uninstallContent
Set-Content -Path "$PSScriptRoot\uninstall.bat" -Value $uninstallContent

# 7. Start Wincast immediately, through the sign-in task when there is one: a process started by this script belongs to
# whatever runs the script (a terminal, an IDE, an automation tool) and can end with it; the task's copy doesn't.
Write-Host "Starting Wincast..." -ForegroundColor Cyan
$started = $false
if (Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue) {
    try { Start-ScheduledTask -TaskName $taskName; $started = $true } catch { }
}
if (-not $started) { Start-Process -FilePath "$installDir\Wincast.exe" -ArgumentList "--hidden" }

Write-Host "==========================================" -ForegroundColor Cyan
Write-Host "   Wincast Installed Successfully!        " -ForegroundColor Green
Write-Host "==========================================" -ForegroundColor Cyan
Write-Host "Activation: Tap your Windows key (settings: type wincast, or edit %APPDATA%\Wincast\config.json)"
Write-Host "Features active:"
Write-Host " - Tap Win key: Opens Wincast palette"
Write-Host " - Alt+Win+Arrows / C: Window Snapping"
Write-Host " - Inline Math & Currency conversions"
Write-Host " - File & Start Menu search"
Write-Host " - /ai <prompt> for Ollama local AI chat (it can also work inside other apps)"
Write-Host " - Alt+Shift+W: Writing tools on selected text in any app (rewrite, summarize, translate...)"
Write-Host " - Alt+Shift+T: Read text on screen (drag a box, then copy, translate or explain it)"
Write-Host " - Ctrl+Alt+J in an Open/Save dialog: jump to a folder open in File Explorer"
Write-Host " - Type a setting or system action: bluetooth, wifi, lock, restart, empty recycle bin..."
Write-Host " - find <words>: search inside documents (Windows Search index)"
Write-Host " - Search for wincast to open Settings: custom global shortcuts, theme, AI and more"
Write-Host "Shortcuts already taken by another program get a free alternative; Settings shows which."
