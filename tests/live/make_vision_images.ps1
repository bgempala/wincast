# Draws the synthetic test images for tests\tool_bench.py (vision cases) into tests\results\vision.
# Nothing is captured from the screen; every picture is drawn from scratch with System.Drawing.
#   .\tests\live\make_vision_images.ps1
Add-Type -AssemblyName System.Drawing
$out = Join-Path (Split-Path (Split-Path $PSScriptRoot)) 'tests\results\vision'
New-Item -ItemType Directory -Force $out | Out-Null

function New-Canvas([int]$w, [int]$h, $bg) {
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.TextRenderingHint = 'ClearTypeGridFit'
    $g.Clear($bg)
    return $bmp, $g
}
function Font([string]$name, [float]$size, $style = 'Regular') { New-Object System.Drawing.Font $name, $size, ([System.Drawing.FontStyle]$style) }
function Brush($c) { New-Object System.Drawing.SolidBrush $c }
function Rgb([int]$r, [int]$g, [int]$b) { [System.Drawing.Color]::FromArgb($r, $g, $b) }
function Save($bmp, $g, [string]$name) { $g.Dispose(); $bmp.Save((Join-Path $out $name), [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose() }
function Button($g, [int]$x, [int]$y, [int]$w, [string]$text, $primary = $false) {
    $fill = if ($primary) { Rgb 0 95 184 } else { Rgb 251 251 251 }
    $fg = if ($primary) { [System.Drawing.Color]::White } else { Rgb 30 30 30 }
    $g.FillRectangle((Brush $fill), $x, $y, $w, 32)
    $g.DrawRectangle((New-Object System.Drawing.Pen (Rgb 200 200 200)), $x, $y, $w, 32)
    $sf = New-Object System.Drawing.StringFormat; $sf.Alignment = 'Center'; $sf.LineAlignment = 'Center'
    $g.DrawString($text, (Font 'Segoe UI' 11), (Brush $fg), (New-Object System.Drawing.RectangleF $x, $y, $w, 32), $sf)
}
$white = [System.Drawing.Color]::White
$ink = Rgb 30 30 30

# 1. Missing DLL error dialog
$bmp, $g = New-Canvas 640 230 $white
$g.FillRectangle((Brush (Rgb 243 243 243)), 0, 0, 640, 36)
$g.DrawString('Wincast.exe - System Error', (Font 'Segoe UI' 11), (Brush $ink), 12, 8)
$g.FillEllipse((Brush (Rgb 196 43 28)), 24, 62, 40, 40)
$g.DrawString('X', (Font 'Segoe UI' 18 'Bold'), (Brush $white), 32, 64)
$msg = 'The code execution cannot proceed because MSVCP140.dll was not found. Reinstalling the program may fix this problem.'
$g.DrawString($msg, (Font 'Segoe UI' 11), (Brush $ink), (New-Object System.Drawing.RectangleF 84, 60, 530, 80))
$g.FillRectangle((Brush (Rgb 240 240 240)), 0, 170, 640, 60)
Button $g 520 184 96 'OK' $true
Save $bmp $g 'dll_error.png'

# 2. Quick settings panel
$bmp, $g = New-Canvas 700 430 (Rgb 249 249 249)
$g.DrawString('Settings  >  Quick settings', (Font 'Segoe UI' 16 'Bold'), (Brush $ink), 24, 18)
$rows = @(@('Wi-Fi', $true), @('Bluetooth', $true), @('Airplane mode', $false), @('Night light', $false), @('Battery saver', $false), @('Focus assist', $false))
$y = 76
foreach ($r in $rows) {
    $g.FillRectangle((Brush $white), 24, $y, 650, 48)
    $g.DrawString($r[0], (Font 'Segoe UI' 12), (Brush $ink), 40, ($y + 12))
    $on = $r[1]
    $pill = if ($on) { Rgb 0 95 184 } else { Rgb 255 255 255 }
    $g.FillEllipse((Brush $pill), 560, ($y + 14), 20, 20); $g.FillEllipse((Brush $pill), 580, ($y + 14), 20, 20); $g.FillRectangle((Brush $pill), 570, ($y + 14), 20, 20)
    $g.DrawString($(if ($on) { 'On' } else { 'Off' }), (Font 'Segoe UI' 11), (Brush $ink), 612, ($y + 13))
    $knobX = if ($on) { 584 } else { 564 }
    $knob = if ($on) { $white } else { Rgb 90 90 90 }
    $g.FillEllipse((Brush $knob), $knobX, ($y + 18), 12, 12)
    $y += 56
}
Save $bmp $g 'settings.png'

# 3. Shop receipt
$bmp, $g = New-Canvas 360 470 $white
$mono = Font 'Consolas' 13
$lines = @('      FRESH MART', '   12 Park Road, Hyderabad', '', 'Milk 2L              3.50', 'Bread                2.20', 'Eggs x12             4.80',
           '------------------------', 'Subtotal            10.50', 'Tax                  0.84', '========================', 'TOTAL               11.34', '', '  Thank you for shopping!')
$y = 24; foreach ($l in $lines) { $g.DrawString($l, $mono, (Brush $ink), 24, $y); $y += 30 }
Save $bmp $g 'receipt.png'

# 4. Save changes dialog
$bmp, $g = New-Canvas 520 200 $white
$g.FillRectangle((Brush (Rgb 243 243 243)), 0, 0, 520, 34)
$g.DrawString('Notepad', (Font 'Segoe UI' 11), (Brush $ink), 12, 7)
$g.DrawString('Do you want to save changes to Untitled?', (Font 'Segoe UI' 13), (Brush (Rgb 0 51 153)), 24, 60)
$g.FillRectangle((Brush (Rgb 240 240 240)), 0, 136, 520, 64)
Button $g 168 152 100 'Save' $true
Button $g 280 152 110 "Don't Save"
Button $g 402 152 100 'Cancel'
Save $bmp $g 'save_dialog.png'

# 5. Hindi sign ("No entry. Please take your shoes off outside.")
$hi1 = -join [char[]](0x092A,0x094D,0x0930,0x0935,0x0947,0x0936,0x0020,0x0928,0x093F,0x0937,0x0947,0x0927)
$hi2 = -join [char[]](0x0915,0x0943,0x092A,0x092F,0x093E,0x0020,0x0905,0x092A,0x0928,0x0947,0x0020,0x091C,0x0942,0x0924,0x0947,0x0020,0x092C,0x093E,0x0939,0x0930,0x0020,0x0909,0x0924,0x093E,0x0930,0x0947,0x0902)
$bmp, $g = New-Canvas 620 260 (Rgb 255 248 225)
$g.DrawRectangle((New-Object System.Drawing.Pen (Rgb 200 30 30), 10), 10, 10, 600, 240)
$sf = New-Object System.Drawing.StringFormat; $sf.Alignment = 'Center'
$g.DrawString($hi1, (Font 'Nirmala UI' 40 'Bold'), (Brush (Rgb 180 20 20)), (New-Object System.Drawing.RectangleF 0, 40, 620, 90), $sf)
$g.DrawString($hi2, (Font 'Nirmala UI' 22), (Brush $ink), (New-Object System.Drawing.RectangleF 0, 150, 620, 60), $sf)
Save $bmp $g 'hindi_sign.png'

# 6. Bar chart of monthly sales
$bmp, $g = New-Canvas 640 400 $white
$g.DrawString('Monthly sales (thousand rupees)', (Font 'Segoe UI' 14 'Bold'), (Brush $ink), 20, 12)
$axis = New-Object System.Drawing.Pen (Rgb 120 120 120)
$g.DrawLine($axis, 70, 350, 610, 350); $g.DrawLine($axis, 70, 60, 70, 350)
foreach ($v in 0, 25, 50, 75, 100) { $yy = 350 - $v * 2.8; $g.DrawString("$v", (Font 'Segoe UI' 9), (Brush $ink), 38, ($yy - 8)); $g.DrawLine((New-Object System.Drawing.Pen (Rgb 230 230 230)), 71, $yy, 610, $yy) }
$data = @(@('January', 40), @('February', 55), @('March', 90), @('April', 70), @('May', 60))
$x = 100
foreach ($d in $data) {
    $h = $d[1] * 2.8
    $g.FillRectangle((Brush (Rgb 42 120 200)), $x, (350 - $h), 70, $h)
    $g.DrawString("$($d[1])", (Font 'Segoe UI' 10 'Bold'), (Brush $ink), ($x + 22), (350 - $h - 20))
    $g.DrawString($d[0], (Font 'Segoe UI' 9), (Brush $ink), ($x + 2), 356)
    $x += 102
}
Save $bmp $g 'chart.png'
Get-ChildItem $out | Select-Object Name, Length
