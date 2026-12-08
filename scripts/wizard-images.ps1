<#
.SYNOPSIS
    Draws the installer's wizard picture (installer/wizard-*.png) from the app icon.

.DESCRIPTION
    The picture at the side of the installer's last page: the drop of resources/app/app.svg without its
    tile, on the tile's own colours, with the name under it. Drawn by Microsoft Edge (headless) at the
    sizes Inno Setup asks for at 100 %, 150 % and 250 % display scaling. Run it again after the icon
    changes; the pictures are kept in the repository.

        ./scripts/wizard-images.ps1
#>
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$edge = @("${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe",
          "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $edge) { throw 'Microsoft Edge is needed to draw the pictures' }

$work = Join-Path $root 'build\wizard-images'
New-Item -ItemType Directory -Force $work | Out-Null
# The drop alone: the first rectangle of the icon is its tile.
$svg = (Get-Content (Join-Path $root 'resources\app\app.svg') -Raw) -replace '<rect width="256" height="256" rx="52" fill="url\(#tile\)"/>', ''
$page = @"
<!DOCTYPE html>
<html><head><meta charset="utf-8"><style>
html, body { margin: 0; background: #000; }
/* --w: the picture's width, from the address (?w=..&h=..); every length follows from it */
.panel { position: absolute; left: 0; top: 0; width: var(--w); height: var(--h); overflow: hidden;
         background: linear-gradient(160deg, #0A1424 0%, #102844 55%, #17375A 100%);
         display: flex; flex-direction: column; align-items: center; justify-content: center;
         font-family: 'Segoe UI Variable Display', 'Segoe UI', sans-serif; }
svg { width: calc(var(--w) * 0.92); height: calc(var(--w) * 0.92); margin-top: calc(var(--h) * -0.06); }
.name { color: #E6F1FA; font-weight: 600; font-size: calc(var(--w) * 0.135); letter-spacing: 0.02em; }
.line { color: #8FE9F8; font-size: calc(var(--w) * 0.07); opacity: 0.8; margin-top: calc(var(--h) * 0.006); }
</style><script>
const q = new URLSearchParams(location.search);
document.documentElement.style.setProperty('--w', q.get('w') + 'px');
document.documentElement.style.setProperty('--h', q.get('h') + 'px');
</script></head><body><div class="panel">
$svg
<div class="name">BrokenLiquid</div>
<div class="line">Free parametric 3D CAD</div>
</div></body></html>
"@
$html = Join-Path $work 'wizard.html'
Set-Content $html $page -Encoding utf8

Add-Type -AssemblyName System.Drawing
foreach ($size in '164x314', '246x459', '410x797') {
    $w, $h = $size.Split('x') | ForEach-Object { [int]$_ }
    $shot = Join-Path $work "shot-$size.png"
    if (Test-Path $shot) { Remove-Item $shot }
    # Headless Edge does not make its page as small as asked: a bigger page, then the picture cut out of it.
    $p = Start-Process $edge -PassThru -Wait -WindowStyle Hidden -ArgumentList '--headless', '--disable-gpu',
        '--hide-scrollbars', "--user-data-dir=$work\profile", '--force-device-scale-factor=1',
        "--window-size=$($w + 400),$($h + 200)", "--screenshot=$shot", "$(([Uri]$html).AbsoluteUri)?w=$w&h=$h"
    if (-not (Test-Path $shot)) { throw "Edge drew nothing for $size (exit $($p.ExitCode))" }
    $image = [Drawing.Image]::FromFile($shot)
    try {
        if ($image.Width -lt $w -or $image.Height -lt $h) { throw "Edge drew $($image.Width)x$($image.Height) for $size" }
        $picture = ([Drawing.Bitmap]$image).Clone([Drawing.Rectangle]::new(0, 0, $w, $h), $image.PixelFormat)
        $target = Join-Path $root "installer\wizard-$size.png"
        try { $picture.Save($target, [Drawing.Imaging.ImageFormat]::Png) } finally { $picture.Dispose() }
        "made $target"
    } finally { $image.Dispose() }
}
