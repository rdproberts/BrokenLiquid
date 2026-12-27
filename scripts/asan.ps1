<#
.SYNOPSIS
    The memory-safety check (PLAN.md 11.4): an AddressSanitizer build that runs every test, then
    the app through its demos and its benchmark mode.

.DESCRIPTION
    Builds the asan preset (asan-local when CMakeUserPresets.json defines it) into build/<preset>
    and runs every test, the fuzz tests included. Then, unless -NoApp, it starts the app once for
    each demo in -Demos and once in --bench mode, which together open parts, sketch, preview and
    build features and turn the view. A sanitizer report ends the program that hit it and stops
    the script; logs and screenshots go to build/<preset>/asan-runs. The app runs in portable mode
    there, away from your own settings and recent files.

    MSVC's AddressSanitizer finds use-after-free, heap, stack and global buffer overruns and double
    frees in this project's code (the dependencies are not instrumented). It does not find leaks.
    It needs the "C++ AddressSanitizer" component of the Visual Studio build tools.

    Run it at each phase end and after changes to file reading, naming, or anything that manages
    memory by hand.

.EXAMPLE
    ./scripts/asan.ps1           # build, test, app demos
    ./scripts/asan.ps1 -NoApp    # build and test only
    ./scripts/asan.ps1 -NoTests  # build, then only the app runs (when the tests failed only on time
                                 # limits, which a busy machine can miss under the sanitizer)
#>
param(
    [string]$Preset = '',
    [switch]$NoApp,
    [switch]$NoTests,
    [string[]]$Demos = @('', 'sketch-edit', 'part-fillet', 'part-shell', 'part-draft', 'revolve', 'sweep', 'loft',
                         'sketch-convert', 'learn-part', 'learn-assembly', 'learn-drawing', 'part-ui-mouse',
                         'part-ui-menu', 'save-changed', 'save-elsewhere', 'changed-on-disk', 'recover-signout', 'recover', 'python',
                         'assembly-ui-menu', 'assembly-mate', 'assembly-move', 'assembly-interference',
                         'assembly-step', 'assembly-measure', 'assembly-nested', 'assembly-mass', 'assembly-isolate',
                         'drawing', 'drawing-assembly-balloon', 'drawing-dimension-edit', 'drawing-section',
                         'drawing-detail', 'drawing-palette', 'drawing-drag', 'drawing-issues', 'drawing-export', 'drawing-sheets')
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Preset) {
    $user = Join-Path $root 'CMakeUserPresets.json'
    $Preset = if ((Test-Path $user) -and ((Get-Content $user -Raw) -match '"asan-local"')) { 'asan-local' } else { 'asan' }
}

& (Join-Path $PSScriptRoot 'build.ps1') -Preset $Preset -Test:(-not $NoTests)
if ($NoApp) {
    Write-Host 'AddressSanitizer: every test passed.'
    exit 0
}

$bin = Join-Path $root "build/$Preset/bin"
$out = Join-Path $root "build/$Preset/asan-runs"
New-Item -ItemType Directory -Force $out | Out-Null
New-Item -ItemType File -Force (Join-Path $bin 'portable.flag') | Out-Null

# One app run; fails on a non-zero exit or a sanitizer report in its output.
function Invoke-App([string]$Name, [string[]]$Arguments) {
    $log = Join-Path $out "$Name.log"
    Write-Host "App: $Name"
    $p = Start-Process (Join-Path $bin 'BrokenLiquid.exe') -WorkingDirectory $bin -PassThru -Wait `
        -ArgumentList $Arguments -RedirectStandardOutput (Join-Path $out "$Name.out.log") -RedirectStandardError $log
    if (Select-String -Path $log -Pattern 'ERROR: AddressSanitizer' -Quiet) {
        throw "AddressSanitizer report in the app run '$Name': $log"
    }
    if ($p.ExitCode -ne 0) {
        throw "The app run '$Name' failed (exit code $($p.ExitCode)); see $log"
    }
}

foreach ($demo in $Demos) {
    $name = if ($demo) { $demo } else { 'home' }
    $arguments = @('--smoke-test', (Join-Path $out "$name.png"))
    if ($demo) { $arguments += @('--smoke-demo', $demo) }
    Invoke-App $name $arguments
}
Invoke-App 'bench' @('--bench', (Join-Path $out 'bench.json'))
Write-Host "AddressSanitizer: $(if ($NoTests) { 'no tests run;' } else { 'every test and' }) $($Demos.Count + 1) app runs passed."
