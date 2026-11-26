# Wincast's MSIX package

`make-msix.ps1` turns `build\Release` into `packaging\out\Wincast_<version>_x64.msix` (run `build.bat` first).

```powershell
.\packaging\make-msix.ps1            # package only (unsigned)
.\packaging\make-msix.ps1 -Register  # also register the layout for a test run (needs Developer Mode, no certificate)
```

- **Identity:** `-IdentityName` and `-Publisher` default to dev placeholders (`Wincast.Dev`, `CN=Wincast Dev`). Store
  builds use the values from the Partner Center name reservation; the Store signs the package itself.
- **Logos:** `make-assets.ps1` makes every size from `packaging\logo.png`. Without one it draws a placeholder
  "W" square, which must not ship.
- **Start with Windows:** a `StartupTask` on the main app entry (off until the user turns it on in the welcome or
  Settings > General). A StartupTask can't pass arguments, so it runs `WincastStart.exe`, which starts
  `Wincast.exe --hidden`. (Windows only lets an app switch its own entry's tasks: a task on a separate hidden entry
  couldn't be turned on from Wincast, found in the first test run.) Wincast switches it through
  `WincastOcr.exe --startup on|off|query` (the WinRT StartupTask API), so the launcher itself stays free of WinRT.
- **Alias:** `wincast.exe` is on the PATH while the package is installed; Settings > AI > Copy setup gives MCP clients
  `wincast.exe --mcp` instead of the versioned install folder.
- **Settings and data:** `%APPDATA%\Wincast` and `%LOCALAPPDATA%\Wincast` as for a script install; nothing is written
  beside the exe (the package folder is read-only). The single-instance lock uses the package family name.
- **Not in the package yet:** the File Explorer right-click menu (its registry entries would stay inside the package;
  it needs a `desktop4:FileExplorerContextMenus` COM handler).

## Test run (the R4 spike)

A registered test package and an `install.ps1` copy both answer the Windows key: quit the installed copy first
(tray icon > Quit), and remove the test package afterwards with `Get-AppxPackage *Wincast* | Remove-AppxPackage`.

Check, one by one:

1. Opens from Start; the welcome shows (fresh settings) or doesn't (existing `%APPDATA%\Wincast\config.json`).
2. Windows-key tap, Alt+Space, the feature shortcuts, window snapping.
3. Start with Windows: turn it on in the welcome, sign out and in (and once after a real restart): Wincast starts
   hidden. Turn it off in Windows Settings > Apps > Startup: Settings > General says so.
4. Screen text (Alt+Shift+T), app icons, `find <words>` (the helper processes start from the package).
5. AI command line (Settings > AI > Command line on): a `run_command` in a chat runs at low integrity
   (LocalLow sits under the package's virtualized AppData).
6. Ollama auto-start, and a Node connector (child processes inside the package).
7. `wincast.exe --mcp` through the alias from Claude Code.
8. Clipboard history, reading other apps through UI Automation, an API key saved and read back (`keys.dat`).
9. The game controller: connect card, pointer, Settings > Controller.
10. Uninstall (Remove-AppxPackage) leaves no task, alias or Start entry behind.
