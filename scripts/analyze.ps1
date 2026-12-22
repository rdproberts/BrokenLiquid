<#
.SYNOPSIS
    Static analysis (PLAN.md 11.4): the compiler's code analysis (/analyze) over the app's own
    sources.

.DESCRIPTION
    Compiles every file under src/ once more with /analyze, from the compile database of the
    -Build directory (build it first), and writes what the analysis reports to
    build/analyze/report.txt. Objects go to build/analyze/obj; the build itself is not touched.
    Dependencies (Qt, OCCT and the others) are left out (/analyze:external-).

    Known findings that are not bugs (checked by hand):
      MateSolver.cpp C6001       evaluate() and sidesOf(): every member is set before it is read
      Rebuild.cpp C6011          buildSweep(): `profile` is null only when `path` is, which returns first;
                                 buildSheet(): a bend or jog needs its sketch and returns first without one
      SixAxis.cpp C28020         motion(): `strongest` is an index of the six axes
      CrashHandler.cpp C6262     the crash handler keeps its buffer on the stack on purpose
      CrashHandler.cpp C6011     the deliberate crash of --crash-test
      ApiSketch.cpp C6011        dimension(): `first` is not null when there is no second entity
      ZipEntry.cpp C28020        crc32(): the table index is a byte
      MainWindow.cpp C6011       the demo part: `body` is not null when an end face was found

        ./scripts/analyze.ps1                  # all of src/, about 7 minutes
        ./scripts/analyze.ps1 -Only Rebuild    # files whose path contains "Rebuild"
#>
param(
    [string]$Build = 'build/dev-local',
    [string]$Only = '',
    [int]$Jobs = 6
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
. (Join-Path $PSScriptRoot 'vsenv.ps1')
$database = Join-Path $root "$Build/compile_commands.json"
if (-not (Test-Path $database)) { throw "$database is missing: build $Build first" }
$out = Join-Path $root 'build/analyze'
$obj = Join-Path $out 'obj'
New-Item -ItemType Directory -Force $obj | Out-Null

$entries = Get-Content $database -Raw | ConvertFrom-Json |
    Where-Object { $_.file -match '[\\/]src[\\/]' -and $_.file -notmatch 'autogen' -and $_.file -match '\.cpp$' -and $_.file -like "*$Only*" }
$started = Get-Date
$found = $entries | ForEach-Object -ThrottleLimit $Jobs -Parallel {
    $name = [IO.Path]::GetFileNameWithoutExtension($_.file) + '-' + [Math]::Abs($_.file.GetHashCode())
    $command = $_.command -replace '/Fo\S+', "/Fo$($using:obj)\$name.obj" -replace '/Fd\S+', "/Fd$($using:obj)\$name.pdb"
    $command += ' /analyze /analyze:external- /analyze:WX- /analyze:autolog-'
    Push-Location $_.directory
    try {
        cmd /c $command 2>&1 | Where-Object { $_ -match 'warning C(6|2)\d{3}|error C' } | ForEach-Object { "$_".Trim() }
    } finally {
        Pop-Location
    }
}
$found = @($found | Sort-Object -Unique)
$found | Set-Content (Join-Path $out 'report.txt') -Encoding utf8
"$($entries.Count) files in $([int]((Get-Date) - $started).TotalSeconds) s: $($found.Count) findings (build/analyze/report.txt)"
$found | ForEach-Object { '  ' + $_.Substring(0, [Math]::Min(220, $_.Length)) }
