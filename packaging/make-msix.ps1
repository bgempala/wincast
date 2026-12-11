# Builds Wincast's MSIX package from build\Release (run build.bat first).
#
#   .\packaging\make-msix.ps1                 -> packaging\out\Wincast_<version>_x64.msix (unsigned) + the layout folder
#   .\packaging\make-msix.ps1 -Store          -> the same with the Partner Center identity: upload the .msixupload
#   .\packaging\make-msix.ps1 -Register       -> also registers the layout for a test run (Developer Mode, no certificate)
#   .\packaging\make-msix.ps1 -PfxPath x.pfx  -> also signs the .msix (the certificate's subject must equal -Publisher)
#
# Store builds use the Identity Name and Publisher from the Partner Center reservation; the Store signs the package.
# Registering puts a second Wincast on the PC next to an install.ps1 copy: quit one of them first, or both answer the
# Windows key. Remove the test registration with:  Get-AppxPackage *Wincast* | Remove-AppxPackage
param(
    [string]$IdentityName = "Wincast.Dev",
    [string]$Publisher = "CN=Wincast Dev",
    [string]$PublisherDisplayName = "Wincast (development build)",
    [switch]$Store,      # the identity Partner Center assigned to "Wincast Launcher" (Store ID 9N3SW138BSC0)
    [switch]$Register,
    [string]$PfxPath,
    [string]$PfxPassword
)
$ErrorActionPreference = "Stop"
if ($Store) {
    $IdentityName = "Proxly.WincastLauncher"
    $Publisher = "CN=8B6FE748-0549-4F4A-A4C4-BE63E52B3194"
    $PublisherDisplayName = "Bharath Gempala"   # must match the Partner Center account's publisher display name
}
$root = Split-Path $PSScriptRoot -Parent
$release = Join-Path $root "build\Release"
$out = Join-Path $PSScriptRoot "out"
$layout = Join-Path $out "layout"

# Windows SDK tools (newest SDK first)
$sdkBin = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory -ErrorAction SilentlyContinue |
    Where-Object { Test-Path (Join-Path $_.FullName "x64\makeappx.exe") } | Sort-Object Name -Descending | Select-Object -First 1
if (-not $sdkBin) { throw "The Windows 10/11 SDK (makeappx.exe) was not found. Install it with the Visual Studio Installer." }
$tools = Join-Path $sdkBin.FullName "x64"
$makeappx = Join-Path $tools "makeappx.exe"
$makepri = Join-Path $tools "makepri.exe"
$signtool = Join-Path $tools "signtool.exe"

foreach ($f in "Wincast.exe", "WincastOcr.exe", "WincastStart.exe") {
    if (-not (Test-Path (Join-Path $release $f))) { throw "$f not found in build\Release. Run build.bat first." }
}

# Version from include\Version.h (four parts, as the manifest needs)
$v = Get-Content (Join-Path $root "include\Version.h") -Raw
$parts = foreach ($n in "MAJOR", "MINOR", "PATCH", "BUILD") { [regex]::Match($v, "WINCAST_VERSION_$n\s+(\d+)").Groups[1].Value }
$version = $parts -join "."
Write-Host "Packaging Wincast $version as $IdentityName ($Publisher)" -ForegroundColor Cyan

# A clean layout: the three programs, the license, the manifest, the logos. Never portable.txt or a config file.
if (Test-Path $layout) { Remove-Item $layout -Recurse -Force }
New-Item -ItemType Directory -Force $layout | Out-Null
Copy-Item (Join-Path $release "Wincast.exe"), (Join-Path $release "WincastOcr.exe"), (Join-Path $release "WincastStart.exe") $layout
if (Test-Path (Join-Path $root "LICENSE")) { Copy-Item (Join-Path $root "LICENSE") (Join-Path $layout "LICENSE.txt") }

& (Join-Path $PSScriptRoot "make-assets.ps1") -OutDir (Join-Path $layout "Assets")

