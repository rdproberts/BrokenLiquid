# The Mac version

Work on it happens on the branch `mac-version`. Nothing of it is released, and none of it is in
`pre-release` or `main` yet: it goes there once it builds, passes its tests and has been used on a real Mac.

It was written on a PC without a Mac to try it on. **Expect the first build on a Mac to need fixes.** This
page says how to build it, what to test, what is known to be missing, and what each part does on a Mac that
it does not do elsewhere.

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

## What differs on a Mac

| What | Where | Tried on |
| --- | --- | --- |
| Settings in `~/Library/Application Support/BrokenLiquid`, logs and crash reports in `Local` there (the `XDG_…` variables win where they are set) | `src/core/Paths.cpp` | not yet |
| Start time, memory and processor time of the process; names of signals | `src/core/ProcessInfo.cpp`, `CrashHandler.cpp` | not yet |
| Numbers are read with `strtod_l`, as Apple's library has no `std::from_chars` for them | `src/core/ReadNumber.h` | Windows (test `ReadNumber`) |
| OpenGL 4.1 core profile, the newest there is | `src/render/OcctViewer.cpp` | Windows, see below |
| Lines wider than a pixel are drawn as strips: that profile has no wide lines | `cmake/ports/opencascade/0007-wide-lines-in-core-profile.patch` | Windows, see below |
| Trackpad gestures | `OcctViewer::event`, `wheelEvent`, `slide`; `SheetView`; `trackpadGesture()` in `src/render/Navigation.cpp` | not yet |
| Cmd for Ctrl in texts, the Delete key, menu items that belong in the program's menu | `src/ui/KeyNames.h`, `MainWindow::buildMenus` | not yet |
| Files opened from Finder arrive as events | `Application` in `src/app/main.cpp` | not yet (needs the app bundle) |
| Send to Slicer finds programs in `/Applications` | `src/exchange/Slicer.cpp` | not yet |
| The Python library is packed with `otool`, `install_name_tool` and `codesign` | `scripts/pack_python.py` | not yet |

On Windows and Linux `BL_GL_CORE=1` starts the app in the same OpenGL profile as on a Mac, to compare. On
Windows eleven of the demos were compared this way on 29 December 2026: the pictures match those of the usual
profile but for the smoothing at the edges of slanted lines. A Mac's graphics driver has not drawn them yet.

## Still to do

- **An app bundle and a disk image.** The build gives a plain program, which has no icon and cannot be
  opened from Finder. Wanted: `scripts/mac/package.sh`, modelled on `scripts/linux/package.sh`, that makes
  `BrokenLiquid.app` and `BrokenLiquid-arm64.dmg` (that is the name the update check looks for):
  - `Contents/MacOS` for `BrokenLiquid` and `blcli`, `Contents/Frameworks` for the libraries, `Contents/PlugIns`
    for Qt's plugins, `Contents/Resources` for the `python` folder (`resourcesDir()` in `src/core/Paths.cpp` looks there), the icon, the licences
    and `qt.conf`
  - an `Info.plist` with the version, the lowest macOS version and the file types `.blpart`, `.blasm` and
    `.bldraw`, so that Finder opens them
  - every library found inside the bundle, a signature made on the spot (`codesign --sign -`), and the packaged
    programs run once from a folder that is not the build's
- **The disk image in the workflow** `.github/workflows/mac.yml`.
- **Signing and notarising.** Without them macOS stops the app the first time, and it has to be allowed in
  System Settings > Privacy & Security. This needs a paid developer account, and is not planned for now.
- **3D mice.** `src/render/ControllerInput.cpp` has no part for macOS; the app runs without.
- **Path tracing** needs a newer OpenGL than macOS has. The app says so when it is asked for; check that it does.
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
