<p align="center">
  <img src="docs/images/logo.png" alt="BrokenLiquid logo" width="160">
</p>

<h1 align="center">BrokenLiquid</h1>

<p align="center">
  <b>Free parametric 3D CAD for Windows.</b><br>
  Sketch, model, assemble and make drawings, all on your own machine.
</p>

<p align="center">
  <img alt="Status: beta" src="https://img.shields.io/badge/status-beta-orange">
  <img alt="Platform: Windows 10/11" src="https://img.shields.io/badge/platform-Windows%2010%20%7C%2011-0078D6">
  <img alt="C++20, Qt 6, Open CASCADE 8" src="https://img.shields.io/badge/C%2B%2B20-Qt%206%20%C2%B7%20Open%20CASCADE%208-555">
  <img alt="Licence: MIT" src="https://img.shields.io/badge/licence-MIT-blue">
</p>

---

## Why BrokenLiquid?

Did you learn 3D CAD at school, at university or at work, and then lose access or get put off by
expensive subscriptions the moment you left? The professional tools cost a lot, many of them now
need an online account just to start, and the free options usually mean learning a completely
different way of working. BrokenLiquid is being made to bring a familiar, intuitive and always free
way to continue 3D modelling without breaking the bank.

**Our Goals:**

- Free-to-use and fully offline — no account, no login, no telemetry
- Keep your files on your own disk, in an open format
- Maintain a familiar feel for anyone who has used a mainstream modeller - no need to learn from
  scratch
- Modular, robust and fast - use what you need

## Download

> The first release is being prepared. The link below works from then on.

