param([string]$Queries = "bluetooth", [string]$Tag = "s1", [switch]$EnterOnce)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W33 {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
}
"@
$sp  = Split-Path -Parent $MyInvocation.MyCommand.Path
$proj = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exe = "$proj\build\Release\Wincast.exe"
function FgTitle() { $sb = New-Object System.Text.StringBuilder 256; [void][W33]::GetWindowText([W33]::GetForegroundWindow(), $sb, 256); return $sb.ToString() }
function Shot($name) {
  $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
  $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($b.Left, $b.Top, 0, 0, $bmp.Size)
  $bmp.Save("$sp\$name.png", [System.Drawing.Imaging.ImageFormat]::Png)
  $g.Dispose(); $bmp.Dispose()
}
function Stop-Test { Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force }
function WaitFg($title, $seconds) { for ($i = 0; $i -lt ($seconds * 10); $i++) { if ((FgTitle) -eq $title) { return $true }; Start-Sleep -Milliseconds 100 }; return $false }

Stop-Test
Start-Sleep -Milliseconds 400
[void](Start-Process $exe -ArgumentList '--hidden','--no-hook' -PassThru)
Start-Sleep -Seconds 2
[void](Start-Process $exe)           # a second launch toggles the running one open
if (-not (WaitFg "Wincast" 5)) { "ABORT: Wincast didn't come to the front (foreground '" + (FgTitle) + "')"; Stop-Test; exit 2 }
$i = 0
foreach ($q in ($Queries -split "\|")) {
  $i++
  if ((FgTitle) -ne "Wincast") { "ABORT: focus left Wincast"; Stop-Test; exit 2 }
  [System.Windows.Forms.SendKeys]::SendWait("^a{BACKSPACE}")
  [System.Windows.Forms.SendKeys]::SendWait($q)
  Start-Sleep -Milliseconds 900
  Shot "search_${Tag}_$i"
}
if ($EnterOnce -and (FgTitle) -eq "Wincast") {
  [System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
  Start-Sleep -Milliseconds 600
  Shot "search_${Tag}_enter"
  [System.Windows.Forms.SendKeys]::SendWait("{ESC}")
}
Stop-Test
"done"
