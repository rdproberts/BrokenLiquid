# Before the first release

The initial scope (PLAN.md §12, Phases 0 to 8) is built, and Phase 8 met its exit criteria on
2026-12-22. This is what is left before 1.0 is published. Add to it as things come up; take an item
out when it is done, and give a large one its own line in PLAN.md as well.

Numbers are from the development PC, measured at the end of Phase 8 (`bench/results/phase-8.json`).

## 0. The first public version, 0.9.0

A beta, published as an ordinary release so that the update check finds it. It needs less than 1.0:

- **The full sweep on what will be tagged** (section 3, steps 1 to 4), then `pre-release` merged into
  `main`.
- **First run of the release workflow** (PLAN.md §10.6, RELEASING.md step 6). It is written for
  Windows and Linux x86-64 but has not run on GitHub yet: run it by hand, and try the packages it makes.
- **A clean machine** (RELEASING.md step 5) for those packages.
- **The tag, and the draft published** (RELEASING.md steps 6 to 8). The notes are in
  `docs/releases/0.9.0.md`. Then the README and INSTALL.md lose their "coming soon", and an installed
  copy is asked to look for updates once.

It goes out unsigned, without ARM64 packages (never run on real hardware) and without a Mac version.

**macOS** comes after it, once there is a Mac to try it on: a hosted runner can build it, but nobody
would have seen it run. To do: build presets and library triplets for Apple silicon and Intel, the
places that know only Windows and Linux (3D mouse input, the update's target, crash reports, the
window handed to the 3D view), menus and shortcuts as a Mac has them, an app bundle in a `.dmg` with
file types and icons, signing and notarising it, and the update of an installed copy.

## 1. Needed for 1.0

- **Benchmarks on the reference laptop** (PLAN.md §11.5, RELEASING.md step 2). Every number so far
  comes from the development desktop, and the budgets of §11.2 are for a mid-range laptop with
  integrated graphics. Run `scripts/bench.ps1` there, keep the result as
  `bench/results/reference-laptop.json`, and fix what misses a budget.
- **Code signing** (PLAN.md §10.4): decided on 28 December 2026 to leave the packages unsigned. Windows
  warns before it runs them, and INSTALL.md says what to do. Should that change, `BL_SIGN_COMMAND` signs the
  programs, the DLLs and the installers.
- **Old files keep working** (release rule 1). There is no corpus of saved files yet. Save the
  benchmark parts, assemblies and drawings with 1.0, with their expected volume, face and edge
  counts, mate results and drawing views, and have `scripts/check.ps1` rebuild and compare them, so
  every later release is checked against them.
- **ARM64 on real hardware** (RELEASING.md step 4). The Windows and Linux ARM64 packages have only
  been built on x64 and tested under emulation, where the time limits of the tests are a hundred
  times wider.
  - Install both Windows packages on an ARM64 PC, including an upgrade from an emulated x64
    installation.
  - Run the tests natively on Linux ARM64 with the usual time limits, and install the AppImage,
    `.deb` and `.rpm` there.
  - Under emulation on Linux, a damaged STEP file stopped later STEP imports from working until the
    program was started again. Check whether that happens on real hardware.
- **A clean machine** (RELEASING.md step 5). Do the full install, open, save, upgrade and uninstall
  check on a fresh Windows (a virtual machine or Windows Sandbox), a fresh Ubuntu 24.04 and Fedora.
  With no public release yet, the upgrade check installs over a 0.9 build.
- **Licences** (PLAN.md §13). The package gathers the licence texts of the libraries it ships; check
  the folder is complete for everything bundled, Python's packages included, and go through the
  LGPL obligations for Qt and the modelling library once more.
- **Name and file types** (PLAN.md §13, open decision 3). Get advice on the name before the public
  launch, and check `.blpart`, `.blasm` and `.bldraw` against common programs.
- **Version, notes, tag and publish** (RELEASING.md steps 1 and 6 to 8). Set 1.0.0 in
  `CMakeLists.txt` and `vcpkg.json` (both say 0.9.0), write the release notes, tag, publish the
  packages and their checksums, then try the update check against the published release.

## 2. Worth doing before 1.0

- **Closing during the start is lost.** The window shows before its first document is open, and the first
  3D view then makes Qt create the native window anew: it is gone for a moment, and a click on its X before
  that does nothing. A 3D view in the window before it is first shown avoids both.
- **Rebuilds on a worker thread** with progress and Cancel (PLAN.md §11.5). A slow modelling step
  still holds up the window; for now Esc stops one that has run a second.
- **The slowest acceptance models.** The threaded bolt and nut take about 5.1 s
  (`acceptance.threads`) and the enclosure with lip, snap fits and bosses about 4.0 s
  (`acceptance.housing`).
- **Sketch regions of 1,024 squares** take 161 ms against 138 ms at the end of Phase 7 (+17%), the
  same in every run of Phase 8. Find which change it was before it drifts over the 20% limit.
- **Mass of curved parts.** A face bounded by a spline of several spans is now integrated
  adaptively, which is accurate but slow: part of every volume and mass query on parts like the vice,
  whose cylinders meet in spline edges. A cheaper exact rule would speed up all of them.
- **Other slow spots.** Refusing to shell a threaded rod takes about 45 s, a drawing view of a long
  spring about 13 s, an end view of lettering wrapped round a cylinder 5 s, refusing a sweep that runs
  through itself 6 s, the first preview of a pattern with 1,000 copies 8 s, and saving a part with
  some 2,000 holes 7 s.
- **Ways to move of a straight arm.** An arm of three or four links that lies stretched out is said to
  move in two ways instead of three; any other pose gives the right number.
- **Rounds on tight letters.** In fonts whose strokes end in tiny curves (Calibri, Times New Roman)
  most letters 20 mm high still refuse a 0.3 mm round along their top.
- **The patch of the modelling library** (`cmake/ports/opencascade`, ADR 0002): offer it to the
  library's authors, so that the copy of the port can go again.
- **A beta channel** (PLAN.md §10.5, release rule 3). The update check reads only the latest stable
  release; builds between releases need their own opt-in channel, or the rule should say there is
  none in 1.0.
- **Send to Slicer from Python** still waits for the program to open the file, unlike the command
  in the window.
- **Path-traced rendering** has no benchmark scenario, as it needs a window with graphics.

## 3. Last checks before the tag

Run these on the commit that will be tagged, on an idle PC, and keep their logs:

1. `scripts/check.ps1 -All`: every test passes and nothing is more than 20% slower than the
   baseline.
2. `scripts/analyze.ps1`: no findings beyond its known list.
3. `scripts/asan.ps1`, then `scripts/monkey.ps1 -Seeds (1..20) -Build build/asan-local`.
4. `scripts/monkey.ps1 -Seeds (1..20)` on the normal build.
5. `scripts/bench.ps1 -Snapshot v1.0 -UpdateBaseline`, committed as the baseline the next release
   is held to.

## 4. Added later

<!-- New items go here until they are sorted into the sections above. -->

- **Tests that are missing.** Faults put in on purpose went unnoticed by every test: a wrong gap where
  welded members meet, a bill of materials that counts three equal parts as two, and Auto Drawing
  taking two lines for one when only one end matches (`AutoDimension.cpp`).
