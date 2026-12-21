# Run the x64 tools, selecting the compiler and libraries for the requested target.
param([ValidateSet('x64','arm64')][string]$Arch = 'x64')
if (-not $env:VSCMD_VER -or $env:VSCMD_ARG_TGT_ARCH -ne $Arch) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio 2022 (or newer) with the C++ x64 tools was not found.' }
    $env:PATH = (Split-Path $vswhere) + ';' + $env:PATH  # VsDevCmd calls vswhere by name
    Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    if ($Arch -eq 'arm64' -and -not (Test-Path "$vs\VC\Tools\MSVC\*\bin\Hostx64\arm64\cl.exe")) {
        throw 'Install the MSVC ARM64 build tools in Visual Studio Installer.'
    }
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments "-arch=$Arch -host_arch=x64" | Out-Null
}
