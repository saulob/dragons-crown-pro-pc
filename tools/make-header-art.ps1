# Regenerates assets/launcher/header-art.png from header-art-source.png (needs ffmpeg on PATH).
param(
    [int]$BandTop = 205,
    [int]$BandRows = 340,
    [double]$FadeStart = 0.30,
    [double]$FadeEnd = 0.50,
    [double]$BottomFade = 0.14,
    [string]$Output = ''
)
$ErrorActionPreference = 'Stop'
$assets = Join-Path (Split-Path $PSScriptRoot -Parent) 'assets\launcher'
if (-not $Output) { $Output = Join-Path $assets 'header-art.png' }
$inv = [System.Globalization.CultureInfo]::InvariantCulture
$fs, $fe, $bf = $FadeStart.ToString($inv), $FadeEnd.ToString($inv), $BottomFade.ToString($inv)
# Smoothstep alpha: transparent on the left (the band is padded there), and a short fade into the page at the bottom.
$u = "clip((X/W-$fs)/($fe-$fs),0,1)"
$v = "clip((1-Y/H)/$bf,0,1)"
$graph = "[0]crop=iw:${BandRows}:0:${BandTop},format=rgba,scale=-2:432:flags=lanczos,pad=3840:432:ow-iw:0:color=0x00000000," +
         "geq=r='r(X,Y)':g='g(X,Y)':b='b(X,Y)':a='alpha(X,Y)*$u*$u*(3-2*$u)*$v*$v*(3-2*$v)'[out]"
& ffmpeg -v error -y -i (Join-Path $assets 'header-art-source.png') -filter_complex $graph -map '[out]' -frames:v 1 `
    -pix_fmt rgba -compression_level 9 -bitexact $Output
if ($LASTEXITCODE -ne 0) { throw 'ffmpeg failed' }
