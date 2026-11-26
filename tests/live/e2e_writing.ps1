param([string]$Menu = "grammar", [string]$Tag = "grammar", [switch]$Replace, [switch]$Long)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W32 {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
}
"@
$sp  = Split-Path -Parent $MyInvocation.MyCommand.Path
$proj = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exe = "$proj\build\Release\Wincast.exe"

function Shot($name) {
  $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
  $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($b.Left, $b.Top, 0, 0, $bmp.Size)
  $path = "$sp\$name.png"
  $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
  $g.Dispose(); $bmp.Dispose()
  return $path
}
function FgTitle() { $sb = New-Object System.Text.StringBuilder 256; [void][W32]::GetWindowText([W32]::GetForegroundWindow(), $sb, 256); return $sb.ToString() }

Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force
Start-Sleep -Milliseconds 500

$note = "$sp\e2e_$Tag.txt"
if ($Long) {
  $paras = @(
    "The city council met on Monday to discuss the new bicycle lane proposal. Supporters argued that dedicated lanes reduce accidents and encourage commuting without cars. Opponents worried about lost parking spaces near the market and the cost of repainting several major roads.",
    "A local bakery owner explained that most of her customers drive in from nearby villages, so removing parking could hurt sales. She asked the council to consider a trial period before any permanent changes were made to the street layout.",
    "An engineer from the transport office presented data from two similar towns. In both cases, cycling increased by about forty percent within a year, while car traffic dropped slightly. Accidents involving cyclists fell by a third after protected lanes were built.",
    "Several parents spoke about the dangers of the current road near the primary school. One father described how his daughter was nearly hit last spring while cycling to class, and he urged the council to act before someone was seriously hurt.",
    "The mayor suggested a compromise: build the lanes on the two busiest roads first, keep most parking on the side streets, and review the results after six months. The council agreed to vote on the plan at its next meeting in three weeks."
  )
  $text = ""
  for ($i = 0; $i -lt 10; $i++) { $text += ($paras -join "`r`n`r`n") + "`r`n`r`n" }
  [IO.File]::WriteAllText($note, $text)
} else {
  [IO.File]::WriteAllText($note, "i has went to the store yesterday and buyed three apple. it were very good and me friend like it to.")
}
$wc = Start-Process $exe -ArgumentList '--hidden','--no-hook' -PassThru
Start-Sleep -Seconds 2
Start-Process notepad.exe -ArgumentList "`"$note`""
Start-Sleep -Seconds 4

$np = Get-Process notepad -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 -and $_.MainWindowTitle -like "*e2e_$Tag*" } | Select-Object -First 1
if (-not $np) { "NO NOTEPAD WINDOW FOR THE TEST FILE"; Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force; exit 1 }
[void][W32]::SetForegroundWindow($np.MainWindowHandle)
Start-Sleep -Milliseconds 600
"foreground before select: " + (FgTitle)
if ((FgTitle) -notlike "*e2e_$Tag*") { "ABORT: Notepad with the test file is not in front"; Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force; exit 2 }
[System.Windows.Forms.SendKeys]::SendWait("^a")
Start-Sleep -Milliseconds 300
[void](Shot "e2e_${Tag}_1_selected")

function WaitFg($title, $seconds) {
  for ($i = 0; $i -lt ($seconds * 10); $i++) { if ((FgTitle) -eq $title) { return $true }; Start-Sleep -Milliseconds 100 }
  return $false
}
function Abort($why) { "ABORT: $why (foreground is '" + (FgTitle) + "')"; Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force; exit 2 }

[System.Windows.Forms.SendKeys]::SendWait("%+w")
if (-not (WaitFg "Wincast" 5)) { Abort "the Wincast window never came to the front" }
"Wincast is in front"
Start-Sleep -Milliseconds 500
[void](Shot "e2e_${Tag}_2_menu")

# only type while Wincast is the foreground window
if ((FgTitle) -ne "Wincast") { Abort "focus left Wincast before typing" }
[System.Windows.Forms.SendKeys]::SendWait($Menu)
Start-Sleep -Milliseconds 700
[void](Shot "e2e_${Tag}_3_filtered")
if ((FgTitle) -ne "Wincast") { Abort "focus left Wincast before Enter" }
[System.Windows.Forms.SendKeys]::SendWait("{ENTER}")

# watch the answer arrive: a shot every 1.5 s while Wincast is still in front
$n = 0
$rounds = if ($Long) { 6 } else { 3 }
for ($i = 0; $i -lt $rounds; $i++) {
  Start-Sleep -Milliseconds ($(if ($Long) { 6000 } else { 1500 }))
  if ((FgTitle) -ne "Wincast") { "Wincast lost the foreground after round " + ($i + 1) + " (now '" + (FgTitle) + "')"; break }
  $n++; [void](Shot ("e2e_${Tag}_4_result_" + $n))
}
"foreground at end: " + (FgTitle)
if ($Replace -and ((FgTitle) -eq "Wincast")) {
  [System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
  Start-Sleep -Seconds 3
  "foreground after replace: " + (FgTitle)
  [void](Shot "e2e_${Tag}_5_after_replace")
  if ((FgTitle) -like "*e2e_$Tag*") {
    [System.Windows.Forms.SendKeys]::SendWait("^s")
    Start-Sleep -Milliseconds 800
    "file now: " + [IO.File]::ReadAllText($note)
  }
}
Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force
Start-Sleep -Milliseconds 800
# close only the tab this test opened (only when it is the one in front)
if ((FgTitle) -like "*e2e_$Tag*") { [System.Windows.Forms.SendKeys]::SendWait("^w"); Start-Sleep -Milliseconds 500; "closed the test tab; foreground now: " + (FgTitle) }
