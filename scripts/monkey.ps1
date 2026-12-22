<#
.SYNOPSIS
    Robustness runs: the app's commands, clicks and keys in random order (BrokenLiquid.exe --monkey).

.DESCRIPTION
    Each run opens copies of the benchmark parts, the bench vice and a drawing, and takes random steps
    (MainWindowMonkey.cpp). A run that crashes, hangs or ends with an error is reported with the last
    steps of its log, which name what it was doing. A run still going after -Timeout seconds has hung:
    it is stopped and reported. The build has to be portable (portable.flag beside
    the program, as in the developer builds), so your own settings are not touched.

    With QT_QPA_PLATFORM=offscreen (and QT_QPA_PLATFORM_PLUGIN_PATH at Qt's platform plugins) no
    window appears and there is no OpenGL, as on a PC whose OpenGL fails; the app must not crash then
    either.

        ./scripts/monkey.ps1                 # seeds 1 to 5
        ./scripts/monkey.ps1 -Seeds (1..50) -Build build/asan-local   # after ./scripts/asan.ps1
        ./scripts/monkey.ps1 -Seeds 7 -Steps 5000            # a long session: memory is logged every 100 steps
#>
param(
    [int[]]$Seeds = 1..5,
    [string]$Build = 'build/dev-local',
    [int]$Steps = 600,
    [int]$Timeout = 900 # a 600-step run takes 1-2 min, in the AddressSanitizer build too
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$bin = Join-Path $root "$Build/bin"
$work = Join-Path $root "build/monkey/$(Split-Path $Build -Leaf)"
if (-not (Test-Path (Join-Path $bin 'portable.flag'))) { throw "$bin is not portable: it would use your own settings" }
$log = Join-Path $bin 'userdata/local/logs/bl.log'
$failed = 0
foreach ($seed in $Seeds) {
    $run = Join-Path $work "seed-$seed"
    if (Test-Path $run) { Remove-Item -Recurse -Force $run }
    New-Item -ItemType Directory -Force "$run/parts", "$run/temp" | Out-Null
    Copy-Item (Join-Path $root 'bench/parts/*.blpart') "$run/parts"
    $parts = Get-ChildItem "$run/parts" -Filter *.blpart | Get-Random -Count 3 -SetSeed $seed | ForEach-Object { $_.FullName }
    $before = if (Test-Path $log) { @(Get-Content $log).Count } else { 0 }
    $started = Get-Date
    # The app's temporary files (the vice it saves, what a stopped run leaves) stay with the run.
    $temp = $env:TEMP, $env:TMP
    $env:TEMP = $env:TMP = Join-Path $run 'temp'
    try {
        $p = Start-Process (Join-Path $bin 'BrokenLiquid.exe') -ArgumentList (@('--monkey', "${seed}:$Steps", '--nosplash') + ($parts | ForEach-Object { "`"$_`"" })) -PassThru -WorkingDirectory $run `
            -RedirectStandardError "$run/stderr.log" -RedirectStandardOutput "$run/stdout.log"
    } finally {
        $env:TEMP, $env:TMP = $temp
    }
    $null = $p.Handle # without it the exit code is lost
    $hung = $false
    try {
        if (-not $p.WaitForExit($Timeout * 1000)) {
            $hung = $true
            $p.Kill($true)
            $p.WaitForExit()
        }
    } finally {
        if (-not $p.HasExited) { $p.Kill($true) } # this script was stopped: so is the run
    }
    $seconds = [int]((Get-Date) - $started).TotalSeconds
    $lines = @(Get-Content $log | Select-Object -Skip $before)
    if (-not $lines) { $lines = @(Get-Content $log) } # the log was started again (it had grown too long)
    $lines | Set-Content "$run/bl.log" -Encoding utf8
    $sanitizer = Select-String -Path "$run/stderr.log" -Pattern 'ERROR: AddressSanitizer' -Quiet
    if ($p.ExitCode -eq 0 -and -not $sanitizer -and -not $hung) {
        "seed ${seed}: passed in $seconds s"
    } else {
        $failed++
        if ($hung) {
            "seed ${seed}: HUNG, stopped after $seconds s"
        } else {
            "seed ${seed}: FAILED with exit code $($p.ExitCode) after $seconds s" + $(if ($sanitizer) { ' (AddressSanitizer report in stderr.log)' })
        }
        $lines | Select-Object -Last 12 | ForEach-Object { "    $_" }
    }
}
if ($failed) { throw "$failed of $($Seeds.Count) runs failed" }
