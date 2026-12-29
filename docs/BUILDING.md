# Building BrokenLiquid

BrokenLiquid is written in C++20 with Qt 6, [Open CASCADE](https://dev.opencascade.org/) 8, Eigen and
Python 3.14. Get the source with `git clone https://github.com/rdproberts/BrokenLiquid.git` and run
everything below in its folder.

## Windows

On Windows you'll need Visual Studio 2022 or newer (with the *Desktop development with C++* workload), CMake
3.27+ and Git. The first build compiles Qt and Open CASCADE from source through vcpkg, so expect
it to take an hour or two. After that it's quick.

```powershell
git clone https://github.com/microsoft/vcpkg.git .toolchain\vcpkg
.toolchain\vcpkg\bootstrap-vcpkg.bat -disableMetrics
$env:VCPKG_ROOT = "$PWD\.toolchain\vcpkg"
./scripts/build.ps1 -Test        # build and run the tests
./scripts/build.ps1 -Run         # build and start the app
./scripts/check.ps1              # before a commit: the tests and benchmarks the changes can affect
./scripts/check.ps1 -All         # before a merge into main: every test and every benchmark
./scripts/bench.ps1              # benchmarks compared with bench/baseline.json
./scripts/asan.ps1               # AddressSanitizer build: every test, then the app's demos
./scripts/package.ps1            # the installer and the portable ZIP (needs Inno Setup 6.6+)
```

## Linux

On Linux (Ubuntu 24.04 or Debian 13), `sudo scripts/linux/setup.sh` installs the compilers and
libraries the build needs, `scripts/linux/build.sh` builds and runs the tests, and
`scripts/linux/package.sh` makes the `.tar.gz` and, with the tools below, the AppImage.
Add `--deb` (dpkg-deb), `--rpm` (rpmbuild), `--flatpak` (Flatpak, flatpak-builder,
librsvg2-common and the Freedesktop 25.08 Platform and SDK) or `--all` for all three. In WSL use the Linux filesystem
so Unix modes and symbolic links survive. See [Making a release](RELEASING.md) for
installation checks and the Windows winget manifests. For the AppImage, put
`appimagetool-x86_64.AppImage` from [AppImage/appimagetool](https://github.com/AppImage/appimagetool/releases)
and `runtime-x86_64` from [AppImage/type2-runtime](https://github.com/AppImage/type2-runtime/releases)
into `.toolchain/appimage/` (or name the tool in `BL_APPIMAGETOOL`).

## macOS

A Mac version is being made on the branch `mac-version`, for Apple silicon. [The Mac version](MAC.md) says how to
build it, what to test and what is still missing.

## ARM64, built on x86-64

On Windows install the MSVC ARM64 build tools alongside
the x64 tools and run `./scripts/build.ps1 -Preset windows-arm64`. On Ubuntu 24.04 run
`sudo bash scripts/linux/setup-arm64.sh` after the usual setup, then
`bash scripts/linux/build.sh linux-arm64`. The latter runs the tests under QEMU. Each preset
builds its own target libraries. Qt's build tools and the interpreter used to pack Python
run on the host. See [Making a release](RELEASING.md) for the package names and checks.

## Tests and benchmarks

The benchmark parts and assemblies of the plan (a bench vice, a shaft in bearings with pulleys, a
hinge and ten parts) are modelled in the test suite (`tests/test_benchmark_parts.cpp`,
`tests/test_benchmark_assemblies.cpp`), which checks their volumes, and how they move. Each of them
also has to come out of Auto Drawing complete and readable, in ISO and in ANSI (`tests/test_drawing.cpp`).

The benchmarks time rebuilds, sketch solving, files and the benchmark parts. They also time the
app's startup, memory, frame rate and previews, and check them against the budgets in
[PLAN.md](PLAN.md) §11. How and when they run is described in §11.3. The
AddressSanitizer build (§11.4) needs the *C++ AddressSanitizer* component of Visual Studio.

## Where things go

Everything the build needs stays inside the project folder and is git-ignored (`.toolchain/`,
`vcpkg_installed/` and `build/`). If you need machine-specific paths, put them in an untracked
`CMakeUserPresets.json` (with a preset that inherits `dev`) or in `scripts/env.local.ps1`, and
`build.ps1` will pick them up.

## Command-line options

A few command-line options are handy: open a file straight away (`BrokenLiquid.exe part.step`,
`part.blpart` or `vice.blasm`), skip the splash with `--nosplash`, force a second window with
`--new-instance`, or take a screenshot and quit with `--smoke-test out.png` (this needs a real GPU
with OpenGL 3.3+).
`--bench out.json` measures startup, memory, frame rate and previews, then quits.

## What's where

```
src/core     logging, settings, paths, units, crash dumps (no Qt)
src/sketch   2D sketch model and constraint solver
src/kernel   geometry: features, face and edge naming, measuring, STEP import, exports
src/doc      part document, rebuilds, .blpart files, autosave
src/assembly assembly document, mate solver, .blasm files, interference, bill of materials
src/render   3D viewer and sketch display
src/python   the brokenliquid Python module, the interpreter and runs without a window
src/cli      blcli, the command line program
src/ui       main window, command bar, feature tree, property panels, commands, themes, icons
src/app      startup, splash screen, single-instance handling
tests/       unit tests
bench/       benchmark runner, its models, the benchmark parts and the baseline
spikes/      early experiments (results are in docs/adr/)
resources/   icons, app icon, themes
docs/        plans, decisions, the Python guide and images
installer/   the Windows installer (scripts/package.ps1 builds it)
scripts/linux  building and packaging on Linux, the AppImage's AppRun and menu entry
scripts/mac    building on macOS, and pictures of the app's demos
tools/       small programs run by hand, such as the icon maker
```
