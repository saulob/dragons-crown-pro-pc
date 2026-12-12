<#
.SYNOPSIS
  Derives the Android launcher icon resources from android\app\branding\android-dragon-icon.png and, with -Preview,
  writes a mask comparison from the produced resources to build\android\icon-preview.png.
  Only System.Drawing is used; the source image is never modified.
#>
[CmdletBinding()]
param([switch]$Preview)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$root = Split-Path -Parent $PSScriptRoot
$source = Join-Path $root 'android\app\branding\android-dragon-icon.png'
$res = Join-Path $root 'android\app\src\main\res'
$densities = [ordered]@{ mdpi = 1.0; hdpi = 1.5; xhdpi = 2.0; xxhdpi = 3.0; xxxhdpi = 4.0 }
$artDp = 76          # the artwork inside the 108 dp adaptive canvas; masks show the central 72 dp
$legacyCrop = 0.88   # share of the artwork a legacy icon shows, centered

function New-Canvas([int]$Size) {
    $bitmap = New-Object System.Drawing.Bitmap $Size, $Size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    return @{ Bitmap = $bitmap; Graphics = $graphics }
}

function Save-Png($Canvas, [string]$Path) {
    New-Item -ItemType Directory -Force -Path (Split-Path $Path -Parent) | Out-Null
    $Canvas.Graphics.Dispose()
    $Canvas.Bitmap.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    $Canvas.Bitmap.Dispose()
}

$art = [System.Drawing.Image]::FromFile($source)
if ($art.Width -ne 460 -or $art.Height -ne 460) { throw "$source must be 460x460" }

# The adaptive background: the mean color of the artwork's outer ring.
$probe = New-Object System.Drawing.Bitmap $art
$sum = @(0.0, 0.0, 0.0); $count = 0
for ($i = 0; $i -lt 460; $i += 2) {
    foreach ($point in @(@($i, 0), @($i, 459), @(0, $i), @(459, $i))) {
        $pixel = $probe.GetPixel($point[0], $point[1])
        $sum[0] += $pixel.R; $sum[1] += $pixel.G; $sum[2] += $pixel.B; $count++
    }
}
$probe.Dispose()
$background = '#{0:X2}{1:X2}{2:X2}' -f [int]($sum[0] / $count), [int]($sum[1] / $count), [int]($sum[2] / $count)

foreach ($name in $densities.Keys) {
    $scale = $densities[$name]
    $dir = Join-Path $res "mipmap-$name"

    $canvasPx = [int](108 * $scale); $artPx = [int]($artDp * $scale); $offset = [int](($canvasPx - $artPx) / 2)
    $foreground = New-Canvas $canvasPx
    $foreground.Graphics.DrawImage($art, $offset, $offset, $artPx, $artPx)
    Save-Png $foreground (Join-Path $dir 'ic_launcher_foreground.png')

    $legacyPx = [int](48 * $scale)
    $crop = $art.Width * $legacyCrop; $from = ($art.Width - $crop) / 2
    foreach ($round in @($false, $true)) {
        $legacy = New-Canvas $legacyPx
        if ($round) {
            $path = New-Object System.Drawing.Drawing2D.GraphicsPath
            $path.AddEllipse(0, 0, $legacyPx - 1, $legacyPx - 1)
            $legacy.Graphics.SetClip($path)
        }
        $legacy.Graphics.DrawImage($art, (New-Object System.Drawing.RectangleF 0, 0, $legacyPx, $legacyPx),
            (New-Object System.Drawing.RectangleF $from, $from, $crop, $crop), [System.Drawing.GraphicsUnit]::Pixel)
        Save-Png $legacy (Join-Path $dir $(if ($round) { 'ic_launcher_round.png' } else { 'ic_launcher.png' }))
    }
}

$utf8 = New-Object System.Text.UTF8Encoding $false
$values = Join-Path $res 'values'
[IO.File]::WriteAllText((Join-Path $values 'ic_launcher_background.xml'),
    "<?xml version=`"1.0`" encoding=`"utf-8`"?>`n<resources>`n    <color name=`"ic_launcher_background`">$background</color>`n</resources>`n", $utf8)
$adaptive = Join-Path $res 'mipmap-anydpi-v26'
New-Item -ItemType Directory -Force -Path $adaptive | Out-Null
$xml = "<?xml version=`"1.0`" encoding=`"utf-8`"?>`n<adaptive-icon xmlns:android=`"http://schemas.android.com/apk/res/android`">`n    <background android:drawable=`"@color/ic_launcher_background`" />`n    <foreground android:drawable=`"@mipmap/ic_launcher_foreground`" />`n</adaptive-icon>`n"
foreach ($file in 'ic_launcher.xml', 'ic_launcher_round.xml') { [IO.File]::WriteAllText((Join-Path $adaptive $file), $xml, $utf8) }
Write-Host "Android icon resources written (background $background)"

