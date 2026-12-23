<#
.SYNOPSIS
    The check before a commit (PLAN.md 11.3): build, run every test, and run the benchmarks when
    the change can move them.

.DESCRIPTION
    While working, build only (./scripts/build.ps1) and run single tests when chasing a failure;
    run this once before committing. The benchmarks run when a changed file is in code that
    decides speed or memory (kernel, doc, sketch, assembly, render, the app's startup, the benchmarks
    themselves, dependencies and build settings), or with -Bench; -NoBench skips them.

.EXAMPLE
    ./scripts/check.ps1            # build, test, benchmarks if the change needs them
    ./scripts/check.ps1 -Bench     # always run the benchmarks too
#>
param(
    [string]$Preset = '',
    [switch]$Bench,
    [switch]$NoBench
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

& (Join-Path $PSScriptRoot 'build.ps1') -Preset $Preset -Test

# Changed against the last commit, staged or not, plus new files.
$changed = @(git -C $root diff --name-only HEAD) + @(git -C $root ls-files --others --exclude-standard)
$sensitive = $changed | Where-Object {
    $_ -match '^(src/(kernel|doc|sketch|assembly|drawing|render|app)/|src/ui/(DocumentView|MainWindowBench)\.|bench/|vcpkg(-configuration)?\.json|cmake/|CMakeLists\.txt|src/CMakeLists\.txt|CMakePresets\.json)'
}
if ($NoBench -or (-not $Bench -and -not $sensitive)) {
    $why = if ($NoBench) { '-NoBench' } else { 'nothing performance-sensitive changed' }
    Write-Host "Tests passed. Benchmarks skipped ($why)."
    exit 0
}
if ($sensitive) {
    Write-Host "Benchmarks: performance-sensitive changes in $(@($sensitive).Count) file(s)."
}
& (Join-Path $PSScriptRoot 'bench.ps1') -Preset $Preset -NoBuild
exit $LASTEXITCODE
