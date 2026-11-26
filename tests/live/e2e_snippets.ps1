$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W39 {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
}
"@
$sp  = Split-Path -Parent $MyInvocation.MyCommand.Path
$proj = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exe = "$proj\build\Release\Wincast.exe"
$cfg = "$proj\build\Release\config.json"
function FgTitle() { $sb = New-Object System.Text.StringBuilder 256; [void][W39]::GetWindowText([W39]::GetForegroundWindow(), $sb, 256); return $sb.ToString() }
function Stop-Test { Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force }

$orig = [IO.File]::ReadAllText($cfg)
$script:forms = @()
function Restore { Stop-Test; [IO.File]::WriteAllText($cfg, $orig); foreach ($p in $script:forms) { if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }; Remove-Item Env:\WINCAST_TEST_ACCEPT_INJECTED -ErrorAction SilentlyContinue }

# a test config: snippets on, a custom multi-line snippet, and activation / snapping moved away from the real shortcuts
$extra = "{`n  `"snippets_enabled`": true,`n  `"snippets`": [ { `"trigger`": `":sig`", `"text`": `"Best,\nTest`" } ],`n  `"enable_window_hotkeys`": false,"
$test = [regex]::Replace($orig, '"activation_key"\s*:\s*"[^"]*"', '"activation_key": "Ctrl+Alt+F11"')
$test = [regex]::Replace($test, '^\s*\{', $extra)
[IO.File]::WriteAllText($cfg, $test)

Stop-Test; Start-Sleep -Milliseconds 400
$env:WINCAST_TEST_ACCEPT_INJECTED = "1"
[void](Start-Process $exe -ArgumentList '--hidden')
Start-Sleep -Seconds 2
if (-not (Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe })) { "ABORT: Wincast didn't start"; Restore; exit 2 }

function RunBox($title, $password, $keys, $outFile) {
  Remove-Item $outFile -ErrorAction SilentlyContinue
  $code = @"
Add-Type -AssemblyName System.Windows.Forms
`$f = New-Object System.Windows.Forms.Form
`$f.Text = '$title'; `$f.TopMost = `$true; `$f.StartPosition = 'CenterScreen'; `$f.Width = 500; `$f.Height = 260
`$tb = New-Object System.Windows.Forms.TextBox
`$tb.Multiline = `$$(-not $password); `$tb.Dock = 'Fill'; `$tb.UseSystemPasswordChar = `$$password
`$f.Controls.Add(`$tb)
`$tb.Add_KeyDown({ if (`$_.KeyCode -eq 'F9') { [IO.File]::WriteAllText('$outFile', `$tb.Text); `$f.Close() } })
`$f.Add_Shown({ `$f.Activate(); `$tb.Focus() })
[void]`$f.ShowDialog()
"@
  $p = Start-Process powershell -ArgumentList '-STA','-NoProfile','-WindowStyle','Hidden','-Command',$code -PassThru
  $script:forms += $p
  $ok = $false
  for ($i = 0; $i -lt 100; $i++) { if ((FgTitle) -eq $title) { $ok = $true; break }; Start-Sleep -Milliseconds 100 }
  if (-not $ok) { return "ABORT: the test box never came to the front (foreground '" + (FgTitle) + "')" }
  Start-Sleep -Milliseconds 600
  foreach ($k in $keys) {
    if ((FgTitle) -ne $title) { return "ABORT: focus left the test box" }
    [System.Windows.Forms.SendKeys]::SendWait($k)
    Start-Sleep -Milliseconds 700
  }
  if ((FgTitle) -ne $title) { return "ABORT: focus left the test box" }
  [System.Windows.Forms.SendKeys]::SendWait("{F9}")
  for ($i = 0; $i -lt 30 -and -not (Test-Path $outFile); $i++) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path $outFile)) { return "ABORT: the test box wrote nothing" }
  return [IO.File]::ReadAllText($outFile)
}

$today = (Get-Date).ToString("yyyy-MM-dd")
"today is $today"
$r1 = RunBox "WincastSnippetTest" $false @(":date", " and more") "$sp\snip_out1.txt"
"normal box   -> [" + ($r1 -replace "`r`n", "\n") + "]   expected [$today and more]   " + ($(if ($r1 -eq "$today and more") { "PASS" } else { "FAIL" }))
$r2 = RunBox "WincastSnippetTest2" $false @("hi ", ":sig") "$sp\snip_out2.txt"
"multi-line   -> [" + ($r2 -replace "`r`n", "\n") + "]   expected [hi Best,\nTest]   " + ($(if (($r2 -replace "`r`n", "`n") -eq "hi Best,`nTest") { "PASS" } else { "FAIL" }))
$r3 = RunBox "WincastSnippetTest3" $true @(":date") "$sp\snip_out3.txt"
"password box -> [" + $r3 + "]   expected [:date] (never expanded)   " + ($(if ($r3 -eq ":date") { "PASS" } else { "FAIL" }))
$r4 = RunBox "WincastSnippetTest4" $false @("foo:date", " ", "x:time") "$sp\snip_out4.txt"
"glued words  -> [" + $r4 + "]   expected [foo:date x:time] (glued triggers don't fire)   " + ($(if ($r4 -eq "foo:date x:time") { "PASS" } else { "FAIL" }))
Restore
