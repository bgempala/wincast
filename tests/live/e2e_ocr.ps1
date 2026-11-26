# Read text on screen: shortcut -> picker (auto-picked via WINCAST_TEST_SNIP) -> OCR -> Writing tools menu -> Copy text.
# Uses a throw-away window with known text. Screenshots go to -ShotDir (keep them out of the project: they show the whole screen).
param([string]$ShotDir = $env:TEMP)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W38 {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
"@
[void][W38]::SetProcessDPIAware() # screenshots in real pixels, same as Wincast
$proj = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exe = "$proj\build\Release\Wincast.exe"
$formTitle = "WincastOcrTest"
$expected = "Wincast reads screens 2026"
function FgTitle() { $sb = New-Object System.Text.StringBuilder 256; [void][W38]::GetWindowText([W38]::GetForegroundWindow(), $sb, 256); return $sb.ToString() }
function Shot($name) {
  $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
  $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($b.Left, $b.Top, 0, 0, $bmp.Size)
  $bmp.Save("$ShotDir\$name.png", [System.Drawing.Imaging.ImageFormat]::Png)
  $g.Dispose(); $bmp.Dispose()
}
function Stop-Test { Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force }
function Cleanup {
  Stop-Test
  if ($script:formProc -and -not $script:formProc.HasExited) { Stop-Process -Id $script:formProc.Id -Force -ErrorAction SilentlyContinue }
  Remove-Item Env:\WINCAST_TEST_LOG, Env:\WINCAST_TEST_SNIP -ErrorAction SilentlyContinue
}

# The window with known text, at a fixed spot in real pixels (its own DPI-aware process)
$x = 200; $y = 200; $w = 900; $h = 160
$code = @"
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type 'using System.Runtime.InteropServices; public class D { [DllImport("user32.dll")] public static extern bool SetProcessDPIAware(); }'
[void][D]::SetProcessDPIAware()
`$f = New-Object System.Windows.Forms.Form
`$f.Text = '$formTitle'; `$f.FormBorderStyle = 'None'; `$f.StartPosition = 'Manual'
`$f.Location = New-Object System.Drawing.Point($x, $y); `$f.Size = New-Object System.Drawing.Size($w, $h)
`$f.BackColor = 'White'; `$f.TopMost = `$true
`$l = New-Object System.Windows.Forms.Label
`$l.Text = '$expected'; `$l.Font = New-Object System.Drawing.Font('Segoe UI', 40)
`$l.ForeColor = 'Black'; `$l.Dock = 'Fill'; `$l.TextAlign = 'MiddleCenter'
`$f.Controls.Add(`$l)
[void]`$f.ShowDialog()
"@

Stop-Test; Start-Sleep -Milliseconds 400
$log = "$ShotDir\wincast_ocr_trace.log"; Remove-Item $log -ErrorAction SilentlyContinue
$env:WINCAST_TEST_LOG = $log
$env:WINCAST_TEST_SNIP = "$($x + 10),$($y + 10),$($w - 20),$($h - 20)"
[void](Start-Process $exe -ArgumentList '--hidden','--no-hook')
Start-Sleep -Seconds 2

$enc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($code))
$script:formProc = Start-Process powershell -ArgumentList '-STA','-NoProfile','-WindowStyle','Hidden','-EncodedCommand',$enc -PassThru
$ok = $false
for ($i = 0; $i -lt 100; $i++) { if ((FgTitle) -eq $formTitle) { $ok = $true; break }; Start-Sleep -Milliseconds 100 }
if (-not $ok) { "ABORT: the test window never came to the front (foreground '" + (FgTitle) + "')"; Cleanup; exit 2 }
"test window is in front"
Start-Sleep -Milliseconds 500

if ((FgTitle) -ne $formTitle) { "ABORT: focus left the test window"; Cleanup; exit 2 }
[System.Windows.Forms.SendKeys]::SendWait("%+t")
$ok = $false
for ($i = 0; $i -lt 30; $i++) { if ((FgTitle) -eq "Wincast snip") { $ok = $true; break }; Start-Sleep -Milliseconds 50 }
if (-not $ok) { "ABORT: the picker didn't open (foreground '" + (FgTitle) + "')"; Cleanup; exit 2 }
"picker is open"
Start-Sleep -Milliseconds 400   # the test rectangle is drawn at ~0.9 s and confirmed at ~1.8 s
Start-Sleep -Milliseconds 800
Shot "ocr_1_picker"

$ok = $false
for ($i = 0; $i -lt 100; $i++) { if ((FgTitle) -eq "Wincast") { $ok = $true; break }; Start-Sleep -Milliseconds 100 }
if (-not $ok) { "ABORT: the Writing tools menu never showed (foreground '" + (FgTitle) + "')"; Cleanup; exit 2 }
"menu is open"
Start-Sleep -Milliseconds 700
Shot "ocr_2_menu"

# Enter = Copy text. Only when the clipboard holds plain text that can be put back afterwards.
$cb = [System.Windows.Forms.Clipboard]::GetDataObject()
$plain = $cb -and $cb.GetDataPresent([System.Windows.Forms.DataFormats]::UnicodeText) -and
         -not $cb.GetDataPresent([System.Windows.Forms.DataFormats]::Bitmap) -and
         -not $cb.GetDataPresent([System.Windows.Forms.DataFormats]::FileDrop)
$empty = -not $cb -or $cb.GetFormats().Count -eq 0
if ($plain -or $empty) {
  $saved = if ($plain) { [System.Windows.Forms.Clipboard]::GetText() } else { $null }
  if ((FgTitle) -ne "Wincast") { "ABORT: focus left Wincast"; Cleanup; exit 2 }
  [System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
  Start-Sleep -Milliseconds 800
  $got = [System.Windows.Forms.Clipboard]::GetText()
  "clipboard after Copy text: '$got'"
  if ($saved -ne $null) { [System.Windows.Forms.Clipboard]::SetText($saved) } else { [System.Windows.Forms.Clipboard]::Clear() }
  "clipboard restored"
} else {
  "clipboard holds more than plain text: skipped the Copy text step"
  if ((FgTitle) -eq "Wincast") { [System.Windows.Forms.SendKeys]::SendWait("{ESC}") }
}
Shot "ocr_3_after"
Cleanup
"--- trace"
if (Test-Path $log) { Get-Content $log }
