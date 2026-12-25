<#
.SYNOPSIS
    Runs the benchmarks (PLAN.md 11.3) and compares them with the committed baseline.

.DESCRIPTION
    Builds (unless -NoBuild), then runs
      - bl_bench: rebuilds, sketch solving, files, meshing and the benchmark parts (bench/parts),
        each the median of -Repeat runs after a warm-up;
      - the app's --bench mode, -AppRuns times (the median of each metric is kept): startup,
        memory, viewport frame rate and feature previews. It opens the app's windows for a few
        seconds each run.
    The merged results go to build/bench/latest.json and are printed against bench/baseline.json
    and the PLAN.md 11.2 budgets. Every run is appended to build/bench/history.jsonl (local).

    Exit code 1: slower than the baseline (same machine) by more than -Threshold, or newly over a
    budget (a miss already in the baseline is a known gap, PLAN.md 11.5).

.EXAMPLE
    ./scripts/bench.ps1                          # build, run everything, compare
    ./scripts/bench.ps1 -NoBuild -Filter sketch  # just the sketch scenarios, no app
    ./scripts/bench.ps1 -Filter sketch.,file. -App  # these two groups, and the app
    ./scripts/bench.ps1 -UpdateBaseline          # this run becomes bench/baseline.json
    ./scripts/bench.ps1 -Snapshot phase-3        # also keep it as bench/results/phase-3.json
#>
param(
    [string]$Preset = '',
    [switch]$NoBuild,
    [switch]$NoApp,
    [switch]$App,            # the app's runs too, when there is a -Filter
    [int]$AppRuns = 3,
    [int]$Repeat = 5,
    [string[]]$Filter = @(), # only scenarios with one of these in their name; 'none' for the app alone
    [double]$Threshold = 0.2,
    [switch]$UpdateBaseline,
    [string]$Snapshot = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Preset) {
    $Preset = if (Test-Path (Join-Path $root 'CMakeUserPresets.json')) { 'dev-local' } else { 'dev' }
}

if (-not $NoBuild) {
    & (Join-Path $PSScriptRoot 'build.ps1') -Preset $Preset
}

$bin = Join-Path $root "build/$Preset/bin"
$out = Join-Path $root 'build/bench'
New-Item -ItemType Directory -Force $out | Out-Null
$env:TEMP = $env:TMP = Join-Path $out 'tmp' # temporary files of the runs stay in the build folder
New-Item -ItemType Directory -Force $env:TEMP | Out-Null
$runner = Join-Path $bin 'bl_bench.exe'
if (-not (Test-Path $runner)) { throw "No benchmark runner at $runner (build with BL_BUILD_BENCH=ON)." }

# What is measured: the commit, and whether the working tree differs from it.
$label = (git -C $root rev-parse --short HEAD).Trim()
if (git -C $root status --porcelain) { $label += '+changes' }
if ($Filter) { $label += ' (some)' }

# --- The runner ---------------------------------------------------------------------------------
$inputs = @()
if ("$Filter" -ne 'none') {
    $core = Join-Path $out 'core.json'
    Remove-Item $core -ErrorAction SilentlyContinue
    $runArgs = @('--repeat', $Repeat, '--out', $core)
    if ($Filter) { $runArgs += @('--filter', ($Filter -join ',')) }
    & $runner @runArgs
    if ($LASTEXITCODE -ne 0) { throw "bl_bench failed ($LASTEXITCODE)" }
    $inputs += $core
}

# --- The app --------------------------------------------------------------------------------------
if ($App -or (-not $NoApp -and -not $Filter)) {
    for ($i = 1; $i -le $AppRuns; $i++) {
        $json = Join-Path $out "app-$i.json"
        Remove-Item $json -ErrorAction SilentlyContinue
        Write-Host "App run $i of $AppRuns..."
        $p = Start-Process (Join-Path $bin 'BrokenLiquid.exe') -WorkingDirectory $bin -PassThru -Wait `
            -ArgumentList '--bench', $json `
            -RedirectStandardOutput (Join-Path $out "app-$i.out.log") -RedirectStandardError (Join-Path $out "app-$i.log")
        if ($p.ExitCode -ne 0 -or -not (Test-Path $json)) {
            throw "The app's --bench run $i failed (exit code $($p.ExitCode)); see $out/app-$i.log"
        }
        $inputs += $json
    }
}

# --- Report ---------------------------------------------------------------------------------------
$latest = Join-Path $out 'latest.json'
$baseline = Join-Path $root 'bench/baseline.json'
& $runner --report @inputs --baseline $baseline --threshold $Threshold --out $latest `
    --history (Join-Path $out 'history.jsonl') --label $label
$verdict = $LASTEXITCODE
if ($verdict -eq 2) { throw 'The report failed.' }

if ($UpdateBaseline) {
    if ($Filter -or $NoApp) { throw 'A baseline needs every metric: run without -Filter and -NoApp.' }
    Copy-Item $latest $baseline -Force
    Write-Host "Baseline updated: $baseline (say why in the commit)."
    $verdict = 0 # measured on purpose: the new numbers are the reference now
}
if ($Snapshot) {
    $dir = Join-Path $root 'bench/results'
    New-Item -ItemType Directory -Force $dir | Out-Null
    Copy-Item $latest (Join-Path $dir "$Snapshot.json") -Force
    Write-Host "Snapshot saved: bench/results/$Snapshot.json"
}
exit $verdict
