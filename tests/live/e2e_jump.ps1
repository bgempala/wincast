$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W37 {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
}
"@
$sp  = Split-Path -Parent $MyInvocation.MyCommand.Path
$proj = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exe = "$proj\build\Release\Wincast.exe"
$folder = "$proj\tests"
$dialogTitle = "WincastJumpTest"
function FgTitle() { $sb = New-Object System.Text.StringBuilder 256; [void][W37]::GetWindowText([W37]::GetForegroundWindow(), $sb, 256); return $sb.ToString() }
function Shot($name) {
  $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
  $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($b.Left, $b.Top, 0, 0, $bmp.Size)
  $bmp.Save("$sp\$name.png", [System.Drawing.Imaging.ImageFormat]::Png)
  $g.Dispose(); $bmp.Dispose()
}
function Stop-Test { Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force }
function Find-Hwnd($title) { $p = Get-Process | Where-Object { $_.MainWindowTitle -eq $title -and $_.MainWindowHandle -ne 0 } | Select-Object -First 1; return $p }
function Cleanup {
  Stop-Test
  if ($script:dialogProc -and -not $script:dialogProc.HasExited) { Stop-Process -Id $script:dialogProc.Id -Force -ErrorAction SilentlyContinue }
  try {
    $shell = New-Object -ComObject Shell.Application
    foreach ($w in @($shell.Windows())) {
      if ($w.LocationURL -and ([Uri]$w.LocationURL).LocalPath -ieq $folder) { $w.Quit() }
    }
  } catch { }
}

Stop-Test; Start-Sleep -Milliseconds 400
$log = "$sp\wincast_jump_trace.log"; Remove-Item $log -ErrorAction SilentlyContinue
$env:WINCAST_TEST_LOG = $log
[void](Start-Process $exe -ArgumentList '--hidden','--no-hook')
Start-Sleep -Seconds 2

# an Explorer window on the folder to jump to
Start-Process explorer.exe "`"$folder`""
Start-Sleep -Seconds 3

# a throw-away Open dialog (own process) starting somewhere else
$code = "Add-Type -AssemblyName System.Windows.Forms; `$d = New-Object System.Windows.Forms.OpenFileDialog; `$d.InitialDirectory = 'C:\Windows'; `$d.Title = '$dialogTitle'; [void]`$d.ShowDialog()"
$script:dialogProc = Start-Process powershell -ArgumentList '-STA','-NoProfile','-WindowStyle','Hidden','-Command',$code -PassThru
$ok = $false
for ($i = 0; $i -lt 100; $i++) { if ((FgTitle) -eq $dialogTitle) { $ok = $true; break }; Start-Sleep -Milliseconds 100 }
if (-not $ok) { "ABORT: the test dialog never came to the front (foreground '" + (FgTitle) + "')"; Cleanup; exit 2 }
"dialog is in front"
Start-Sleep -Milliseconds 700
Shot "jump_1_dialog_before"

[System.Windows.Forms.SendKeys]::SendWait("^%j")
$ok = $false
for ($i = 0; $i -lt 50; $i++) { if ((FgTitle) -eq "Wincast") { $ok = $true; break }; Start-Sleep -Milliseconds 100 }
if (-not $ok) { "ABORT: Wincast didn't open (foreground '" + (FgTitle) + "')"; Cleanup; exit 2 }
"Wincast folder list is open"
Start-Sleep -Milliseconds 700
Shot "jump_2_list"

if ((FgTitle) -ne "Wincast") { "ABORT: focus left Wincast"; Cleanup; exit 2 }
[System.Windows.Forms.SendKeys]::SendWait("tests")
Start-Sleep -Milliseconds 700
Shot "jump_3_filtered"
if ((FgTitle) -ne "Wincast") { "ABORT: focus left Wincast"; Cleanup; exit 2 }
[System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
Start-Sleep -Seconds 2
"foreground after the jump: " + (FgTitle)
Shot "jump_4_dialog_after"

# close the dialog we opened (only if it is the one in front)
if ((FgTitle) -eq $dialogTitle) { [System.Windows.Forms.SendKeys]::SendWait("{ESC}"); Start-Sleep -Milliseconds 400 }
Remove-Item Env:\WINCAST_TEST_LOG
Cleanup
"--- trace"
if (Test-Path $log) { Get-Content $log }
