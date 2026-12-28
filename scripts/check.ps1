<#
.SYNOPSIS
    The check before a commit (PLAN.md 11.3): builds, and runs the tests and benchmarks the changes
    have to do with. With -All, everything: before a branch is merged into main, and for a release.

.DESCRIPTION
    Looks at which files differ from the last commit (or from -Since) and takes from
    scripts/check-map.psd1 what each of them can affect. A changed test file adds its own tests, a
    changed case file its cases, a new or changed benchmark scenario itself. A file the map does not
    know runs everything. While working, build only (./scripts/build.ps1) and run single tests when
    chasing a failure; run this once before committing.

    The tests run in several groups at once, each with its own folder for temporary files.
    Their output is kept in build/check.

.EXAMPLE
    ./scripts/check.ps1                    # what the uncommitted changes can affect
    ./scripts/check.ps1 -List              # only say what that would be
    ./scripts/check.ps1 -Since origin/main # what this branch can affect
    ./scripts/check.ps1 -All               # every test and every benchmark
    ./scripts/check.ps1 -NoBench           # leave the benchmarks out
#>
param(
    [string]$Preset = '',
    [switch]$All,
    [string]$Since = 'HEAD',
    [string[]]$Files = @(), # as if these files had changed, and no others
    [switch]$List,
    [switch]$NoBuild,
    [switch]$NoBench,
    [int]$Groups = 0,    # of tests at once; 0: two thirds of the processors, 8 at most
    [int]$Minutes = 10   # a group of tests that takes longer hangs
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Preset) {
    $Preset = if (Test-Path (Join-Path $root 'CMakeUserPresets.json')) { 'dev-local' } else { 'dev' }
}
$bin = Join-Path $root "build/$Preset/bin"
$map = Import-PowerShellDataFile (Join-Path $PSScriptRoot 'check-map.psd1')

# --- What the changes can affect ------------------------------------------------------------------
$tests = [System.Collections.Generic.SortedSet[string]]::new()
$bench = [System.Collections.Generic.SortedSet[string]]::new()
$script:app = $false
$why = [ordered]@{} # area -> the first file it is there for

function Add-Area([string]$Name, [string]$File) {
    if ($Name -eq 'everything') { $script:All = $true; $why['everything'] = $File; return }
    if ($why.Contains($Name)) { return }
    $area = $map.Areas[$Name]
    if (-not $area) { throw "scripts/check-map.psd1 has no area '$Name'." }
    $why[$Name] = $File
    foreach ($t in $area.Tests) { [void]$tests.Add($t) }
    foreach ($c in $area.Cases) { [void]$tests.Add("*PythonCases.Pass/$c") }
    foreach ($b in $area.Bench) { [void]$bench.Add($b) }
    if ($area.App) { $script:app = $true }
    foreach ($a in $area.Areas) { Add-Area $a $File }
}

