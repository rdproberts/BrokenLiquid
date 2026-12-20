# Build the static viewer and exercise its geometry code in Node. Uses only cached port sources.
param([switch]$KernelOnly)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$env:TEMP = $env:TMP = Join-Path $root '.tmp'
New-Item -ItemType Directory -Path $env:TEMP -Force | Out-Null
if (-not $env:EMSDK) { $env:EMSDK = Join-Path $root '.toolchain/emsdk-main' }
if (-not $env:VCPKG_ROOT) { throw 'Set VCPKG_ROOT to your vcpkg folder.' }
$env:PATH = $env:PATH.Replace('"', '')
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    $ninja = Get-ChildItem "$env:VCPKG_ROOT/downloads/tools/ninja-*/ninja.exe" | Select-Object -Last 1
    if (-not $ninja) { throw 'Put Ninja on PATH or build the desktop app first.' }
    $env:PATH = $ninja.DirectoryName + ';' + $env:PATH
}
& (Join-Path $env:EMSDK 'emsdk_env.ps1')
$env:EMSCRIPTEN_ROOT = Join-Path $env:EMSDK 'upstream/emscripten'
$env:EMSDK_PYTHON = (Get-Command python.exe).Source
$kernel = Join-Path $root 'build/wasm32'
$ports = Join-Path $kernel 'vcpkg_installed'
$vcpkg = Join-Path $env:VCPKG_ROOT 'vcpkg.exe'
& $vcpkg install 'opencascade[core]:wasm32-emscripten' --classic --no-downloads `
    "--overlay-triplets=$root/web/triplets" "--x-install-root=$ports" `
    "--x-buildtrees-root=$kernel/trees" "--x-packages-root=$kernel/packages"
if ($LASTEXITCODE) { throw 'The WebAssembly kernel did not build.' }
if ($KernelOnly) { return }

$build = Join-Path $kernel 'viewer'
$output = Join-Path $root 'build/web'
$toolchain = Join-Path $env:EMSCRIPTEN_ROOT 'cmake/Modules/Platform/Emscripten.cmake'
cmake -G Ninja -S "$root/web" -B $build "-DCMAKE_TOOLCHAIN_FILE=$toolchain" `
    "-DOCCT=$ports/wasm32-emscripten" "-DWEB_OUTPUT=$output" -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE) { throw 'Could not configure the viewer.' }
cmake --build $build
if ($LASTEXITCODE) { throw 'Could not build the viewer.' }
node "$build/check.js"
if ($LASTEXITCODE) { throw 'The WebAssembly geometry checks failed.' }
Copy-Item -Path "$root/web/index.html", "$root/web/viewer.css", "$root/web/viewer.js" -Destination $output
Get-ChildItem $output -File | Select-Object Name,Length
