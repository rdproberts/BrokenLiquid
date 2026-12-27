<#
.SYNOPSIS
    Builds what people download: the installer and the portable ZIP (PLAN.md 10).

.DESCRIPTION
    Builds the release preset and puts together in build/package:
      BrokenLiquid/                          the program as it is installed
      BrokenLiquid-Setup.exe                 the installer (always this name, ADR 0009)
      winget/                                manifests for manual submission
      BrokenLiquid-<version>-portable.zip    the same without an installer; settings stay beside it
      BrokenLiquid-<version>-symbols.zip     to read crash dumps with; kept, not published
      SHA256SUMS.txt

    Every DLL a program needs has to be in the package or be part of Windows: this is checked, and
    the packaged programs are then run with nothing but Windows on the PATH.

    Signing: set BL_SIGN_COMMAND to a command that signs the file put in place of "{0}", for example
      signtool sign /fd sha256 /tr http://timestamp.acs.microsoft.com /td sha256 /a "{0}"
    The programs, our installer and its uninstaller are then signed. Without it nothing is.

    The installer needs Inno Setup 6: ISCC.exe on the PATH, in BL_ISCC or in .toolchain/inno.

.EXAMPLE
    ./scripts/package.ps1
    ./scripts/package.ps1 -Preset windows-arm64
.EXAMPLE
    ./scripts/package.ps1 -NoBuild -NoInstaller
.EXAMPLE
    ./scripts/package.ps1 -NoGraphics   # without OpenGL 3.3, as on a hosted runner: the window opens no part
#>
param(
    [string]$Preset = '',
    [switch]$NoBuild,
    [switch]$NoInstaller,
    [switch]$NoGraphics
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Preset) {
    $userPresets = Join-Path $root 'CMakeUserPresets.json'
    $Preset = if ((Test-Path $userPresets) -and (Get-Content $userPresets -Raw) -match '"release-local"') { 'release-local' } else { 'release' }
}
$bin = Join-Path $root "build/$Preset/bin"
$arm = $Preset -eq 'windows-arm64'
$arch = if ($arm) { 'arm64' } else { 'x64' }
$suffix = if ($arm) { '-arm64' } else { '' }
$out = Join-Path $root "build/package$suffix"
$stage = Join-Path $out 'BrokenLiquid'

if (-not $NoBuild) {
    & (Join-Path $PSScriptRoot 'build.ps1') -Preset $Preset
    if ($LASTEXITCODE) { throw 'The build failed.' }
}
$version = (Select-String -Path (Join-Path $root 'CMakeLists.txt') -Pattern '^\s+VERSION (\S+)' | Select-Object -First 1).Matches.Groups[1].Value
Write-Host "`n=== BrokenLiquid $version ===" -ForegroundColor Cyan

# --- The program folder ---------------------------------------------------------------------------
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory $stage | Out-Null
$skip = '\.(pdb|ilk|lib|exp|ipdb|iobj)$'
Get-ChildItem $bin -File | Where-Object { $_.Name -notmatch $skip -and $_.Name -notin 'portable.flag', 'make_icons.exe' } |
    Copy-Item -Destination $stage
foreach ($folder in 'iconengines', 'imageformats', 'platforms', 'styles', 'tls', 'python') {
    $from = Join-Path $bin $folder
    $to = Join-Path $stage $folder
    if ($arm -and $folder -ne 'python') {
        # The cross build copies Qt's plug-in folders complete with their debug symbols.
        New-Item -ItemType Directory $to | Out-Null
        Get-ChildItem $from -File -Filter '*.dll' | Copy-Item -Destination $to
    } else {
        Copy-Item -Recurse $from $to
    }
}
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stage 'LICENSE.txt')