if ($Files) {
    $changed = @($Files -replace '\\', '/')
} else {
    $changed = @(git -C $root -c core.quotepath=off diff --name-only $Since)
    if ($LASTEXITCODE) { throw "git cannot compare with '$Since'." }
    $changed = @($changed + @(git -C $root -c core.quotepath=off ls-files --others --exclude-standard) | Sort-Object -Unique)
}
$toBuild = $All
foreach ($file in $changed) {
    if ($file -match '^(src|tests|bench|spikes|resources|cmake|web)/|^(CMake|vcpkg)|^docs/help') { $toBuild = $true }
    $rule = $map.Rules | Where-Object { $file -match $_.Files } | Select-Object -First 1
    if (-not $rule) { Write-Host "No rule in check-map.psd1 for ${file}: everything runs."; Add-Area 'everything' $file; continue }
    foreach ($area in $rule.Areas) { Add-Area $area $file }

    $path = Join-Path $root $file
    if (-not (Test-Path $path)) { continue } # deleted
    if ($file -match '^tests/(electrical/)?test_\w+\.cpp$') {
        foreach ($m in Select-String -Path $path -Pattern '^TEST(_F|_P)?\(\s*(\w+)' ) {
            $suite = $m.Matches[0].Groups[2].Value
            $pattern = if ($m.Matches[0].Groups[1].Value -eq '_P') { "*$suite.*" } else { "$suite.*" }
            [void]$tests.Add($pattern)
        }
    } elseif ($file -match '^tests/cases/(\w+)\.py$' -and $Matches[1] -ne 'common') {
        [void]$tests.Add("*PythonCases.Pass/$($Matches[1])")
        if (Select-String -Path $path -Pattern '^def slow_case_' -Quiet) { [void]$tests.Add("*PythonCases.Pass/$($Matches[1])_slow_*") }
    } elseif ($file -match '^tests/acceptance/(\w+)\.py$') {
        [void]$tests.Add("*Acceptance.Phase8/$($Matches[1])")
        [void]$bench.Add("acceptance.$($Matches[1])")
    } elseif ($file -match '^bench/(main|Acceptance|Electrical)\.cpp$') {
        # The scenarios whose names are in the changed lines: every line of a file git does not know yet.
        $lines = if (git -C $root ls-files -- $file) {
            git -C $root diff -U0 $Since -- $file | Where-Object { $_ -match '^\+[^+]' }
        } else { Get-Content $path }
        foreach ($m in [regex]::Matches(($lines -join "`n"), '"([a-z]+\.[a-z0-9][\w.-]*)')) { [void]$bench.Add($m.Groups[1].Value) }
    }
}

# --- Say what runs --------------------------------------------------------------------------------
if ($All) {
    Write-Host "Everything: every test$(if (-not $NoBench) { ' and every benchmark' })$(if ($why['everything']) { ", because of $($why['everything'])" })."
} else {
    Write-Host "$($changed.Count) changed file(s)$(if (-not $Files) { " against $Since" })."
    foreach ($area in $why.Keys) { Write-Host ('  {0,-10} for {1}' -f $area, $why[$area]) }
    Write-Host "Tests:      $(if ($tests.Count) { $tests -join ' ' } else { 'none' })"
    Write-Host "Benchmarks: $(if ($NoBench) { 'none (-NoBench)' } elseif ($bench.Count -or $script:app) { (@($bench) + $(if ($script:app) { 'the app' })) -join ' ' } else { 'none' })"
    if ($changed -match '^src/(ui|app|render)/') { Write-Host 'The window has no tests of its own: look at the change in the app.' }
}
if ($List) { exit 0 }

# --- Build ----------------------------------------------------------------------------------------
if (-not $toBuild) { Write-Host 'Nothing to build or test.'; exit 0 }
if (-not $NoBuild) { & (Join-Path $PSScriptRoot 'build.ps1') -Preset $Preset }

# --- The map still fits ---------------------------------------------------------------------------
$program = Join-Path $bin 'bl_tests.exe'
$out = Join-Path $root 'build/check'
New-Item -ItemType Directory -Force $out | Out-Null
$oldTemp = $env:TEMP
$known = [System.Collections.Generic.List[string]]::new()
$suite = ''
foreach ($line in (& $program --gtest_list_tests)) {
    if ($line -match '^(\S+\.)(\s|$)') { $suite = $Matches[1] }
    elseif ($line -match '^\s+(\S+)') { $known.Add($suite + $Matches[1]) }
}
if (-not $known.Count) { throw "$program lists no tests." }
$scenarios = @(& (Join-Path $bin 'bl_bench.exe') --list | ForEach-Object { ($_ -split '\s+')[0] })
$stale = foreach ($name in $map.Areas.Keys) {
    $area = $map.Areas[$name]
    foreach ($t in @($area.Tests) + @($area.Cases | Where-Object { $_ } | ForEach-Object { "*PythonCases.Pass/$_" })) {
        if ($t -and -not ($known -clike $t)) { "$name names the test $t" }
    }
    foreach ($b in $area.Bench) { if (-not ($scenarios | Where-Object { $_.Contains($b) })) { "$name names the benchmark $b" } }
}
if ($stale) { throw "scripts/check-map.psd1 is out of date: $($stale -join '; '), which is not there." }

