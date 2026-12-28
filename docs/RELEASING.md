# Making a release

Nothing is published before step 7. GitHub builds the x86-64 packages of step 4 (the `Release` workflow,
step 6) or one PC does; the ARM64 packages are built on a PC.

1. **Version.** Set it in `CMakeLists.txt` (`project(... VERSION ...)`) and `vcpkg.json`. SemVer:
   `1.2.3`. Versions below 1.0 are betas. Write what is new in `docs/releases/<version>.md`: it is the
   text of the release, and what the app shows before it updates itself. One line per paragraph:
   GitHub shows every line break in it.
2. **Checks.** `scripts/check.ps1 -All` (every test and benchmark) and `scripts/asan.ps1` have to pass, and the
   benchmarks have to have been run on the reference laptop (PLAN.md 11.5).
3. **Files of earlier versions** still open: `tests/test_file_compat.cpp` covers one of every file
   version; add the files of this version if the format changed.
4. **Package.** `scripts/package.ps1`. It builds the release preset, checks that every DLL the
   programs need is in the package or part of Windows, runs the packaged programs with nothing but
   Windows on the PATH, and writes to `build/package`:

   | File | What for |
   | --- | --- |
   | `BrokenLiquid-Setup.exe` | published, always under this name (ADR 0009) |
   | `winget/` | version, installer and en-US manifests for manual submission after publication |
   | `BrokenLiquid-<version>-portable.zip` | published |
   | `SHA256SUMS.txt` | published in the release notes |
   | `BrokenLiquid-<version>-symbols.zip` | kept: crash dumps of this version can only be read with it |

   To sign, set `BL_SIGN_COMMAND` first (see the script's help). The programs, the installer and the
   uninstaller are signed; check with `signtool verify /pa /all build/package/BrokenLiquid-Setup.exe`.

   Run `winget validate --manifest build/package/winget` and compare the installer manifest's
   SHA-256 with `Get-FileHash build/package/BrokenLiquid-Setup.exe`. Regenerate the manifests
   if the signed installer changes.

   **Windows ARM64.** With the MSVC ARM64 tools installed, run
   `./scripts/package.ps1 -Preset windows-arm64` from an x64 machine. The script checks each
   executable, DLL and Python extension in the staged folder with `dumpbin /headers`.
   In `build/package-arm64`, publish `BrokenLiquid-arm64-Setup.exe` and
   `BrokenLiquid-<version>-arm64-portable.zip`. Keep `BrokenLiquid-<version>-arm64-symbols.zip`
   for crash reports. Check both packages on ARM64 hardware before release, including an upgrade
   from an emulated x64 installation. The installer retains the application ID.

   **Linux.** Run `scripts/linux/package.sh --all` on Ubuntu 24.04, in a Linux filesystem.
   For individual formats use `--deb`, `--rpm` or `--flatpak`. Install `dpkg`, `rpm`, `flatpak`,
   `flatpak-builder` and `librsvg2-common` first. From a configured Flatpak remote install
   `org.freedesktop.Platform//25.08` and `org.freedesktop.Sdk//25.08` for x86-64.
   The script builds
   the `linux-release` preset, puts every library the programs need into the folder but for those every
   desktop has, runs the packaged programs with an empty environment (the window under `xvfb-run`), and
   writes to `build/package-linux`:

   | File | What for |
   | --- | --- |
   | `BrokenLiquid-x86_64.AppImage` | published, always under this name: the update of a running AppImage (needs appimagetool: see [Building](BUILDING.md#linux)) |
   | `BrokenLiquid-<version>-linux-x86_64.tar.gz` | published |
   | `brokenliquid_<version>-1_amd64.deb` | published for Debian and Ubuntu |
   | `brokenliquid-<version>-1.x86_64.rpm` | published for Fedora |
   | `BrokenLiquid-<version>-x86_64.flatpak` | published as a local bundle |
   | `BrokenLiquid-<version>-linux-symbols.tar.gz` | kept for crash reports |
   | `SHA256SUMS.txt` | added to the release notes |

   **Linux ARM64.** On x86-64 Ubuntu 24.04 run the two setup scripts named in [Building](BUILDING.md). Place
   `appimagetool-aarch64.AppImage` and `runtime-aarch64` in `.toolchain/appimage/`. Run
   `bash scripts/linux/package.sh --arm64 --deb --rpm`. The build runs headless tests with
   QEMU and uses the isolated graphics libraries in `.toolchain/arm64/sysroot`.
   Only the QEMU runner sets `BL_TEST_QEMU` to allow for slow emulation in timed tests.
   Run the tests again on native hardware to check the usual time limits.
   From `build/package-linux-arm64` publish `BrokenLiquid-aarch64.AppImage`,
   `BrokenLiquid-<version>-linux-aarch64.tar.gz`, `brokenliquid_<version>-1_arm64.deb` and
   `brokenliquid-<version>-1.aarch64.rpm`. Keep `BrokenLiquid-<version>-linux-arm64-symbols.tar.gz`.
   Include checksums from all four output folders. The Flatpak bundle and winget manifest
   remain x86-64 only. Repeat the installation checks for each native architecture.

5. **A clean machine.** On a Windows installation that has never had a compiler or BrokenLiquid on it
   (a fresh virtual machine, or Windows Sandbox):
   - install, start, make and save a part, make its drawing, export a PDF;
   - close, double-click the part in Explorer: it opens, and its icon is BrokenLiquid's;
   - in Explorer's large icons, parts, assemblies and drawings show their own pictures;
   - run `blcli.exe info <part>` and a script from the Python Console;
   - install the version before, then this one over it: settings and files are still there;
   - uninstall: the program folder, the Start menu entry and the file types are gone, the parts stay;
   - unpack the portable ZIP and start it from there.

   On Linux, a fresh Ubuntu 24.04 desktop: start the AppImage; unpack the `.tar.gz`, run `install.sh`
   and open a part from the file manager; `AppRun --cli run` a script.
   The `Release` workflow does the Linux checks below with `scripts/linux/try-packages.sh`, without a
   desktop: look at one with the packages it made. Install the .deb with `sudo apt install ./brokenliquid_<version>-1_amd64.deb`. On Fedora use
   `sudo dnf install ./brokenliquid-<version>-1.x86_64.rpm`. Check the menu, file associations,
   `blcli --version` and `blcli run example.py`. Remove with `sudo apt remove brokenliquid` or
   `sudo dnf remove brokenliquid` and check that `/opt/brokenliquid` and both launchers are gone.

   Try `flatpak install --user ./BrokenLiquid-<version>-x86_64.flatpak`, then
   `flatpak run --command=blcli io.github.rdproberts.BrokenLiquid --version` and a script.
   Use `flatpak uninstall --user io.github.rdproberts.BrokenLiquid` to remove it. The bundle
   allows X11 with shared memory, graphics acceleration, home files and network access for
   the release check.
6. **Tag** the commit `v<version>` and push the tag. The `Release` workflow
   (`.github/workflows/release.yml`) checks that the tag, `CMakeLists.txt`, `vcpkg.json` and the notes
   agree, builds the Windows and Linux x86-64 packages of step 4, and puts them on a **draft** release
   with the notes and `SHA256SUMS.txt`. Nobody else sees a draft. The symbols and winget manifests stay
   with the workflow run for 90 days: download and keep them.

   Run the workflow by hand on the default branch before the first tag (Actions > Release > Run
   workflow, and say what the run is for). It makes the same packages without a release, and keeps the built libraries for the tag's
   run; without them a run takes a couple of hours. The hosted Windows machine has no graphics card, so
   try the installer it built on a real one (step 5). To sign the Windows files, build them on the PC
   with the certificate and put them in the draft in place of the workflow's, with new checksums.
7. **Publish** the draft once its packages have been tried, or, without the workflow, a new GitHub
   release for the tag with the installer, portable ZIP, AppImage,
   `.tar.gz`, `.deb`, `.rpm` and `.flatpak`, notes and checksums. Verify the versioned URL in
   the winget installer manifest against the published file. A maintainer can then submit
   the three validated manifests to the winget community repository under
   `manifests/b/BrokenLiquid/BrokenLiquid/<version>/`. Packaging never submits them.
   With the first release, point the README's Windows button at
   `releases/latest/download/BrokenLiquid-Setup.exe`, and take out the line under the buttons and the
   note at the top of [INSTALL.md](INSTALL.md).
8. **Update feed.** The app's update check (off unless the user turned it on) reads the latest GitHub
   release: its tag is the version, its text what is shown. GitHub leaves drafts and releases marked as
   pre-release out of that, so a beta that people should be told about is published as an ordinary
   release. Where an update installs itself, the file
   it downloads is the asset named `BrokenLiquid-Setup.exe` (Windows) or `BrokenLiquid-x86_64.AppImage`
   (Linux) on x86-64. On ARM64 the corresponding names are `BrokenLiquid-arm64-Setup.exe`
   and `BrokenLiquid-aarch64.AppImage`. Windows reports the native machine even when running
   an emulated x64 installation. Check the SHA-256 for each asset against the release.
   Debian, RPM and Flatpak installs report new releases and direct the user to the system's
   package manager. Install the new local package there. Windows installations made through
   winget retain the normal installer update path.

## Names

What the list of runs, the tags and the releases say on GitHub:

| What | Name | Example |
|---|---|---|
| Workflow | What it is for, as a sentence starts | `Release`, `Windows tests` |
| Run for a tag | `Release <tag>` | `Release v0.9.0` |
| Run by hand | `<what> · <branch> · <why>` | `Test packages · main · 0.9.0 first build` |
| Job | What it makes or checks | `Windows packages`, `Draft release` |
| Tag | `v<version>` | `v0.9.0` |
| Release | `BrokenLiquid <version>` | `BrokenLiquid 0.9.0` |

A new workflow gets a `run-name` in this form, and asks for the reason when it is started by hand.
