# Write the three release manifests beside the finished installer. Submission is a release step.
param(
    [Parameter(Mandatory)][string]$Folder,
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version
)
$ErrorActionPreference = 'Stop'
$id = 'BrokenLiquid.BrokenLiquid'
$schema = '1.12.0'
$project = 'https://github.com/rdproberts/BrokenLiquid'
$file = 'BrokenLiquid-Setup.exe'
$hash = (Get-FileHash -LiteralPath (Join-Path $Folder $file) -Algorithm SHA256).Hash
$dir = New-Item -ItemType Directory -Force (Join-Path $Folder 'winget')
$header = @"
PackageIdentifier: $id
PackageVersion: $Version
"@

@"
# yaml-language-server: `$schema=https://aka.ms/winget-manifest.version.$schema.schema.json

$header
DefaultLocale: en-US
ManifestType: version
ManifestVersion: $schema
"@ | Set-Content -LiteralPath (Join-Path $dir "$id.yaml") -Encoding utf8

@"
# yaml-language-server: `$schema=https://aka.ms/winget-manifest.defaultLocale.$schema.schema.json

$header
PackageLocale: en-US
Publisher: BrokenLiquid
PublisherUrl: $project
PublisherSupportUrl: $project/issues
PackageName: BrokenLiquid
PackageUrl: $project
License: MIT
LicenseUrl: $project/blob/v$Version/LICENSE
ShortDescription: Design parametric parts, assemblies and drawings on your computer.
ReleaseNotesUrl: $project/releases/tag/v$Version
ManifestType: defaultLocale
ManifestVersion: $schema
"@ | Set-Content -LiteralPath (Join-Path $dir "$id.locale.en-US.yaml") -Encoding utf8

@"
# yaml-language-server: `$schema=https://aka.ms/winget-manifest.installer.$schema.schema.json

$header
InstallerType: inno
Scope: user
InstallModes:
- interactive
- silent
- silentWithProgress
InstallerSwitches:
  Silent: /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-
  SilentWithProgress: /SILENT /SUPPRESSMSGBOXES /NORESTART /SP-
UpgradeBehavior: install
FileExtensions:
- blpart
- blasm
- bldraw
Installers:
- Architecture: x64
  InstallerUrl: $project/releases/download/v$Version/$file
  InstallerSha256: $hash
  ProductCode: '{4A5A20D7-A300-4045-A109-1498EC712D57}_is1'
ManifestType: installer
ManifestVersion: $schema
"@ | Set-Content -LiteralPath (Join-Path $dir "$id.installer.yaml") -Encoding utf8