# --- Tests ----------------------------------------------------------------------------------------
$filter = if ($All) { '*' } else { $tests -join ':' }
$chosen = if ($All) { $known } else { @($known | Where-Object { $name = $_; $tests | Where-Object { $name -clike $_ } | Select-Object -First 1 }) }
if ($chosen.Count) {
    if (-not $Groups) { $Groups = [math]::Max(1, [math]::Min(8, [math]::Floor([Environment]::ProcessorCount * 2 / 3))) }
    $Groups = [math]::Min($Groups, $chosen.Count)
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    # Damaged files can leave the STEP reader refusing every later file of its process: that test gets one of its own.
    $alone = '*StepFuzz.*'
    $filters = @("$filter-$alone") * $Groups
    if ($chosen -clike $alone) { $filters += $alone }
    $running = for ($i = 0; $i -lt $filters.Count; $i++) {
        $temp = Join-Path $out "tmp-$i"
        New-Item -ItemType Directory -Force $temp | Out-Null
        $env:TEMP = $env:TMP = $temp
        $env:GTEST_TOTAL_SHARDS = if ($i -lt $Groups) { $Groups } else { $null }
        $env:GTEST_SHARD_INDEX = if ($i -lt $Groups) { $i } else { $null }
        $log = Join-Path $out "tests-$i.log"
        $p = Start-Process $program -ArgumentList "--gtest_filter=$($filters[$i])" -WorkingDirectory $temp -NoNewWindow -PassThru `
            -RedirectStandardOutput $log -RedirectStandardError (Join-Path $out "tests-$i.err.log")
        [void]$p.Handle # or its exit code is lost
        [pscustomobject]@{ Process = $p; Log = $log }
    }
    $env:TEMP = $env:TMP = $oldTemp
    $env:GTEST_TOTAL_SHARDS = $env:GTEST_SHARD_INDEX = $null
    $bad = 0
    foreach ($r in $running) {
        $left = [math]::Max(1, $Minutes * 60000 - $clock.ElapsedMilliseconds)
        $hung = -not $r.Process.WaitForExit([int]$left)
        if ($hung) { $r.Process.Kill(); $r.Process.WaitForExit() }
        if (-not $hung -and $r.Process.ExitCode -eq 0) { continue }
        ++$bad
        # What each failing test said; or where it ended.
        $block = @(); $last = ''; $said = $false
        foreach ($line in Get-Content $r.Log) {
            if ($line -match '^\[ RUN      \] (.+)$') { $block = @(); $last = $Matches[1] }
            $block += $line
            if ($line -match '^\[  FAILED  \] .+ \(\d+ ms\)$') { $block | Write-Host; $said = $true }
        }
        if ($hung) { Write-Host "Stopped after $Minutes minutes in $last ($($r.Log))." }
        elseif (-not $said) { Write-Host "Ended with exit code $($r.Process.ExitCode) in $last ($($r.Log))." }
    }
    if ($bad) { throw "Tests failed in $bad of $($filters.Count) groups (build/check)." }
    Write-Host ('{0} of {1} tests passed in {2:0} s.' -f $chosen.Count, $known.Count, $clock.Elapsed.TotalSeconds)
}
if ($All) {
    ctest --test-dir (Join-Path $root "build/$Preset") -R '^spike' --output-on-failure
    if ($LASTEXITCODE) { throw "The spikes failed ($LASTEXITCODE)." }
}

# --- Benchmarks -----------------------------------------------------------------------------------
if ($NoBench -or -not ($All -or $bench.Count -or $script:app)) { Write-Host 'Benchmarks: none to run.'; exit 0 }
if ($All) {
    & (Join-Path $PSScriptRoot 'bench.ps1') -Preset $Preset -NoBuild
} else {
    $only = if ($bench.Count) { @($bench) } else { 'none' }
    & (Join-Path $PSScriptRoot 'bench.ps1') -Preset $Preset -NoBuild -Filter $only -App:$script:app
}
exit $LASTEXITCODE