if ($Preview) {
    $cell = 216; $gap = 24; $labelH = 22
    $masks = @('Circle', 'Rounded square', 'Squircle')
    $columns = 3; $rows = 3
    $sheetW = $gap + $columns * ($cell + $gap)
    $sheetH = $gap + $rows * ($cell + $gap + $labelH)
    $bitmap = New-Object System.Drawing.Bitmap $sheetW, ([int]$sheetH)
    $g = [System.Drawing.Graphics]::FromImage($bitmap)
    $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'; $g.Clear([System.Drawing.Color]::FromArgb(40, 40, 46))
    $font = New-Object System.Drawing.Font 'Segoe UI', 10
    $fg = [System.Drawing.Image]::FromFile((Join-Path $res 'mipmap-xxxhdpi\ic_launcher_foreground.png'))
    $bgColor = [System.Drawing.ColorTranslator]::FromHtml($background)

    function Get-MaskPath([string]$Kind, [single]$X, [single]$Y, [single]$S) {
        $p = New-Object System.Drawing.Drawing2D.GraphicsPath
        if ($Kind -eq 'Circle') { $p.AddEllipse($X, $Y, $S, $S) }
        elseif ($Kind -eq 'Rounded square') {
            $r = $S * 0.22; $d = 2 * $r
            $p.AddArc($X, $Y, $d, $d, 180, 90); $p.AddArc($X + $S - $d, $Y, $d, $d, 270, 90)
            $p.AddArc($X + $S - $d, $Y + $S - $d, $d, $d, 0, 90); $p.AddArc($X, $Y + $S - $d, $d, $d, 90, 90); $p.CloseFigure()
        } else {
            $points = New-Object 'System.Collections.Generic.List[System.Drawing.PointF]'
            for ($i = 0; $i -lt 180; $i++) {
                $t = 2 * [math]::PI * $i / 180; $cosine = [math]::Cos($t); $sine = [math]::Sin($t)
                $points.Add([System.Drawing.PointF]::new([single]($X + $S / 2 + $S / 2 * [math]::Sign($cosine) * [math]::Pow([math]::Abs($cosine), 0.4)),
                    [single]($Y + $S / 2 + $S / 2 * [math]::Sign($sine) * [math]::Pow([math]::Abs($sine), 0.4))))
            }
            $p.AddPolygon($points.ToArray())
        }
        return $p
    }
    function Draw-Adaptive([string]$Kind, [single]$X, [single]$Y, [single]$S) {
        $clip = Get-MaskPath $Kind $X $Y $S
        $state = $g.Save(); $g.SetClip($clip)
        $g.FillRectangle((New-Object System.Drawing.SolidBrush $bgColor), $X, $Y, $S, $S)
        # The mask shows the central 72 dp of the 108 dp canvas.
        $g.DrawImage($fg, (New-Object System.Drawing.RectangleF $X, $Y, $S, $S), (New-Object System.Drawing.RectangleF 72, 72, 288, 288), [System.Drawing.GraphicsUnit]::Pixel)
        $g.Restore($state)
    }
    for ($k = 0; $k -lt 3; $k++) {
        $x = $gap + $k * ($cell + $gap)
        Draw-Adaptive $masks[$k] $x $gap $cell
        $g.DrawString($masks[$k], $font, [System.Drawing.Brushes]::White, $x, $gap + $cell + 2)
    }
    $row2 = $gap + $cell + $gap + $labelH
    $x = $gap
    foreach ($size in 96, 64, 48, 36, 24) {
        Draw-Adaptive 'Circle' $x $row2 $size; $x += $size + 12
    }
    $x += 6
    foreach ($size in 64, 48) { Draw-Adaptive 'Squircle' $x $row2 $size; $x += $size + 12 }
    $g.DrawString('Small sizes (circle, squircle)', $font, [System.Drawing.Brushes]::White, $gap, $row2 + 100)
    $row3 = $row2 + $labelH + 100 + $gap
    $x = $gap
    foreach ($legacy in 'ic_launcher.png', 'ic_launcher_round.png') {
        $img = [System.Drawing.Image]::FromFile((Join-Path $res "mipmap-xxxhdpi\$legacy"))
        $g.DrawImage($img, $x, $row3, 144, 144); $img.Dispose(); $x += 144 + $gap
    }
    $g.DrawString('Legacy / legacy round (xxxhdpi)', $font, [System.Drawing.Brushes]::White, $gap, $row3 + 146)
    $out = Join-Path $root 'build\android\icon-preview.png'
    New-Item -ItemType Directory -Force -Path (Split-Path $out -Parent) | Out-Null
    $g.Dispose(); $bitmap.Save($out, [System.Drawing.Imaging.ImageFormat]::Png); $bitmap.Dispose(); $fg.Dispose()
    Write-Host "Preview: $out"
}
$art.Dispose()
