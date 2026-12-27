<#
.SYNOPSIS
  Takes the pictures of README.md again: makes the models of readme_pictures.py, opens each in the
  window and writes the picture to docs/images.

.EXAMPLE
  ./scripts/readme_pictures.ps1 -App build/shots/app              # all of them
  ./scripts/readme_pictures.ps1 -App build/shots/app -Only frame  # one

  -App is a folder with BrokenLiquid.exe and blcli.exe. Use a copy of the build with an empty file
  "portable.flag" beside the programs and no "userdata" folder: it starts with the default settings and
  window size, and leaves yours alone. The window shows for a few seconds for each picture.
#>
param(
    [Parameter(Mandatory)][string]$App,
    [string[]]$Only = @('assembly', 'pulley-unit', 'exploded', 'sheet-metal', 'fasteners', 'frame', 'drawing')
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$App = (Resolve-Path $App).Path
$script = Join-Path $PSScriptRoot 'readme_pictures.py'
$models = Join-Path $root 'build/readme-models'
$images = Join-Path $root 'docs/images'

$env:BL_PICTURE = ''
$env:BL_MCP_WINDOW = 'readme-pictures' # assistants look for the window under another name
& "$App/blcli.exe" run $script $models
if ($LASTEXITCODE) { throw 'The models could not be made.' }

Add-Type -AssemblyName System.Drawing
$env:BL_PICTURE_FOLDER = $models
foreach ($name in $Only) {
    $env:BL_PICTURE = $name
    $window = $name -eq 'assembly' # the others are written by the script: traced, or a drawing sheet
    $shot = $window ? (Join-Path $images "$name.png") : (Join-Path $models 'window.png')
    $run = Start-Process "$App/BrokenLiquid.exe" -PassThru -ArgumentList '--new-instance', '--nosplash',
        '--smoke-test', "`"$shot`"", '--smoke-demo', "`"python-file:$script`""
    if (-not $run.WaitForExit(60000)) {
        $run.Kill()
        throw "$name took more than a minute."
    }
    $picture = $shot
    if (-not $window) { # as large as the page can use, and as JPEG where a PNG would have 2 MB
        $line = $name -eq 'drawing'
        $picture = Join-Path $images ($name + ($line ? '.png' : '.jpg'))
        $image = [System.Drawing.Image]::FromFile((Join-Path $models "$name.png"))
        $small = [System.Drawing.Bitmap]::new(1200, 848)
        $canvas = [System.Drawing.Graphics]::FromImage($small)
        $canvas.InterpolationMode = 'HighQualityBicubic'
        $canvas.DrawImage($image, 0, 0, 1200, 848)
        $small.Save($picture, ($line ? [System.Drawing.Imaging.ImageFormat]::Png : [System.Drawing.Imaging.ImageFormat]::Jpeg))
        $canvas.Dispose(); $small.Dispose(); $image.Dispose()
    }
    Write-Host ('{0,-14} {1:N0} KB' -f $name, ((Get-Item $picture).Length / 1KB))
}
