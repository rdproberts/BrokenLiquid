# The Mac version

Work on it happens on the branch `mac-version`. Nothing of it is released, and none of it is in
`pre-release` or `main` yet: it goes there once it builds, passes its tests and has been used on a real Mac.

It was written on a PC without a Mac to try it on, and first built and tested on a Mac (an M1 Max with macOS 26.6)
on 29 December 2026. This page says how to build it, what to test, what is known to be missing, and what each
part does on a Mac that it does not do elsewhere.

You need a Mac with Apple silicon (M1 or later), macOS 14 or newer, and about 25 GB of free disk space. There is no
version for Intel Macs yet.

## Build it

```sh
xcode-select --install          # Apple's compiler, once
# Homebrew, if it is not there yet: https://brew.sh
git clone -b mac-version https://github.com/rdproberts/BrokenLiquid.git
cd BrokenLiquid
scripts/mac/setup.sh            # the build tools, from Homebrew, once
scripts/mac/build.sh            # build and run the tests
build/mac-dev/bin/BrokenLiquid  # start the app
```

The first build compiles Qt and Open CASCADE from source and takes an hour or two. After that only what
changed is compiled. Everything stays inside the project folder (`.toolchain/` and `build/`, both ignored by
Git).

`scripts/mac/build.sh mac-dev 'Units.*:ReadNumber.*'` builds and runs only the tests that match, and
`scripts/mac/build.sh --no-tests` only builds. `mac-release` in place of `mac-dev` is the optimised build.