# The C++ runtime beside the programs: a new PC may not have it.
if (-not $env:VCToolsRedistDir) { # -NoBuild: the developer environment has not been entered
    & (Join-Path $PSScriptRoot 'vsenv.ps1') -Arch $arch
}
$runtime = Get-ChildItem (Join-Path $env:VCToolsRedistDir $arch) -Directory -Filter 'Microsoft.VC*.CRT' | Select-Object -First 1
Get-ChildItem $runtime.FullName -Filter '*.dll' | Where-Object {
    # The ARM64 redist also carries an x64-facing ARM64X helper. Native ARM64 does not import it.
    $_.Name -match '^(msvcp140|vcruntime140)' -and -not ($arm -and $_.Name -eq 'vcruntime140_1.dll')
} | Copy-Item -Destination $stage

# --- Licences -------------------------------------------------------------------------------------
$licences = New-Item -ItemType Directory (Join-Path $stage 'licenses')
$installed = (Select-String -LiteralPath (Join-Path $root "build/$Preset/CMakeCache.txt") `
    -Pattern '^VCPKG_INSTALLED_DIR:[^=]+=(.+)$' | Select-Object -First 1).Matches.Groups[1].Value
$status = Get-Content (Join-Path $installed 'vcpkg/status') -Raw
$buildOnly = '^(vcpkg-|gtest$|pkgconf$|egl-registry$|opengl)'
$rows = foreach ($copyright in Get-ChildItem (Join-Path $installed "$arch-windows-rel/share") -Recurse -Depth 1 -Filter 'copyright') {
    $name = $copyright.Directory.Name
    if ($name -match $buildOnly) { continue }
    Copy-Item $copyright.FullName (Join-Path $licences "$name.txt")
    $of = [regex]::Match($status, "(?m)^Package: $([regex]::Escape($name))\r?\nVersion: (\S+)").Groups[1].Value
    if (-not $of) { $of = [regex]::Match($status, "(?ms)^Package: $([regex]::Escape($name))\r?\n(?:(?!^Package:).)*?^Version: (\S+)").Groups[1].Value }
    '  {0,-18} {1}' -f $name, $of
}
$qt = [regex]::Match($status, '(?m)^Package: qtbase\r?\nVersion: (\S+)').Groups[1].Value
$occt = [regex]::Match($status, '(?m)^Package: opencascade\r?\nVersion: (\S+)').Groups[1].Value
@"
BrokenLiquid $version is free software under the MIT licence (LICENSE.txt in the folder above).

It is built with the libraries below. The licence of each is in the file of its name in this folder.

$($rows -join "`r`n")

Qt $qt (qtbase, qtsvg) is used under the GNU Lesser General Public License, version 3, and Open CASCADE
Technology $occt (opencascade) under the GNU Lesser General Public License, version 2.1, with the Open
CASCADE exception. Both are separate DLLs (Qt6*.dll, TK*.dll, and the folders iconengines, imageformats,
platforms, styles and tls): you may replace them with your own builds of the same version.

Their sources, unchanged but for the patches of the vcpkg ports named here:
  Qt                 https://download.qt.io/archive/qt/
  Open CASCADE       https://github.com/Open-Cascade-SAS/OCCT
  Ports and patches  https://github.com/microsoft/vcpkg (the commit is "builtin-baseline" in vcpkg.json);
                     that of opencascade is in cmake/ports of BrokenLiquid's own source
BrokenLiquid's own source, with everything needed to build all of it:
  https://github.com/rdproberts/BrokenLiquid

The msvcp140 and vcruntime140 DLLs are the Microsoft Visual C++ runtime, distributed under the licence
terms of Visual Studio.
"@ | Set-Content (Join-Path $licences 'README.txt') -Encoding utf8

# --- Is everything there? -------------------------------------------------------------------------
$windows = @('advapi32', 'authz', 'bcrypt', 'cfgmgr32', 'comctl32', 'comdlg32', 'crypt32', 'cryptbase', 'd2d1', 'd3d9', 'd3d11', 'd3d12', 'dbghelp',
    'dcomp', 'dnsapi', 'dwmapi', 'dwrite', 'dxgi', 'gdi32', 'hid', 'icuuc', 'imm32', 'iphlpapi', 'kernel32', 'mpr', 'ncrypt', 'netapi32', 'ntdll', 'ole32',
    'oleaut32', 'opengl32', 'pdh', 'powrprof', 'propsys', 'psapi', 'rpcrt4', 'secur32', 'setupapi', 'shcore', 'shell32', 'shlwapi', 'synchronization',
    'ucrtbase', 'uiautomationcore', 'user32', 'userenv', 'uxtheme', 'version', 'windowscodecs', 'winhttp', 'winmm', 'winspool.drv', 'wintrust', 'ws2_32', 'wsock32', 'wtsapi32', 'runtimeobject')
$missing = @()
do { # plugins need libraries of their own: those are fetched, and may need more
    $fetched = $false
    $ours = Get-ChildItem $stage -Recurse -File | Where-Object { $_.Extension -in '.exe', '.dll', '.pyd' }
    $missing = foreach ($file in $ours) {
        foreach ($line in & dumpbin /nologo /dependents $file.FullName) {
            if ($line -notmatch '^\s+(\S+\.(dll|drv|pyd))$') { continue }
            $needs = $Matches[1]
            if ((Test-Path (Join-Path $stage $needs)) -or (Test-Path (Join-Path $file.DirectoryName $needs))) { continue }
            if (($needs -replace '\.dll$', '') -in $windows -or $needs -match '^(api|ext)-ms-') { continue }
            $library = Join-Path $installed "$arch-windows-rel/bin/$needs"
            if (Test-Path $library) {
                Copy-Item $library $stage
                Write-Host "added $needs for $($file.Name)"
                $fetched = $true
            }
            else { "$($file.Name) needs $needs" }
        }
    }
} while ($fetched)
if ($missing) { throw "Not in the package and not part of Windows:`n  $($missing -join "`n  ")" }
Write-Host "$($ours.Count) programs and libraries, all they need is there"

# Check every binary in the staged folder, including plugins and Python extensions.
if ($arm) {
    foreach ($file in $ours) {
        $headers = & dumpbin /nologo /headers $file.FullName
        if ($LASTEXITCODE -or -not ($headers -match '^\s*AA64 machine\b')) {
            throw "Expected an ARM64 binary in $($file.FullName)"
        }
    }
    Write-Host "Verified ARM64 headers on $($ours.Count) files. Run the package on ARM64 hardware."
} else {
    # Run the x64 package with only the system directories on PATH.
    $path = $env:PATH
    try {
        $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
        $test = New-Item -ItemType Directory -Force (Join-Path $root 'build/package-test')
        @'
import sys, ssl, sqlite3, ctypes
import os
import brokenliquid as bl
os.chdir(os.path.dirname(__file__))
part = bl.new_part()
sk = part.sketch()
sk.rectangle_center((0, 0), 80, 50)
base = part.extrude(sk, 10)
part.hole(base.end_cap, [(0, 0)], size="M6")
part.save("test.blpart")
part.export("test.step")
bl.auto_drawing(part).export("test.pdf")
print("made with", sys.version.split()[0])
'@ | Set-Content (Join-Path $test 'test.py') -Encoding utf8
        & (Join-Path $stage 'blcli.exe') run (Join-Path $test 'test.py')
        if ($LASTEXITCODE) { throw 'The packaged blcli does not work.' }
        $shot = Join-Path $test 'window.png'
        $flag = New-Item -ItemType File (Join-Path $stage 'portable.flag') # no settings of this PC
        $smoke = @('--new-instance', '--nosplash', '--smoke-test', "`"$shot`"")
        if ($env:QT_QPA_PLATFORM -eq 'offscreen') {
            # Opening a file waits for the first rendered frame. Offscreen, build a part in the window.
            $smoke += '--smoke-demo', 'part-export'
        } elseif (-not $NoGraphics) {
            $smoke += "`"$(Join-Path $test 'test.blpart')`""
        }
        $app = Start-Process (Join-Path $stage 'BrokenLiquid.exe') -WindowStyle Hidden -ArgumentList $smoke -PassThru
        if (-not $app.WaitForExit(20000)) {
            $app.Kill()
            throw 'The packaged window did not finish its smoke test within 20 seconds.'
        }
        if ($app.ExitCode) { throw "The packaged BrokenLiquid.exe ended with $($app.ExitCode)." }
        if ($env:QT_QPA_PLATFORM -eq 'offscreen') {
            $logs = Join-Path $stage 'userdata/local/logs/*.log'
            if (-not (Select-String -Path $logs -SimpleMatch 'demo part-export: step ok')) {
                throw 'The packaged window did not export the test part.'
            }
            Write-Host 'Packaged window exported the demo part as STEP.'
        }
        Remove-Item -Recurse -Force (Join-Path $stage 'userdata')
        Remove-Item $flag
        Write-Host "Both programs run on their own (window: $shot)"
    }
    finally { $env:PATH = $path }
}

# --- Signing --------------------------------------------------------------------------------------
function Invoke-Sign([string]$File) {
    if (-not $env:BL_SIGN_COMMAND) { return }
    Invoke-Expression "& $($env:BL_SIGN_COMMAND -f $File)"
    if ($LASTEXITCODE) { throw "Signing $File failed." }
}
foreach ($program in 'BrokenLiquid.exe', 'blcli.exe', 'BrokenLiquidThumbnails.dll') { Invoke-Sign (Join-Path $stage $program) }
if (-not $env:BL_SIGN_COMMAND) { Write-Warning 'Nothing is signed (BL_SIGN_COMMAND is not set): Windows will warn about the installer.' }

# --- What is downloaded ---------------------------------------------------------------------------
Add-Type -AssemblyName System.IO.Compression.FileSystem
$flag = New-Item -ItemType File (Join-Path $stage 'portable.flag')
[IO.Compression.ZipFile]::CreateFromDirectory($stage, (Join-Path $out "BrokenLiquid-$version$suffix-portable.zip"), 'SmallestSize', $true)
Remove-Item $flag
$symbols = New-Item -ItemType Directory (Join-Path $out 'symbols')
Copy-Item (Join-Path $bin 'BrokenLiquid.pdb'), (Join-Path $bin 'blcli.pdb'), (Join-Path $bin 'BrokenLiquidThumbnails.pdb') $symbols
[IO.Compression.ZipFile]::CreateFromDirectory($symbols, (Join-Path $out "BrokenLiquid-$version$suffix-symbols.zip"), 'SmallestSize', $false)
Remove-Item -Recurse -Force $symbols

if (-not $NoInstaller) {
    $iscc = @($env:BL_ISCC, (Join-Path $root '.toolchain/inno/ISCC.exe'), (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source) |
        Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if (-not $iscc) { throw 'Inno Setup 6 (ISCC.exe) was not found: install it, set BL_ISCC, or use -NoInstaller.' }
    $arguments = @('/Qp', "/DVersion=$version", "/DSource=$stage", "/O$out")
    if ($arm) { $arguments += '/DTargetArm64' }
    if ($env:BL_SIGN_COMMAND) { # Inno signs the setup and the uninstaller itself; $f is the file, $q a quote
        $arguments += "/Ssigner=$(($env:BL_SIGN_COMMAND -f '$f').Replace('"', '$q'))", '/DSigned'
    }
    & $iscc @arguments (Join-Path $root 'installer/BrokenLiquid.iss')
    if ($LASTEXITCODE) { throw 'The installer could not be built.' }
    if (-not $arm) { & (Join-Path $PSScriptRoot 'winget.ps1') -Folder $out -Version $version }
}

$files = Get-ChildItem $out -File
$files | ForEach-Object { '{0}  {1}' -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower(), $_.Name } |
    Set-Content (Join-Path $out 'SHA256SUMS.txt') -Encoding ascii
$size = (Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum
Write-Host ("`nInstalled: {0:n0} MB" -f ($size / 1MB))
$files | ForEach-Object { Write-Host ('{0,-40} {1,7:n1} MB' -f $_.Name, ($_.Length / 1MB)) }
