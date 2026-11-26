param([string]$Mode = "summarize", [string]$Tag = "f1", [string]$Question = "", [int]$WaitSeconds = 9)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W36 {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
}
"@
$sp  = Split-Path -Parent $MyInvocation.MyCommand.Path
$proj = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exe = "$proj\build\Release\Wincast.exe"
$file = "$sp\e2e_long.txt"
function FgTitle() { $sb = New-Object System.Text.StringBuilder 256; [void][W36]::GetWindowText([W36]::GetForegroundWindow(), $sb, 256); return $sb.ToString() }
function Shot($name) {
  $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
  $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($b.Left, $b.Top, 0, 0, $bmp.Size)
  $bmp.Save("$sp\$name.png", [System.Drawing.Imaging.ImageFormat]::Png)
  $g.Dispose(); $bmp.Dispose()
}
function Stop-Test { Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force }

if (-not (Test-Path $file)) { "missing $file"; exit 1 }
Stop-Test; Start-Sleep -Milliseconds 400
[void](Start-Process $exe -ArgumentList '--hidden','--no-hook')
Start-Sleep -Seconds 2
# exactly what the Explorer menu entry runs
[void](Start-Process $exe -ArgumentList '--ai-file', "`"$file`"", $Mode)
for ($i = 0; $i -lt 60; $i++) { if ((FgTitle) -eq "Wincast") { break }; Start-Sleep -Milliseconds 100 }
if ((FgTitle) -ne "Wincast") { "ABORT: Wincast didn't come to the front (foreground '" + (FgTitle) + "')"; Stop-Test; exit 2 }
"Wincast opened for the file ($Mode)"
Shot "file_${Tag}_0"
"fg right after open: " + (FgTitle)
Start-Sleep -Seconds 2
"fg 2 s later: " + (FgTitle)
Shot "file_${Tag}_1"
if ($Question -ne "") {
  if ((FgTitle) -ne "Wincast") { "ABORT: focus left Wincast"; Stop-Test; exit 2 }
  [System.Windows.Forms.SendKeys]::SendWait($Question)
  Start-Sleep -Milliseconds 300
  if ((FgTitle) -ne "Wincast") { "ABORT: focus left Wincast"; Stop-Test; exit 2 }
  [System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
}
for ($w = 0; $w -lt $WaitSeconds; $w++) { Start-Sleep -Seconds 1; if ((FgTitle) -ne "Wincast") { "focus left Wincast after $($w + 1) s -> now '" + (FgTitle) + "'"; break } }
Shot "file_${Tag}_2"
"foreground at end: " + (FgTitle)
Stop-Test
