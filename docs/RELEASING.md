# Making a release

Everything up to step 6 happens on one PC; nothing is published before step 7.

1. **Version.** Set it in `CMakeLists.txt` (`project(... VERSION ...)`) and `vcpkg.json`. SemVer:
   `1.2.3`. Versions below 1.0 are betas.
2. **Checks.** `scripts/check.ps1` (tests and benchmarks) and `scripts/asan.ps1` have to pass, and the
   benchmarks have to have been run on the reference laptop (PLAN.md 11.5).
3. **Files of earlier versions** still open: `tests/test_file_compat.cpp` covers one of every file
   version; add the files of this version if the format changed.
4. **Package.** `scripts/package.ps1`. It builds the release preset, checks that every DLL the
   programs need is in the package or part of Windows, runs the packaged programs with nothing but
   Windows on the PATH, and writes to `build/package`:

   | File | What for |
   | --- | --- |
   | `BrokenLiquid-Setup.exe` | published, always under this name (ADR 0009) |
   | `BrokenLiquid-<version>-portable.zip` | published |
   | `SHA256SUMS.txt` | published in the release notes |
   | `BrokenLiquid-<version>-symbols.zip` | kept: crash dumps of this version can only be read with it |

   To sign, set `BL_SIGN_COMMAND` first (see the script's help). The programs, the installer and the
   uninstaller are signed; check with `signtool verify /pa /all build/package/BrokenLiquid-Setup.exe`.

   **Linux:** `scripts/linux/package.sh` on Ubuntu 24.04 (or in WSL with that distribution). It builds
   the `linux-release` preset, puts every library the programs need into the folder but for those every
   desktop has, runs the packaged programs with an empty environment (the window under `xvfb-run`), and
   writes to `build/package-linux`:

   | File | What for |
   | --- | --- |
   | `BrokenLiquid-x86_64.AppImage` | published, always under this name: the update of a running AppImage (needs appimagetool: see Building in the README) |
   | `BrokenLiquid-<version>-linux-x86_64.tar.gz` | published |
   | `SHA256SUMS.txt` | added to the release notes |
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
6. **Tag** the commit `v<version>`.
7. **Publish** a GitHub release for the tag with the installer, the portable ZIP, the AppImage and
   the `.tar.gz`, notes and checksums. The README's download link follows by itself, because it points to the latest release.
8. **Update feed.** The app's update check (off unless the user turned it on) reads the latest GitHub
   release: its tag is the version, its text what is shown. Where an update installs itself, the file
   it downloads is the asset named `BrokenLiquid-Setup.exe` (Windows) or `BrokenLiquid-x86_64.AppImage`
   (Linux), checked against the SHA-256 GitHub gives for it.
