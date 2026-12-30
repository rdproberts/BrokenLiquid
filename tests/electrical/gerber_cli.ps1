# Run with the built command line program and a temporary output directory.
param([Parameter(Mandatory)][string] $Exe, [Parameter(Mandatory)][string] $OutputDir)
$ErrorActionPreference = 'Stop'
$picture = Join-Path $OutputDir 'gerber-cli.png'
$sample = Join-Path $PSScriptRoot 'data/plots'
$result = & $Exe gerber $sample --picture $picture
if ($LASTEXITCODE -or !($result -match 'Copper,L1,Top') -or !($result -match 'card.drl') -or
    !(Test-Path -LiteralPath $picture) -or (Get-Item -LiteralPath $picture).Length -lt 100) {
    throw "Gerber command did not produce the expected picture and summary. $result"
}
$result
