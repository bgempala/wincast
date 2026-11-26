param([string]$Queries = "readme", [string]$Tag = "m1", [string]$ExePath = "")
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W34 {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
}
"@
$proj = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exe = if ($ExePath) { $ExePath } else { "$proj\build\Release\Wincast.exe" }
function FgTitle() { $sb = New-Object System.Text.StringBuilder 256; [void][W34]::GetWindowText([W34]::GetForegroundWindow(), $sb, 256); return $sb.ToString() }
function Stop-Test { Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force }
function WaitFg($title, $seconds) { for ($i = 0; $i -lt ($seconds * 10); $i++) { if ((FgTitle) -eq $title) { return $true }; Start-Sleep -Milliseconds 100 }; return $false }
function Mem($label) {
  $p = Get-Process Wincast | Where-Object { $_.Path -eq $exe } | Select-Object -First 1
  $p.Refresh()
  "{0,-34} private {1,6:N1} MB   working set {2,6:N1} MB   threads {3,3}   handles {4,4}" -f $label, ($p.PrivateMemorySize64/1MB), ($p.WorkingSet64/1MB), $p.Threads.Count, $p.HandleCount
}

Stop-Test; Start-Sleep -Milliseconds 400
[void](Start-Process $exe -ArgumentList '--hidden','--no-hook')
Start-Sleep -Seconds 3
Mem "idle, hidden"
[void](Start-Process $exe)
if (-not (WaitFg "Wincast" 5)) { "ABORT: Wincast didn't come to the front (foreground '" + (FgTitle) + "')"; Stop-Test; exit 2 }
Start-Sleep -Milliseconds 400
Mem "window open, nothing typed"
foreach ($q in ($Queries -split "\|")) {
  if ((FgTitle) -ne "Wincast") { "ABORT: focus left Wincast"; Stop-Test; exit 2 }
  [System.Windows.Forms.SendKeys]::SendWait("^a{BACKSPACE}")
  [System.Windows.Forms.SendKeys]::SendWait($q)
  Start-Sleep -Milliseconds 1500
  Mem ("after searching '" + $q + "'")
}
[System.Windows.Forms.SendKeys]::SendWait("{ESC}")
Start-Sleep -Milliseconds 300
[System.Windows.Forms.SendKeys]::SendWait("{ESC}")
Start-Sleep -Seconds 2
Mem "hidden again (+2 s)"
Start-Sleep -Seconds 20
Mem "hidden again (+22 s)"
Stop-Test