GitHub builds every push to `mac-version` on a Mac of its own too: the workflow *Mac packages* under
[Actions](https://github.com/rdproberts/BrokenLiquid/actions/workflows/mac.yml). It goes on past errors, so
one run lists all the files that do not compile, then runs the tests and takes the pictures (`pictures-mac`, at
the end of the run's page).

## Test it

In this order; each step needs the one before.

1. **It compiles.** The likely trouble is in the places listed under [What differs on a Mac](#what-differs-on-a-mac),
   and in standard library features that Apple's compiler does not have.
2. **The tests pass**: `scripts/mac/build.sh`. For a test that fails, find out whether the program is wrong or
   the test expects something of Windows or Linux (a font, a path, a time limit that is too tight), and fix
   that. Do not loosen a check on geometry to make it pass.
3. **The pictures are right**: `scripts/mac/pictures.sh` runs the app's demos and saves a picture of each in
   `build/mac-dev/pictures`. Look through them. Edges, sketch lines and highlighted edges have to be clearly
   thicker than one pixel where they are on other systems (`sketch-edit`, `part-fillet`), dashed lines
   dashed, and no strips may stick out at corners or through faces.
4. **By hand**, in the running app:

| Try | It should |
| --- | --- |
| Two fingers on the trackpad over the model | turn it, following the fingers |
| The same with Cmd, then with Shift | move it, zoom it |
| Pinch; double tap with two fingers | zoom at the pointer; fit the model in the window |
| A mouse with a wheel: middle drag, Cmd + middle drag, wheel | turn, move, zoom |
| Click, Cmd + click, and drag a rectangle on faces and edges | select, add to the selection, select what is in it |
| The tutorial *First Part* on the Home screen | go through to the end |
| Sketch a rectangle, dimension it, extrude it, round an edge | give a solid part |
| Click a feature in the tree and press Delete (the key above Return) | delete it; Cmd+Z brings it back |
| Save, close, open the file again | bring back the same part |
| Two parts in an assembly with mates, then drag one | move it as the mates allow |
| A drawing of the part, exported as PDF | look right in Preview |
| Text in a sketch, in a few fonts | come out with the letters asked for |
| **Tools > Python Console**: `import ssl, sqlite3, ctypes` | give no error |
| The menu with the program's name | have About, Options (or Settings) and Quit; Cmd+Q asks to save |
| Move the window between a Retina screen and another one | keep the 3D view sharp and the pointer on target |
| Close the lid for a minute with a part open, and open it | go on as before |

**What to report** for anything wrong: what you did, what happened, a screenshot, the Mac's model and macOS version,
**Help > Graphics Information**, and the newest log (**Help > Open Log Folder**). After a crash the app offers
a report the next time it starts; it stays on your Mac until you send it.

### Tried by hand

On 29 December 2026 on an M1 Max with macOS 26, with the packaged app, by a program that moves the pointer and
presses the keys:

| Try | Result |
| --- | --- |
| The wheel | zooms at the pointer |
| Click, Cmd + click, drag a rectangle | right |
| The tutorial *First Part* | right up to its last step (saving, which was tried with another part) |
| Sketch, dimensions, extrude, round, cut | right |
| Delete key on a feature, then Cmd+Z | right |
| Save, close, open again | the same part |
| The tutorial *First Assembly*: two mates, dragging, interference, bill of materials | right |
| A drawing of the plate as PDF | right, with real text |
| Text in a sketch: Arial, Georgia, Helvetica Neue, Zapfino, with ö and ß | right |
| Python Console with `ssl`, `sqlite3`, `ctypes` | no error |
| The program's menu | About, Preferences, Quit. Quit asks for each unsaved document. The entry was chosen with the pointer, the keys Cmd+Q were not pressed |
| Trackpad gestures | tried by a person on a MacBook: they seem to work, no fault noticed. Not gone through one by one |
| Middle drag, another screen, closing the lid | no result yet |

## What differs on a Mac

| What | Where | Tried on |
| --- | --- | --- |
| Settings in `~/Library/Application Support/BrokenLiquid`, logs and crash reports in `Local` there (the `XDG_…` variables win where they are set) | `src/core/Paths.cpp` | not yet |
| Start time, memory and processor time of the process; names of signals | `src/core/ProcessInfo.cpp`, `CrashHandler.cpp` | M1 Max: the crash report is written and the program ends. The rest not yet |
| Numbers are read with `strtod_l`, as Apple's library has no `std::from_chars` for them | `src/core/ReadNumber.h` | Windows and M1 Max (test `ReadNumber`) |
| OpenGL 4.1 core profile, the newest there is | `src/render/OcctViewer.cpp` | Windows, see below; M1 Max, all the demos and by hand |
| Lines wider than a pixel are drawn as strips: that profile has no wide lines | `cmake/ports/opencascade/0007-wide-lines-in-core-profile.patch` | Windows, see below; M1 Max: thick, dashed and highlighted lines look right |
| Trackpad gestures | `OcctViewer::event`, `wheelEvent`, `slide`; `SheetView`; `trackpadGesture()` in `src/render/Navigation.cpp` | M1 Max, by hand: no fault noticed |
| Cmd for Ctrl in texts, the Delete key, menu items that belong in the program's menu | `src/ui/KeyNames.h`, `MainWindow::buildMenus` | M1 Max, by hand |
| Files opened from Finder arrive as events | `Application` in `src/app/main.cpp` | M1 Max, with `open`: a part to start with, and another while the app runs. A double click not yet |
| Send to Slicer finds programs in `/Applications` | `src/exchange/Slicer.cpp` | not yet |
| The Python library is packed with `otool`, `install_name_tool` and `codesign` | `scripts/pack_python.py` | M1 Max, also from the disk image |
| The profile is set as the default for the whole program before the application is made. Contexts share textures only within one profile here: without it the 3D view showed a flipped copy of the window on the screen, and rendering came out black. The pictures of the demos do not show the first of these, as they are read from the 3D view itself | `src/app/main.cpp` | M1 Max, by hand and `part-render` |
| File dialogs start in Documents until a file was saved or opened. Finder starts programs in `/`, where nobody can save | `src/app/main.cpp` | M1 Max, by hand |
| No joining of a multiplication and an addition into one step (`-ffp-contract=off`), so that numbers come out as on x86-64 | `CMakeLists.txt`, `cmake/ports/opencascade/portfile.cmake` | M1 Max (tests `Python.ValuesEquationsAndUnits`, `PythonCases.Pass/solids`) |
| A shape number in a damaged BREP file is checked before it is used | `cmake/ports/opencascade/0008-check-shape-numbers-in-brep-files.patch` | M1 Max, see below |
| A fault while a shape is measured or checked counts as a shape that is not valid | `src/kernel/ShapeInfo.cpp` | M1 Max (test `StepFuzz`) |

On Windows and Linux `BL_GL_CORE=1` starts the app in the same OpenGL profile as on a Mac, to compare. On
Windows eleven of the demos were compared this way on 29 December 2026: the pictures match those of the usual
profile but for the smoothing at the edges of slanted lines. On a Mac all of them have been looked at too.

## Known faults

- **The test `Drawing.GoldenDrawings` fails** for one of ten drawings, `shelled-enclosure-with-draft-and-bosses`.
  The part is symmetrical, so two places for a dimension are equally good, and `pairFor()` in
  `src/drawing/AutoDimension.cpp` takes the one whose cost is lower by 0.0000000000000001. Which one that is depends
  on rounding, on every system. The drawing made here is a good one as well. A rule for equal costs would settle
  it, but it is shared code, and approved drawings may change with it. Neither the test nor the drawing was touched.
- **Damaged BREP files, on every system.** The reader of Open CASCADE took a shape number from the file without
  checking it, and changed whatever memory it led to. The program then crashed later, somewhere else. With
  the test's damaged file that was 3 of 53 runs; since the patch, none of 120. The patch is only used for the
  Mac so far. The code is the same elsewhere, so it is worth using there too (`MAC_PATCHES` in the port).
- **Some badly damaged files never finish loading.** With `BL_FUZZ_ROUNDS=300`, 8 of 24 seeds ran into a
  limit of 45 seconds. Those looked at were calculating inside Open CASCADE without an end.
- **A slow start now and then.** The packaged app shows its window after 1.5 seconds, but after more than 8 in
  two of nine starts, both in the background (`open -g`). The reason was not found.
- **The radius of a fillet needs a click first, on every system.** The tutorial *First Part* says to type it after
  picking the edges, but the keys do nothing until the box has been clicked.
- **Labels of planes are drawn in Arial.** Open CASCADE does not find the system's own font and says so in the log.
- **Options > General says "100% (as Windows has it)"** on a Mac too.
- **The tests write into the user's own settings folder** on a Mac (`sheet-metal.json`, `Local/standard-parts`).
- **`Mcp.WorksInTheWindowWhileItIsOpen` fails where `TMPDIR` is long** (more than about 60 characters): the path of
  a socket has at most 104 on a Mac. With the usual folder it passes.

## Still to do

- **The app bundle and the disk image, tried by hand.** `scripts/mac/package.sh` makes `BrokenLiquid.app` and
  `BrokenLiquid-arm64.dmg` (that is the name the update check looks for) in `build/package-mac`, and runs both
  programs from the disk image. Still to be tried: a double click on a file in Finder, and a Mac that never had
  the build.
- **The workflow** `.github/workflows/mac.yml` makes the disk image too. That part has not run on GitHub yet.
- **Signing and notarising.** Without them macOS stops the app the first time, and it has to be allowed in
  System Settings > Privacy & Security. This needs a paid developer account, and is not planned for now.
- **3D mice.** `src/render/ControllerInput.cpp` has no part for macOS; the app runs without.
- **Pictures on surfaces in path tracing** need a newer OpenGL than macOS has. Path tracing itself works (tried with
  copper, 64 samples in a few seconds). What a part with a picture on it looks like there has not been tried.
- **Installing updates.** The app only leads to the download page.
- **Intel Macs** would need a triplet and a preset of their own.

## Rules for changes

- Commit to `mac-version`, or to a branch cut from it. Nothing goes to `pre-release` or `main` from here
  until everyone is happy with it.
- Changes in shared code must not change Windows and Linux. Put what is only for the Mac behind
  `__APPLE__` or `Q_OS_MACOS`.
- Give each fix a test where one is possible, and update the table above when something has been tried.
- A change under `cmake/ports/opencascade` builds Open CASCADE again (15 minutes or more). Raise
  `port-version` in its `vcpkg.json`.