$manifest = Get-Content (Join-Path $PSScriptRoot "Package.appxmanifest") -Raw
$manifest = $manifest.Replace("@IDENTITY_NAME@", $IdentityName).Replace("@PUBLISHER@", [Security.SecurityElement]::Escape($Publisher)).
    Replace("@PUBLISHER_DISPLAY_NAME@", [Security.SecurityElement]::Escape($PublisherDisplayName)).Replace("@VERSION@", $version)
[IO.File]::WriteAllText((Join-Path $layout "AppxManifest.xml"), $manifest, (New-Object Text.UTF8Encoding $false))

# resources.pri, so Windows picks the right logo size for each place
Push-Location $layout
try {
    & $makepri createconfig /cf (Join-Path $out "priconfig.xml") /dq en-US /pv 10.0.0 /o | Out-Null
    & $makepri new /pr $layout /cf (Join-Path $out "priconfig.xml") /of (Join-Path $layout "resources.pri") /o | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "makepri failed ($LASTEXITCODE)" }
} finally { Pop-Location }

$msix = Join-Path $out "Wincast_$($version)_x64.msix"
& $makeappx pack /d $layout /p $msix /o | Where-Object { $_ -and $_ -notmatch "^Processing " }
if ($LASTEXITCODE -ne 0) { throw "makeappx failed ($LASTEXITCODE): see the messages above" }
Write-Host "Package: $msix" -ForegroundColor Green

# Store upload: the .msix plus its symbols (.appxsym = a zip of the PDBs), so Partner Center's crash reports have
# readable stacks. Upload the .msixupload, not the .msix.
$pdbs = foreach ($f in "Wincast.pdb", "WincastOcr.pdb", "WincastStart.pdb") {
    $p = Join-Path $release $f
    if (Test-Path $p) { $p } else { Write-Host "No $f in build\Release: the upload will lack its symbols." -ForegroundColor Yellow }
}
$symZip = Join-Path $out "symbols.zip"
$appxsym = Join-Path $out "Wincast_$($version)_x64.appxsym"
$uploadZip = Join-Path $out "upload.zip"
$msixupload = Join-Path $out "Wincast_$($version)_x64.msixupload"
Remove-Item $symZip, $appxsym, $uploadZip, $msixupload -ErrorAction SilentlyContinue
if ($pdbs) {
    Compress-Archive -Path $pdbs -DestinationPath $symZip -CompressionLevel Optimal
    Move-Item $symZip $appxsym
    Compress-Archive -Path $msix, $appxsym -DestinationPath $uploadZip -CompressionLevel Optimal
    Move-Item $uploadZip $msixupload
    Write-Host "Store upload: $msixupload" -ForegroundColor Green
}

if ($PfxPath) {
    $signArgs = @("sign", "/fd", "SHA256", "/f", $PfxPath)
    if ($PfxPassword) { $signArgs += @("/p", $PfxPassword) }
    & $signtool @signArgs $msix
    if ($LASTEXITCODE -ne 0) { throw "signtool failed ($LASTEXITCODE)" }
    Write-Host "Signed with $PfxPath" -ForegroundColor Green
}

if ($Register) {
    try {
        Add-AppxPackage -Register (Join-Path $layout "AppxManifest.xml") -ForceUpdateFromAnyVersion -ErrorAction Stop
    } catch {
        # A changed set of app entries can't update a registered layout in place: remove the old test registration first
        Write-Host "Updating in place failed ($($_.Exception.Message.Split([Environment]::NewLine)[0])); registering again." -ForegroundColor Yellow
        Get-AppxPackage -Name $IdentityName | Remove-AppxPackage
        Add-AppxPackage -Register (Join-Path $layout "AppxManifest.xml") -ErrorAction Stop
    }
    Write-Host "Registered the layout for testing. Start it from Start > Wincast." -ForegroundColor Green
}
