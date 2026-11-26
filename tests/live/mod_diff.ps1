param([string]$Query = "readme", [string]$ExePath = "")
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W35 {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
}
"@
$proj = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exe = if ($ExePath) { $ExePath } else { "$proj\build\Release\Wincast.exe" }
function FgTitle() { $sb = New-Object System.Text.StringBuilder 256; [void][W35]::GetWindowText([W35]::GetForegroundWindow(), $sb, 256); return $sb.ToString() }
function Stop-Test { Get-Process Wincast -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force }
function Proc { Get-Process Wincast | Where-Object { $_.Path -eq $exe } | Select-Object -First 1 }
function Mods { $p = Proc; $p.Refresh(); @($p.Modules | ForEach-Object { [pscustomobject]@{ Name = $_.ModuleName; KB = [int]($_.ModuleMemorySize / 1KB) } }) }

Stop-Test; Start-Sleep -Milliseconds 400
[void](Start-Process $exe -ArgumentList '--hidden','--no-hook')
Start-Sleep -Seconds 3
[void](Start-Process $exe)
for ($i = 0; $i -lt 50; $i++) { if ((FgTitle) -eq "Wincast") { break }; Start-Sleep -Milliseconds 100 }
if ((FgTitle) -ne "Wincast") { "ABORT"; Stop-Test; exit 2 }
Start-Sleep -Milliseconds 500
$before = Mods
$pb = Proc; $pb.Refresh(); $mb = $pb.PrivateMemorySize64 / 1MB
[System.Windows.Forms.SendKeys]::SendWait($Query)
Start-Sleep -Milliseconds 2500
$after = Mods
$pa = Proc; $pa.Refresh(); $ma = $pa.PrivateMemorySize64 / 1MB
"private before {0:N1} MB, after {1:N1} MB; modules before {2}, after {3}" -f $mb, $ma, $before.Count, $after.Count
$names = $before | ForEach-Object { $_.Name }
$new = $after | Where-Object { $names -notcontains $_.Name } | Sort-Object KB -Descending
"--- DLLs loaded by the search ($($new.Count)), biggest first:"
$new | Select-Object -First 25 | ForEach-Object { "{0,7} KB  {1}" -f $_.KB, $_.Name }
[System.Windows.Forms.SendKeys]::SendWait("{ESC}{ESC}")
Stop-Test
