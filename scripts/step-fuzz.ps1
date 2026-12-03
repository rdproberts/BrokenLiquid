<#
.SYNOPSIS
    Longer fuzz search of the STEP, IGES or BREP importer, each damaged file in a process of its own.

.DESCRIPTION
    The unit tests StepFuzz.DamagedFilesFailCleanly import their damaged files in one process, and
    stop trying after the first one that faults the reader (later imports are refused until a
    restart). This script writes many damaged files (BL_FUZZ_WRITE_DIR), then imports each in a
    fresh test process (StepFuzzFile.OneFile with BL_STEP_FILE) and counts the outcomes per kind of
    damage: ok, error (failed with a reason), fault (the reader faulted, caught), and anything
    else: hang (killed after the timeout) or crash. Only the last two are bugs.

    Kinds: 0 bytes flipped, 1 cut off, 2 lines dropped, 3 lines repeated, 4 digits changed.

    Build first (./scripts/build.ps1).

.EXAMPLE
    ./scripts/step-fuzz.ps1                       # 400 files, seed 5
    ./scripts/step-fuzz.ps1 -Rounds 2000 -Seed 11
    ./scripts/step-fuzz.ps1 -Format iges
#>
param(
    [int]$Rounds = 400,
    [int]$Seed = 5,
    [ValidateSet('step', 'iges', 'brep')][string]$Format = 'step',
    [string]$Preset = '',
    [int]$TimeoutSeconds = 20
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Preset) {
    $Preset = if (Test-Path (Join-Path $root 'CMakeUserPresets.json')) { 'dev-local' } else { 'dev' }
}
$exe = Join-Path $root "build/$Preset/bin/bl_tests.exe"
if (-not (Test-Path $exe)) { throw "No ${exe}: build first (./scripts/build.ps1)." }

$dir = Join-Path $root "build/step-fuzz/$Format-seed-$Seed"
New-Item -ItemType Directory -Force $dir | Out-Null

$env:BL_FUZZ_WRITE_DIR = $dir
$env:BL_FUZZ_ROUNDS = "$Rounds"
$env:BL_FUZZ_SEED = "$Seed"
try {
    & $exe "--gtest_filter=Formats/StepFuzz.DamagedFilesFailCleanly/$Format" | Out-Null
} finally {
    Remove-Item Env:BL_FUZZ_WRITE_DIR, Env:BL_FUZZ_ROUNDS, Env:BL_FUZZ_SEED -ErrorAction SilentlyContinue
}

$results = foreach ($file in Get-ChildItem $dir -Filter "*.$Format" | Sort-Object Name) {
    $kind = if ($file.Name -match '_k(\d)') { [int]$Matches[1] } else { -1 }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = '--gtest_filter=StepFuzzFile.OneFile'
    $psi.UseShellExecute = $false
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $psi.EnvironmentVariables['BL_STEP_FILE'] = $file.FullName
    $p = [System.Diagnostics.Process]::Start($psi)
    $err = $p.StandardError.ReadToEndAsync()
    $out = $p.StandardOutput.ReadToEndAsync()
    if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
        $p.Kill()
        $outcome = 'hang'
    } else {
        $text = $err.Result + $out.Result
        $outcome = if ($text -notmatch 'STATS done') { 'crash (0x{0:X8})' -f $p.ExitCode }
                   elseif ($text -match 'IMPORT done ok=1') { 'ok' }
                   elseif ($text -match 'upset the \w+ reader') { 'fault' }
                   else { 'error' }
    }
    [pscustomobject]@{ File = $file.Name; Kind = $kind; Outcome = $outcome }
}

$results | Group-Object Kind, Outcome | Sort-Object Name | ForEach-Object { '{0,-22} {1}' -f $_.Name, $_.Count }
$bad = @($results | Where-Object { $_.Outcome -notin @('ok', 'error', 'fault') })
if ($bad.Count -gt 0) {
    $bad | ForEach-Object { "{0}: {1}" -f (Join-Path $dir $_.File), $_.Outcome }
    exit 1
}
"No hangs or crashes in $($results.Count) files."