**1. [Download BrokenLiquid-Setup.exe](https://github.com/rdproberts/BrokenLiquid/releases/latest/download/BrokenLiquid-Setup.exe)**
(one file, about 35 MB; nothing else to find or fetch).

For Windows on ARM64 choose `BrokenLiquid-arm64-Setup.exe` or the portable ZIP ending in
`-arm64-portable.zip`. The standard installer and winget manifest are for x86-64.

**2. Open it** from your Downloads folder and click through. No administrator password is needed.

**3. Start BrokenLiquid** from the last page of the installer, or from the Start menu.

If Windows shows a blue box saying *Windows protected your PC*: it does that for programs few people
have downloaded yet. Click **More info**, then **Run anyway**.

It needs Windows 10 (version 1809 or newer) or Windows 11, 64-bit, and a graphics card from the last ten years
or so (OpenGL 3.3). To remove it again: Windows Settings > Apps > BrokenLiquid > Uninstall. Your parts,
assemblies and drawings stay.

Once the release is in the winget catalogue, `winget install --id BrokenLiquid.BrokenLiquid -e`
runs the same Windows installer.

Prefer not to install anything? The *portable* ZIP on the
[releases page](https://github.com/rdproberts/BrokenLiquid/releases) can be unpacked anywhere, a USB
stick included, and keeps its settings beside it.

**Linux** (x86-64 or ARM64, Ubuntu 24.04, Debian 13, Fedora 40 or newer). Download one file from the
releases page and run the matching command in its folder. Use the actual version in place of `1.0.0`.

| Download | Install or start |
| --- | --- |
| Debian or Ubuntu | `sudo apt install ./brokenliquid_1.0.0-1_amd64.deb` |
| Fedora | `sudo dnf install ./brokenliquid-1.0.0-1.x86_64.rpm` |
| Flatpak with the Freedesktop 25.08 runtime | `flatpak install --user ./BrokenLiquid-1.0.0-x86_64.flatpak` |
| AppImage | `chmod +x BrokenLiquid-x86_64.AppImage && ./BrokenLiquid-x86_64.AppImage` |
| Portable archive | Unpack the `.tar.gz` anywhere and run `./install.sh` inside it to add the menu entry. |

The commands above show x86-64. On ARM64 use `arm64` in place of `amd64` for Debian or Ubuntu,
and `aarch64` in place of `x86_64` for RPM, AppImage and the portable archive. The Flatpak bundle
is available for x86-64.

For the first two, start `brokenliquid` or `blcli` from a terminal. For Flatpak, use
`flatpak run io.github.rdproberts.BrokenLiquid` or add `--command=blcli` after `run`.
Help > Check for Updates checks the release feed. Install a newer package with the same
package manager. The AppImage can update itself. macOS comes later.

## Plans for V1

**Parts - Assemblies - Drawings - DONE WELL**

| Area | What's planned |
|---|---|
| **Sketching** | 2D sketches on planes and flat faces, relations, dimensions, our own constraint solver with status colours, trim, extend, offset, mirror, and edges copied from the model |
| **Parts** | Extrude, revolve, sweep and loft (adding or cutting material), fillet, chamfer, shell, draft, holes, linear and circular patterns, mirror, reference geometry, combine, move/copy body, equations, materials, mass properties, appearances |
| **Assemblies** | Insert components, standard mates with clear error messages, drag parts within their remaining freedom, interference check, bill of materials |
| **Drawings** | ISO and ANSI sheets, standard, projected, section and detail views, model dimensions, auto-dimensioning, hole callouts, BOM with balloons, one-click Auto Drawing, PDF, DXF and SVG export |
| **Files** | Our own `.blpart`, `.blasm` and `.bldraw` files, STEP, IGES and BREP in and out, STL, OBJ and 3MF in and out (meshes become bodies), glTF export |
| **Automation** | A Python API (anything you can click, a script can do), a command line for batch jobs, and an MCP server through which AI assistants model, measure and look at parts |
| **Install** | Windows 10/11 installer and a portable zip that update themselves from GitHub releases; Linux (AppImage), macOS later |

Phase 8 adds sheet metal, weldments, surfaces, configurations, threads, motion studies and
rendering to the first release. Simulation and CAM come later (see [After v1](#after-v1)). The full plan is in
[docs/PLAN.md](docs/PLAN.md).

## Where it's at

Phases 0 to 7 are done. Phase 8 widens version 1 before the first release. Until 1.0 is out, keep copies of what matters to you. We're building it in phases, and each phase has to run and pass its tests before
the next one starts.

| # | Phase | What's in it | Status |
|---|---|---|---|
| 0 | Foundations | Build system, 3D viewer in a Qt window, four technical experiments | Done |
| 1 | App shell | Main window, command bar, feature tree, property panels, home screen, themes, undo/redo, STEP import, measure, section view | Done |
| 2 | Sketcher | Sketch entities, relations, dimensions, the 2D solver, editing tools, regions, Sketch Doctor | Done |
| 3 | Part modelling | Features, rebuilds, stable face and edge names, native files | Done |
| 4 | Assemblies | Components, mates, interference, BOM | Done |
| 5 | Drawings | Views, hidden lines, annotations, Auto Drawing, PDF/DXF | Done |
| 6 | Polish and release | Python console, tutorials, installer, update check, crash reports, performance | Done, but for signing |
| 7 | Reach | AI assistants through MCP, updates that install themselves, 3D printing files (3MF, STL, OBJ), DXF into sketches, Linux | Done, but for macOS |
| 8 | Breadth | Splines and sketch text, threads, sheet metal, surfaces, configurations, direct editing, exploded views and motion, standard parts, rendering, 3D mouse, more packages | Planned |

With phase 3 you can extrude, revolve, sweep and loft sketches to add or cut material (an
extrude can go up to a point or a surface, taper with a draft angle or cut away what is outside the
sketch, a revolve can turn a different angle each way about a sketch line, an axis or a model edge,
and a sweep can follow its path or keep facing one way), add fillets and chamfers
(one distance, two distances, or a distance and an angle) to edges, whole faces or whole features, shell a body out to a set wall thickness,
tilt faces by a draft angle,
mirror features, faces or bodies, drill plain, counterbored, countersunk and tapped holes (ISO metric
or ANSI inch sizes, with a cosmetic thread and the callout a drawing will use), copy features or bodies in
linear and circular patterns, join, cut and intersect bodies (Combine), move, turn and copy
whole bodies, add reference planes (at a distance or an angle, through three points, parallel
through a point, square to an edge, or midway between two planes), axes, points and coordinate
systems, sketch on planes and on the faces of a model, and edit, suppress or roll back any feature. Rebuild Issues lists every
feature or equation that has a problem, and why. Pick a material from the built-in library (or
add your own) and Mass Properties shows the mass, centre of mass and moments of inertia. The
Appearances pane colours single faces, bodies or the whole part, and the Properties pane keeps a
part number, description and any other properties you add.
Equations and global variables drive dimensions and feature values (`Sketch1.D1 = Width / 2`).
Faces and edges keep their names when you change something earlier in the history, so a fillet
stays on the edge you picked. Parts save as `.blpart` files, and File > Export writes STEP, IGES, BREP,
STL, OBJ, glTF (`.glb`) and 3MF, relative to a coordinate system if you like. STEP, IGES and BREP files open
too, with the colours of their faces, and so do the STL, OBJ and 3MF files of 3D printing: their
triangles become bodies, solids where they close, with flat areas as single faces. Unsaved changes are
autosaved every few minutes, and after a crash BrokenLiquid offers to bring them back. Crash reports
stay on your PC: you decide whether to attach one to a bug report. The check for new versions is off
until you turn it on, and all it does is read the public list of releases; a new version installs
itself when you say so, after its download has been checked against what was published.

With phase 4 you can put parts together. Insert part files (or other assemblies, which stay rigid),
then mate their faces, edges, planes and origins: coincident, parallel, perpendicular, tangent,
concentric, distance, angle and lock. Pick two faces and BrokenLiquid suggests the mate and shows
it before you accept it. Drag a component with the mouse and it moves as far as its mates allow,
taking along what is mated to it. The Assembly Tree shows what is fixed, what can still move and
which mates cannot hold, and why. Interference Detection shows in red where parts run into each
other, Bill of Materials lists the parts (and saves them as CSV), and Mass Properties and Measure
work across the whole assembly. Assemblies save as `.blasm` files that point to the part files;
File > Save Copy with All Files puts one with everything it uses into a single `.zip` file. A
STEP assembly can be opened as an assembly of part files, and an assembly can be exported to STEP
with its structure. Change a part, save it, and every assembly that uses it follows.

With phase 5 you can draw them. Make Drawing turns a part or an assembly into a finished sheet with
one click: it picks the front view, the paper and the scale, adds the other views (and a section when
the inside needs one), dimensions everything the part needs to be made, marks centres and calls out
holes; assemblies get a bill of materials and balloons. Everything on the sheet stays editable: drag
views (projected ones keep in line) and dimensions, double-click them to change them, or place views,
sections, details, dimensions with tolerances, notes, balloons and tables yourself. Sheets follow ISO
(A4 to A0, first angle) or ANSI (A to E, third angle), and your own sheet, with its title block, can
be kept as a template. Change the part and save it: the drawing follows, and a dimension whose edge is
gone turns red instead of lying. Drawings save as `.bldraw` files that point to the models, and come
out as PDF, DXF, SVG, PNG or on paper, always at the scale the title block says.

Phase 6 is about using it every day. Help > Tutorials takes you through a first part, an assembly and
a drawing, and checks each step as you do it. The Home screen shows your recent files with pictures,
and so does Explorer.
Every command can have a key of your choice, and the ones you use most sit in the Quick Bar. IGES and
BREP files come in and go out beside STEP. A save replaces the old file in one step and keeps it as a
backup, so a full disk or a power cut can't leave half a file, and an autosave holds even the sketch
you are in the middle of.

Python is in too. The app carries its own (3.14, nothing to install): type
statements in the Python Console, run script files, or put a plugin with its own menu commands into
the plugins folder. Scripts make the same features, sketches, mates and drawings as you would by hand,
and everything a script changes is one undo step. `blcli` does the same without a window: it converts
files, makes drawings, reports mass properties and runs scripts. The guide is
[docs/PYTHON.md](docs/PYTHON.md), and Help > Python Guide in the app.

The ten benchmark parts and three benchmark assemblies (a bench vice, a shaft in bearings with
pulleys, a hinge) from the plan are modelled in the test suite (`tests/test_benchmark_parts.cpp`,
`tests/test_benchmark_assemblies.cpp`), which checks their volumes, and how they move, after every
change. Each of them also has to come out of Auto Drawing complete and readable, in ISO and in ANSI
(`tests/test_drawing.cpp`).

### Screenshots

<table>
  <tr>
    <td><img width="380" src="docs/images/part.png" alt="Bracket: extruded, a hole cut from a sketch on its end face, corners filleted and hole edges chamfered"></td>
    <td><img width="380" src="docs/images/revolve.png" alt="Flanged shaft revolved from a half profile, with a chamfered end and filleted shoulders"></td>
  </tr>
  <tr>
    <td align="center"><sub>Extrude, cut, fillet and chamfer</sub></td>
    <td align="center"><sub>Revolve around a centreline</sub></td>
  </tr>
  <tr>
    <td><img width="380" src="docs/images/sketch.png" alt="An L bracket profile drawn and fully defined"></td>
    <td><img width="380" src="docs/images/sketch-tools.png" alt="Sketch fillet, inward offset, slot and polygon, closed regions shaded, Sketch Doctor"></td>
  </tr>
  <tr>
    <td align="center"><sub>A fully defined sketch</sub></td>
    <td align="center"><sub>Sketch tools and the Sketch Doctor</sub></td>
  </tr>
  <tr>
    <td><img width="380" src="docs/images/section.png" alt="Section view through both holes, cut faces filled"></td>
    <td><img width="380" src="docs/images/measure.png" alt="Distance measured between two picked faces"></td>
  </tr>
  <tr>
    <td align="center"><sub>Section view</sub></td>
    <td align="center"><sub>Measuring</sub></td>
  </tr>
  <tr>
    <td><img width="380" src="docs/images/assembly.png" alt="A bench vice, two faces picked and the mate between them shown"></td>
    <td><img width="380" src="docs/images/interference.png" alt="The vice's jaw pushed into the fixed one: shared volumes in red and in a list"></td>
  </tr>
  <tr>
    <td align="center"><sub>Mating two faces</sub></td>
    <td align="center"><sub>Interference Detection</sub></td>
  </tr>
  <tr>
    <td><img width="380" src="docs/images/drawing.png" alt="Auto Drawing of a bracket with drilled and counterbored holes"></td>
    <td><img width="380" src="docs/images/drawing-assembly.png" alt="Auto Drawing of a bench vice with its bill of materials and balloons"></td>
  </tr>
  <tr>
    <td align="center"><sub>Auto Drawing of a part</sub></td>
    <td align="center"><sub>Auto Drawing of an assembly</sub></td>
  </tr>
  <tr>
    <td><img width="380" src="docs/images/home.png" alt="Home screen with recent files and the tutorials"></td>
    <td><img width="380" src="docs/images/splash.png" alt="Splash screen"></td>
  </tr>
  <tr>
    <td align="center"><sub>Home screen</sub></td>
    <td align="center"><sub>Splash screen</sub></td>
  </tr>
</table>

## After v1

Much of what used to be listed here (splines, exploded views, configurations, standard parts,
sheet metal, surfaces, weldments, direct editing, motion studies, send-to-slicer) moved into
version 1 with phase 8. What still comes after it is in
[docs/FUTURE_FEATURES.md](docs/FUTURE_FEATURES.md), roughly:

- **v1.x:** drag handles on features, a radial gesture menu, a macro recorder, a full hole tool,
  GD&T and revision tables, local version history
- **v2:** sketch blocks and 3D sketches, library features, large-assembly mode, simulation basics

Further out, we'd like BrokenLiquid to handle more of the work that happens around a 3D model.
[docs/LONG_TERM.md](docs/LONG_TERM.md) goes into detail, but roughly:

- **Simulation:** stress, vibration and heat checks, and later motion, fatigue and flow, using
  open-source solvers
- **Electrical:** keep a PCB in sync with its enclosure, route cables, and eventually schematics
  and wiring harnesses
- **Routing:** pipes, tubes and ducts with fittings, cut lists and bend tables
- **2D drafting:** a proper 2D workspace with layers, blocks and DXF/DWG
- **Manufacturing:** 3D printing hand-off, inspection drawings, 2.5D CAM, cost estimates
- **Automation:** Python rules, custom features, and calculators that size and model shafts,
  gears and bolts
- **New ways to model:** direct editing, mesh bodies, freeform shapes, scan to part
- **Sharing:** a free viewer, assembly instructions, rendering
- **Versions:** history, branching and merging, without needing a cloud

Whatever gets added has to work offline and fit into the same parts, assemblies and drawings.

## Docs

- [docs/PLAN.md](docs/PLAN.md): the v1 plan (scope, architecture, UI, testing and roadmap)
- [docs/RELEASING.md](docs/RELEASING.md): how a release is made
- [docs/PYTHON.md](docs/PYTHON.md): scripts, plugins and the command line
- [docs/FUTURE_FEATURES.md](docs/FUTURE_FEATURES.md): features saved for after v1
- [docs/LONG_TERM.md](docs/LONG_TERM.md): longer-term ideas and the open-source tools that could
  help
- [docs/adr/](docs/adr/README.md): design decisions and why we made them

## Built with

C++20, Qt 6, [Open CASCADE](https://dev.opencascade.org/) 8, Eigen, spdlog, nlohmann/json and
GoogleTest, built with CMake, Ninja and vcpkg. Python 3.14 is built in through pybind11.

## Building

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

On Linux (Ubuntu 24.04 or Debian 13), `sudo scripts/linux/setup.sh` installs the compilers and
libraries the build needs, `scripts/linux/build.sh` builds and runs the tests, and
`scripts/linux/package.sh` makes the `.tar.gz` and, with the tools below, the AppImage.
Add `--deb` (dpkg-deb), `--rpm` (rpmbuild), `--flatpak` (Flatpak, flatpak-builder and the
Freedesktop 25.08 Platform and SDK) or `--all` for all three. In WSL use the Linux filesystem
so Unix modes and symbolic links survive. See [Making a release](docs/RELEASING.md) for
installation checks and the Windows winget manifests. For the AppImage, put
`appimagetool-x86_64.AppImage` from [AppImage/appimagetool](https://github.com/AppImage/appimagetool/releases)
and `runtime-x86_64` from [AppImage/type2-runtime](https://github.com/AppImage/type2-runtime/releases)
into `.toolchain/appimage/` (or name the tool in `BL_APPIMAGETOOL`).

**Cross-building ARM64 on x86-64.** On Windows install the MSVC ARM64 build tools alongside
the x64 tools and run `./scripts/build.ps1 -Preset windows-arm64`. On Ubuntu 24.04 run
`sudo bash scripts/linux/setup-arm64.sh` after the usual setup, then
`bash scripts/linux/build.sh linux-arm64`. The latter runs the tests under QEMU. Each preset
builds its own target libraries. Qt's build tools and the interpreter used to pack Python
run on the host. See [Making a release](docs/RELEASING.md) for the package names and checks.

The benchmarks time rebuilds, sketch solving, files and the benchmark parts. They also time the
app's startup, memory, frame rate and previews, and check them against the budgets in
[docs/PLAN.md](docs/PLAN.md) §11. How and when they run is described in §11.3. The
AddressSanitizer build (§11.4) needs the *C++ AddressSanitizer* component of Visual Studio.

Everything the build needs stays inside the project folder and is git-ignored (`.toolchain/`,
`vcpkg_installed/` and `build/`). If you need machine-specific paths, put them in an untracked
`CMakeUserPresets.json` (with a preset that inherits `dev`) or in `scripts/env.local.ps1`, and
`build.ps1` will pick them up.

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
tools/       small programs run by hand, such as the icon maker
```

## Contributing

It's a small project at the moment. Bug reports, ideas and feedback are very welcome in the
issues. We'll open up to code contributions once there are some contribution guidelines.

## Licence

MIT, see [LICENSE](LICENSE). Qt and Open CASCADE are LGPL and are linked dynamically.
