# Makes every MSIX logo size from one master picture (packaging\logo.png, a square PNG of at least 400 x 400).
# Without a master, it draws a plain PLACEHOLDER (a rounded square with a "W") so test packages can be built before
# the real app icon exists. The placeholder must not ship.
param(
    [string]$Master = "$PSScriptRoot\logo.png",
    [string]$OutDir = "$PSScriptRoot\out\Assets"
)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

New-Item -ItemType Directory -Force $OutDir | Out-Null
$haveMaster = Test-Path $Master
if (-not $haveMaster) { Write-Host "No packaging\logo.png: drawing PLACEHOLDER logos (not for release)." -ForegroundColor Yellow }

function New-Logo([int]$w, [int]$h, [string]$name, [double]$fill = 0.8) {
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.InterpolationMode = 'HighQualityBicubic'
    $g.TextRenderingHint = 'AntiAliasGridFit'
    $g.Clear([System.Drawing.Color]::Transparent)
    $side = [int]([Math]::Min($w, $h) * $fill)
    $x = [int](($w - $side) / 2); $y = [int](($h - $side) / 2)
    if ($script:haveMaster) {
        $img = [System.Drawing.Image]::FromFile($script:Master)
        $g.DrawImage($img, $x, $y, $side, $side)
        $img.Dispose()
    } else {
        $r = [int]($side * 0.22)
        $path = New-Object System.Drawing.Drawing2D.GraphicsPath
        $path.AddArc($x, $y, 2 * $r, 2 * $r, 180, 90)
        $path.AddArc($x + $side - 2 * $r, $y, 2 * $r, 2 * $r, 270, 90)
        $path.AddArc($x + $side - 2 * $r, $y + $side - 2 * $r, 2 * $r, 2 * $r, 0, 90)
        $path.AddArc($x, $y + $side - 2 * $r, 2 * $r, 2 * $r, 90, 90)
        $path.CloseFigure()
        $brush = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 58, 96, 214))
        $g.FillPath($brush, $path)
        $font = New-Object System.Drawing.Font "Segoe UI Semibold", ([float]($side * 0.52)), ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel)
        $fmt = New-Object System.Drawing.StringFormat
        $fmt.Alignment = 'Center'; $fmt.LineAlignment = 'Center'
        $g.DrawString("W", $font, [System.Drawing.Brushes]::White, (New-Object System.Drawing.RectangleF $x, $y, $side, $side), $fmt)
        $font.Dispose(); $brush.Dispose(); $path.Dispose()
    }
    $g.Dispose()
    $bmp.Save((Join-Path $OutDir $name), [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}

# The sizes the manifest names (scale-100), plus the target sizes Windows uses for the taskbar and Start
New-Logo 44 44 "Square44x44Logo.png" 1.0
New-Logo 150 150 "Square150x150Logo.png" 0.66
New-Logo 310 150 "Wide310x150Logo.png" 0.66
New-Logo 50 50 "StoreLogo.png" 1.0
foreach ($s in 16, 24, 32, 48, 256) {
    New-Logo $s $s "Square44x44Logo.targetsize-$s.png" 1.0
    New-Logo $s $s "Square44x44Logo.targetsize-$($s)_altform-unplated.png" 1.0
}
Write-Host "Logos written to $OutDir"
