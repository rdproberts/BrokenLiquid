# BrokenLiquid: research and build plan for v1.0

*Draft, November 2026. BrokenLiquid (BL) is free, local, history-based parametric 3D CAD for
Windows. Everything left out of v1 is in [FUTURE_FEATURES.md](FUTURE_FEATURES.md).*

---

## Contents

1. [Vision and principles](#1-vision-and-principles)
2. [v1 scope at a glance](#2-v1-scope-at-a-glance)
3. [Research: the classic desktop CAD layout](#3-research-the-classic-desktop-cad-layout)
4. [Research: modelling, assembly and drawing logic](#4-research-modelling-assembly-and-drawing-logic)
5. [Technology decision](#5-technology-decision)
6. [Architecture](#6-architecture)
7. [UI specification](#7-ui-specification)
8. [Splash screen and startup](#8-splash-screen-and-startup)
9. [File formats and data exchange](#9-file-formats-and-data-exchange)
10. [Windows packaging and shipping](#10-windows-packaging-and-shipping)
11. [Quality: testing and performance budgets](#11-quality-testing-and-performance-budgets)
12. [Roadmap](#12-roadmap)
13. [Risks and mitigations](#13-risks-and-mitigations)
14. [Open decisions](#14-open-decisions)
15. [Sources](#15-sources)

---

## 1. Vision and principles

BrokenLiquid is a free, offline, parametric 3D CAD application. Anyone who has learned
history-based 3D modelling should feel at home within minutes. It follows the standard workflow
(**sketch → feature → part → assembly → drawing**), a conventional screen layout and the usual
mouse and keyboard habits, with its own terminology, icons, look and file formats.

**Principles**

1. **Familiar by design.** Follow the established conventions of history-based modelling for
   layout and workflow, so nothing has to be learned from scratch. Names, icons, artwork and
   file formats are designed for BrokenLiquid (terminology in §3.4).
2. **Local first.** No account, no login and no telemetry by default. Works fully offline.
3. **Finished before it ships, room to grow.** There is no public beta. v1 covers parts,
   assemblies and drawings, with the breadth Phase 8 adds (§12.1): splines and text, threads,
   sheet metal, surfaces, configurations, motion, rendering and more. Architecture choices leave
   room for the items in FUTURE_FEATURES.md without a rewrite.
4. **Reliable before clever.** A smaller feature set that never corrupts a model or silently
   breaks a reference is better than a large, fragile one.
5. **Scriptable.** Every UI command is a registered command with a Python entry point. Anything
   a user can click, a script can do.

---

## 2. v1 scope at a glance

| Area | In v1 | Deferred (see FUTURE_FEATURES.md) |
|---|---|---|
| **App shell** | Splash screen, Home screen, classic CAD layout, command search, Light and Dark themes, undo/redo, autosave and crash recovery. *Phase 8:* 3D mouse support, navigation presets, an assistant panel, Report a Problem | Mouse gestures, selection breadcrumbs, multiple viewports, toolbar customisation UI |
| **Sketching** | 2D sketches on planes and planar faces, core entities, geometric relations, dimensions, constraint solver, status colours, trim/extend/offset/mirror, projecting model edges. *Phase 8:* splines, ellipses and conics, sketch text, sketch patterns, helix and spiral, curves projected onto faces, SVG in and out | 3D sketch, blocks, sketch pictures |
| **Part features** | Extrude, Revolve, Sweep, Loft (add and cut), Fillet, Chamfer, Shell, Draft, Hole (simple + "Hole Builder Lite"), Linear/Circular Pattern, Mirror, reference planes/axes/points/coordinate systems, Combine, Move/Copy Body, equations and global variables, materials, mass properties, measure, section view, appearances. *Phase 8:* modelled threads, primitives, rib, web, dome, emboss and wrap, thin features, variable and face fillets, curve-driven patterns, split and scale, direct face editing, configurations, mesh to solid, sheet metal, surfaces, plastic-part features, weldments, analysis displays, rendering | Mold tools, library features, defeature |
| **Assemblies** | Insert components, fixed/floating, move/rotate with remaining freedom, standard mates, mate error reporting, interference check, BOM data, hide/suppress/transparency. *Phase 8:* exploded views, mechanical and limit mates, motion studies, component patterns, in-context editing, standard parts, robot-simulator export | Large-assembly mode, simplified representations, assembly features |
| **Drawings** | Sheets and templates (ISO and ANSI), three-view layout, model/projected/section/detail/isometric views, hidden-line projection, model-dimension import, auto-dimension, centre marks, hole callouts, notes, BOM table and auto balloons, **one-click Auto Drawing**, PDF/DXF/SVG export | GD&T, surface-finish and weld symbols, broken/broken-out/auxiliary views, revision tables, DWG |
| **Data exchange** | Native `.blpart` / `.blasm` / `.bldraw`, STEP AP214/AP242 and IGES import/export, STL/OBJ/glTF export. *Phase 7:* 3MF export; STL, OBJ and 3MF import; DXF into sketches and drawings. *Phase 8:* send to a slicer, closed meshes to solids, point clouds, board outlines from PCB (Gerber) files | DWG, JT, proprietary kernel and native CAD formats |
| **Extensibility** | Embedded Python API, headless command line, Python plugins; parts keep the data of add-ons that are not installed (ADR 0009) | Add-ons (optional modules bundled in the installer, installed from Tools > Add-ons, ADR 0009) with the first one; C++ plugin ABI for others, plugin marketplace |
| **Shipping** | Windows 10/11 x64 installer and portable zip, file associations, signed binaries, update check, local crash dumps. *Phase 7:* updates that install themselves, Linux (AppImage), macOS. *Phase 8:* ARM64 Windows and Linux, .deb, .rpm and Flatpak packages, winget, a browser viewer | Microsoft Store, delta updates |

---

## 3. Research: the classic desktop CAD layout

Most history-based desktop modellers have shared the same basic screen arrangement for many
years, and people carry its habits from one tool to the next. BrokenLiquid uses that classic
arrangement.

### 3.1 Screen layout

The main elements of the classic layout:

| # | Element | # | Element |
|---|---|---|---|
| 1 | Menu bar | 6 | Selection breadcrumbs |
| 2 | Toolbars | 7 | Model tree filter |
| 3 | Tabbed command toolbar | 8 | Model tree |
| 4 | Configurations panel | 9 | Status bar |
| 5 | Command property panel | | |

Around the graphics area: a transparent view toolbar, search, a help menu and a resource
sidebar on the right.

### 3.2 Component findings and BrokenLiquid decisions

| Classic component | What it does | BrokenLiquid v1 decision |
|---|---|---|
| **Menu bar** | Menus, quick-access tools, search, help | **Adopt.** Logo menu flyout, quick-access buttons (New, Open, Save, Print, Undo, Redo, Rebuild, Options), command search box, Help |
| **Tabbed command toolbar** | Context-sensitive tabbed toolbar; toolbars embedded according to document type | **Adopt** as the *Command Bar*: tabs per document type, large icon + label buttons, flyout groups |
| **Model tree** | Outline of the active part, assembly or drawing; rollback bar; filter; arrow-key navigation; folders; history folder; list of rebuild errors and warnings; feature dependency view | **Adopt** as the *Feature Tree*: rollback bar, filter, folders, History, rebuild issues, parent/child view. **Skip:** attached-documents folder, favourites, comments, markups, tags |
| **Pop-out tree** | Shows the tree over the graphics area while a command panel is open | **Adopt** (cheap and useful) |
| **Command property panel** | Title bar; OK, Cancel, detailed preview, help, keep visible (pin); message box; collapsible group boxes; selection boxes that highlight when active; Tab-key navigation; split bar; floatable and dockable | **Adopt** as the *Property Panel* with all listed behaviours. Active selection box uses the BL accent colour |
| **Configurations panel** | Create, select and view multiple configurations | **Defer** |
| **Selection breadcrumbs** | Context view of the current selection's hierarchy | **v1.1** |
| **In-viewport view toolbar** | Transparent toolbar in each viewport with the common view tools; custom views appear in the view orientation flyout | **Adopt** as the *View HUD*: Zoom to Fit, Zoom to Area, Previous View, Section View, View Orientation, Display Style, Hide/Show Items, Edit Appearance, View Settings |
| **Graphics area** | Reference triad, triad manipulator, origin, view toolbar, OK/Cancel corner, right-click advance selection, callouts and handles, shaded and dynamic previews, system colours, 1/2/4 viewports, image capture, video recording | **Adopt:** triad, origin, Confirm Corner, callouts/handles, previews, colour options, image capture. **Defer:** multiple viewports, video |
| **Resource sidebar** | Resources, a reusable parts library, file explorer, view palette, appearances/scenes/decals, custom properties | **Adopt** as the *Resource Pane*: Home/Resources, File Explorer, View Palette, Appearances, Properties. The parts library is deferred |
| **Status bar** | Tool descriptions, rebuild indicator, sketch status and pointer coordinates, measurements of the selection, "editing part in assembly" message, unit-system switcher | **Adopt** all of these |
| **Start-up dialog** | Home, recent files, learning material, alerts; online sign-in | **Adopt** as the *Home screen*: Home, Recent, Learn. No login, no alerts feed |
| **Commands, menus, toolbars** | Menu bar, mouse gestures, toolbars, repeat last command, recent commands (last ten unique), customisation, multi-touch | **Adopt:** repeat last command, recent commands, keyboard customisation. **v1.1:** mouse gestures. **Later:** toolbar customisation, touch |
| **Drag handles** | Create and modify geometry with drag handles and rulers | **Started:** arrows drag the extrude depths, an offset plane's distance and the section view's offset; rulers **v1.1** |
| **Message bars** | Document-specific information bar at the top of the window | **Adopt** (read-only, imported geometry, rebuild needed, recovered file) |
| **Display overview** | Display settings of every item in one list | **Defer** |

### 3.3 Interaction conventions

These are the habits people bring with them from other modellers. BL supports all of them in v1
unless marked.

- **Accepting a feature:** Enter or OK; Esc or Cancel; right-click → OK; or the **Confirm
  Corner** (OK/Cancel icons, top-right of the graphics area; Exit Sketch/Cancel Sketch while
  sketching). Pressing **D** moves the OK/Cancel buttons to the pointer and back.
- **Property panel selection boxes:** one box is active at a time; picks in the graphics area or
  tree go into the active box; the right-click advance pointer moves to the next box.
- **Live preview:** a translucent preview of the feature updates as values change, before OK.
- **Sketch status colours:** under-defined entities are blue, fully defined are black, over-defined
  are red. The status bar shows the sketch state. A sketch does not have to be fully defined
  before it is used in a feature. BL adds a colour-blind-safe alternative palette.
- **Over-defined sketches:** BL offers "make this dimension driven" and a repair assistant
  (*Sketch Doctor*).
- **Rollback bar:** drag the bar in the tree to temporarily show the model at an earlier step;
  new features insert at the bar.
- **Repeat last command** with Enter; **recent commands** list (last ten unique).
- **Quick Bar on the S key** and a small **context toolbar** next to the pointer after a selection.
- **Box selection:** drag left→right selects items fully inside; right→left selects items crossed.
- **Mouse navigation:** see §7.6.

### 3.4 BrokenLiquid terminology

BL gives each part of its interface a clear, consistent name. Generic CAD terms (extrude, fillet,
mate, sketch, view palette) keep their usual meaning.

| Idea | BrokenLiquid term |
|---|---|
| Tabbed, context-sensitive command toolbar | Command Bar |
| History tree of the document | Feature Tree |
| Options panel of the running command | Property Panel |
| Sets of dimension and suppression values per part | Variants (future) |
| Transparent view toolbar in the viewport | View HUD |
| Resource sidebar on the right | Resource Pane |
| OK/Cancel icons in the graphics area | Confirm Corner |
| Drag handles and rulers on features | Live Handles |
| Shortcut toolbar on a key | Quick Bar |
| Radial mouse-gesture menu | Gesture Wheel (future) |
| Sketch repair assistant | Sketch Doctor |
| Guided hole creation | Hole Builder |
| Library of standard fasteners and parts | Insert Standard Part |
| List of rebuild errors and warnings | Rebuild Issues |
| Collect a design and its references for sharing | Pack & Bundle (future) |
| Automatic tolerancing | Auto-Tolerance (future) |
| Start-up screen | Home screen |
| Native part / assembly / drawing files | `.blpart` / `.blasm` / `.bldraw` |

### 3.5 Small extras for v1

The classic layout has hardly changed in years, so BL can aim at it without chasing a moving
target. A few small touches are worth having from the start:

- One-click **Reset to defaults** in Options (and per-section reset).
- **File-name sanitising** on save (leading and trailing spaces stripped).
- **Coordinate systems** as first-class reference geometry.

---

## 4. Research: modelling, assembly and drawing logic

### 4.1 Part building logic

1. A new part opens from a template with the **origin** and three default planes
   (**Front, Top, Right**).
2. The user selects a plane or planar face and starts a **sketch**.
3. Sketch entities are constrained with **relations** (horizontal, coincident, tangent…) and
   **dimensions**. Status colours show what is still free.
4. The sketch feeds a **feature** (extrude, revolve…), which adds or removes material.
5. Features stack in **history order** in the tree. Each feature has parents (the sketch, the faces
   or edges it references) and may have children.
6. Editing any feature or dimension **regenerates** everything downstream.
7. The **rollback bar** lets the user insert features earlier in history.

BL follows this history-based, parent/child model throughout.

### 4.2 Assembly logic

- The **first component** inserted is fixed at the assembly origin. Later components **float**
  with six degrees of freedom until mates remove them.
- **Standard mates:** angle, coincident, concentric, distance, lock, parallel,
  perpendicular, tangent. Each has an alignment option (aligned / anti-aligned) and a flip.
- **Advanced mates:** limit, linear/linear coupler, path, profile centre, symmetric,
  width. These are deferred to v1.x.
- Conflicting mates are reported as errors and the component is flagged in the tree.
- Dragging a component moves it only within its remaining degrees of freedom.

### 4.3 Drawing logic

- A **three-view** command creates three related orthographic views. The top and side views are
  aligned to the front view.
- The **View Palette** offers images of the eight standard orientations (Front, Right, Top, Back,
  Left, Bottom, Current, Isometric) plus custom views, to drag onto a sheet. A placed view starts
  projected-view placement automatically.
- **Model dimensions** brings in the dimensions and annotations that already exist in the model.
- **Auto-dimensioning** adds horizontal and vertical reference dimensions as baseline, chain or
  ordinate.
- **Auto-ballooning** places balloons outside the view border with leaders that don't cross.
- A document setting can add balloons, and dimensions marked for drawings, to new views
  automatically.

These are usually separate commands. BL's **Auto Drawing** chains them into one command that
produces a usable first-draft drawing (§6.9).

---

## 5. Technology decision

### 5.1 Requirements for the stack

1. A real **B-rep solid-modelling kernel** (booleans, fillets, shelling, STEP), free to ship.
2. **Native performance** for regeneration, hidden-line projection and large assemblies.
3. A mature **desktop UI toolkit** with dockable panels, trees, dense forms and HiDPI support.
4. **Long-term reach:** scripting for users, plugins, AI and automation, and a path to Linux and
   macOS.
5. Licences that allow free distribution and keep BrokenLiquid's own licence choice open.

### 5.2 Options considered

| Option | Kernel | Verdict |
|---|---|---|
| **C++ + Qt 6 + Open CASCADE (OCCT) + embedded Python** | OCCT, native | **Chosen.** Native speed, the kernel's own language, proven CAD UI stack, Python for reach |
| C# / .NET + WPF or WinUI + OCCT via C++/CLI wrapper | OCCT through interop | Good Windows UI, but every kernel call crosses a hand-maintained interop layer; Windows-only UI; two-language complexity in the hottest code |
| Rust + egui/Slint + truck or Fornjot | Pure-Rust kernels | Excellent language, but the Rust B-rep kernels are early-stage and OCCT bindings are partial. Revisit for isolated modules later |
| C++ + SMLib (open source since October 2026, in NVIDIA's USD BRep) | SMLib, native | Not available when the stack was chosen. Looked at again in ADR 0011: Open CASCADE stays; SMLib is a reference for single operations |
| Electron/Tauri + opencascade.js (WebAssembly) | OCCT compiled to WASM | Slower kernel, memory limits, heavy runtime. Good fit for a future **web viewer**, not the main app |
| Python + PySide6 + pythonOCC | OCCT via Python | Fastest to prototype, but slow at scale and harder to package. Python is used as the *scripting layer* instead |
| Fork an existing open-source CAD application (LGPL) | OCCT | Large head start, but brings a different UI paradigm, a different scene graph and a large legacy codebase. Making it feel like the classic layout means fighting it. Use open-source CAD code as a **reference** and reuse individual LGPL components |

### 5.3 Decision

| Layer | Choice | Why |
|---|---|---|
| **Core language** | **C++20** (MSVC on Windows; Clang/GCC later) | Same language as the kernel and UI toolkit; zero-overhead access to OCCT; OCCT 8 requires at least C++17 |
| **Geometry kernel** | **Open CASCADE Technology 8.0.x** | The only mature, free B-rep kernel. Booleans, fillets, offsets, sweeps, lofts, STEP/IGES, mass properties and hidden-line removal for drawings. 8.0.0 shipped May 2026 with 500+ changes since 7.9; 8.0.1 maintenance release July 2026 |
| **UI toolkit** | **Qt 6 Widgets** (6.8 LTS or newest 6.x at project start) | Industry standard for desktop CAD; dockable panels, trees, property forms, HiDPI, accessibility support, cross-platform. Widgets suit dense tool UIs better than QML |
| **3D viewport** | **OCCT visualisation (AIS/V3d, OpenGL)** inside a Qt `QOpenGLWidget` | Built-in shaded/HLR display, sub-shape selection, highlighting, clipping planes, view cube, instancing. OCCT ships a Qt viewer sample to start from |
| **Scripting & plugins** | **Embedded CPython 3.14** via **pybind11** (ADR 0010) | Python is the common language of engineering, data and AI. Gives users macros, automation and plugins without a C++ toolchain |
| **Build** | **CMake + Ninja + vcpkg** (manifest mode), **CMakePresets** | Reproducible dependency builds; CI-friendly |
| **Installer** | **Inno Setup 6** for v1 (WiX MSI later if needed) | Simple, free, per-user installs, file associations, signing hooks |

**Why this holds up in the long run:**

- *Optimisation:* everything performance-critical (kernel, regeneration, projection, rendering)
  runs as native C++ with no interop boundary. Regeneration and projection run on worker threads.
- *Accessibility for future features:* the Python API makes BL scriptable by non-C++ developers
  and is the natural home for AI features, CAM, FEA hand-off and batch tools. Qt and OCCT are
  cross-platform, so Linux and macOS ports later need no rewrite. Qt also provides UI accessibility
  (screen readers, keyboard navigation, scaling).

### 5.4 Third-party libraries and licences

| Library | Purpose | Licence (verify at adoption) |
|---|---|---|
| Open CASCADE Technology 8 | B-rep kernel, visualisation, STEP/IGES, HLR | LGPL-2.1 with OCCT exception |
| Qt 6 (Base, Gui, Widgets, OpenGLWidgets, Svg, PrintSupport) | UI, PDF/SVG output, printing | LGPL-3 (dynamic linking) |
| Eigen 3 | Linear algebra for the sketch and mate solvers (own code, ADR 0005/0007) | MPL-2.0 |
| pybind11 | Python bindings | BSD-style |
| CPython 3.14 | Scripting runtime | PSF |
| nlohmann/json | Document model serialisation | MIT |
| minizip-ng or libzip | Native file container | zlib / BSD-3 |
| spdlog + fmt | Logging | MIT |
| muparser or exprtk | Equations and global variables | permissive (BSD/MIT) |
| GoogleTest or Catch2 | Tests | BSD-3 / BSL-1.0 |
| oneTBB (optional, via OCCT) | Parallelism | Apache-2.0 |
| FreeType (via OCCT) | Text rendering | FTL (BSD-style) |
| WinSparkle (later) | Update UI | MIT |
| SARibbon (optional) | Ribbon widget, if the custom Command Bar is not enough | MIT |
| OndselSolver (reference only) | Open-source assembly solver, used as a reference for our own (ADR 0005) | Reported LGPL-2.1; confirm the repo's LICENSE |

**Avoid** GPL-only libraries in the main executable (for example libdxfrw and some open-source
sketch solvers) so BrokenLiquid's own licence stays a free choice. GPL tools can still run as separate
processes later (FEA solvers, mesh tools).

### 5.5 Licensing implications

- Link Qt and OCCT **dynamically** and ship their DLLs unmodified (or publish modifications).
  Users must be able to swap the LGPL libraries.
- Ship all licence texts in `licenses/` and show them in **Help → About → Third-party licences**.
- Qt's guidance warns that some app stores have rules that conflict with the LGPL. Check this
  before any Microsoft Store release.
- BrokenLiquid's own licence is MIT (decided 2026-11-26, §14).

---

## 6. Architecture

### 6.1 Layers

```
┌──────────────────────────────────────────────────────────────────────────┐
│  APP SHELL (Qt Widgets)                                                  │
│  Splash · Main window · Command Bar · Feature Tree · Property Panel ·    │
│  Resource Pane · View HUD · Status bar · Home screen · Options           │
├──────────────────────────────────────────────────────────────────────────┤
│  COMMAND LAYER   Command registry · transactions · undo/redo · selection │
├──────────────────────────────────────────────────────────────────────────┤
│  DOCUMENTS   PartDocument · AssemblyDocument · DrawingDocument           │
│              feature graph · parameters & equations · regeneration       │
├───────────────┬────────────────┬─────────────────┬───────────────────────┤
│  SKETCH       │  FEATURES      │  ASSEMBLY       │  DRAWING              │
│  entities,    │  extrude,      │  components,    │  sheets, views,       │
│  constraints, │  fillet, ...   │  mates, solver, │  HLR projection,      │
│  own solver   │  (OCCT ops)    │  interference   │  annotations, BOM     │
├───────────────┴────────────────┴─────────────────┴───────────────────────┤
│  KERNEL SERVICES   OCCT wrappers · persistent naming · shape cache ·     │
│                    healing · tolerance policy                            │
├──────────────────────────────────────────────────────────────────────────┤
│  RENDER   OCCT AIS/V3d in QOpenGLWidget · selection · highlight · clip   │
├──────────────────────────────────────────────────────────────────────────┤
│  I/O   native zip container · STEP/IGES/STL/OBJ/glTF · PDF/DXF/SVG       │
├──────────────────────────────────────────────────────────────────────────┤
│  PYTHON API (pybind11) · plugin host · headless CLI                      │
└──────────────────────────────────────────────────────────────────────────┘
```

Rule: lower layers never include headers from upper layers. Documents and features compile and
test **without Qt Widgets**, so the headless CLI and Python API reuse them unchanged.

### 6.2 Repository layout

The planned layout. So far the part document and native files live in `src/doc` and the features
in `src/kernel`; the README lists what exists today.

```
broken-liquid/
├─ CMakeLists.txt · CMakePresets.json · vcpkg.json
├─ src/
│  ├─ core/        ids (UUID), units, math, settings, logging, error types
│  ├─ kernel/      OCCT wrappers, persistent naming, shape cache, healing
│  ├─ sketch/      entities, constraints, solver (ADR 0007), profile/region finder
│  ├─ features/    one file per feature (Extrude, Revolve, Fillet, ...)
│  ├─ part/        PartDocument, feature graph, regeneration, equations
│  ├─ assembly/    AssemblyDocument, components, mates, mate solver
│  ├─ drawing/     sheets, views, HLR engine, annotations, BOM, Auto Drawing
│  ├─ io/          native format + migrations, STEP/IGES/STL/OBJ/glTF, PDF/DXF/SVG
│  ├─ render/      viewer widget, presentations, selection, highlight
│  ├─ ui/          main window, Command Bar, panels, Property Panel pages, dialogs
│  ├─ app/         main.cpp, splash, startup pipeline, single-instance
│  └─ python/      bindings module `brokenliquid`, plugin loader, console
├─ resources/      SVG icons, themes (QSS), templates, sheet formats, splash art
├─ tests/          unit, regression models, golden drawings, fuzz
├─ installer/      Inno Setup script, file-association assets
└─ docs/           PLAN.md, FUTURE_FEATURES.md, adr/ (architecture decision records)
```

### 6.3 Core patterns

- **Command registry.** Every action (Extrude, Mate, Zoom to Fit…) is a `Command` with id, label,
  tooltip, SVG icon, default shortcut, an `isEnabled(context)` predicate and a handler. The
  Command Bar, menus, Quick Bar, context toolbar, command search, keyboard map and Python API all
  read from this one registry. Plugins add commands the same way.
- **Transactions and undo.** Every document change happens inside a named transaction
  ("Edit Extrude1"). Undo/redo restores the document model (not geometry), then regenerates.
  Unlimited undo per document, bounded by memory.
- **Selection manager.** Holds typed selections (face, edge, vertex, feature, component, view,
  annotation), each stored as a *persistent reference* (§6.5), never as a raw OCCT pointer.
- **Threading.** Regeneration, HLR projection, STEP import and mass properties run on worker
  threads with progress and cancel. The UI thread only updates presentations. OCCT shapes are
  immutable once produced, so sharing between threads is safe.
- **Error model.** Feature failures never throw to the UI. Each feature stores a status
  (OK / warning / error + message). Failing features show in the tree and in *Rebuild Issues*;
  downstream features are skipped, not deleted.
- **Architecture decision records.** Each major choice gets a short ADR in `docs/adr/`.

### 6.4 Part document and regeneration

```
PartDocument
├─ Origin, Front/Top/Right planes (fixed features)
├─ Features[]          ordered history (the Feature Tree)
│   └─ Feature         id (UUID), name, type, parameters, references[], suppressed,
│                      status, cachedResult {shape, namingMap}
├─ Parameters          global variables + equations (dependency-sorted)
├─ Material, Appearances, Custom properties, Units
└─ RollbackIndex
```

- **Regeneration:** when feature *k* changes, re-run features *k..n* in order. Each feature takes
  the previous body and produces a new body plus a naming map. Results are cached per feature, so
  rollback and undo are instant until something actually changes.
- **Dependency graph:** built from references (sketch → feature, face → sketch plane,
  edge → fillet). Used for parent/child display, delete warnings ("Fillet2 depends on this") and
  to skip unaffected features later (v1 regenerates linearly from the first changed feature).
- **Multibody:** a part can contain several solid bodies. Features choose "merge result" or
  "new body", as usual in CAD.
- **Equations:** `Sketch1.D1 = Width / 2` style. Parsed with muparser/exprtk; dependency
  order resolved by topological sort; cycles reported as errors.

### 6.5 Persistent naming (the biggest architectural risk)

The **topological naming problem**: after an upstream edit, OCCT may renumber faces and edges, so
a fillet that referenced "edge 12" now hits the wrong edge. Open-source CAD tools lived with this
for years, and recent element-naming algorithms only *mitigate* it: they detect broken references
and only auto-repair when confident. BL has to design for this from the start.

**Approach: generative names + geometric fallback**

1. **Never store indices.** References store an `ElementName` plus a small geometric signature.
2. **Name by origin.** Each feature records how every output face/edge/vertex was created, using
   OCCT's `BRepBuilderAPI_MakeShape::Generated()`, `Modified()` and `IsDeleted()` history:
   - Extrude side face → `Extrude1/Side(Sketch1/Line3)` (sketch entity ids are stable UUIDs)
   - Caps → `Extrude1/StartCap`, `Extrude1/EndCap`
   - Edges → the sorted pair of adjacent face names: `E[Extrude1/Side(Sketch1/Line3) | Extrude1/EndCap]`
   - Vertices → the sorted triple of face names
   - Boolean results → modified faces inherit their source names; new faces get tool names
   - Fillet face → `Fillet2/Blend(<name of the edge it replaced>)`
3. **Resolve after regeneration:** exact name match → if several (face split), pick by
   signature and raise a warning → if none, geometric match (surface type, normal, centroid,
   area) above a confidence threshold → otherwise mark the reference **broken** in the tree and
   ask the user. Never guess silently.
4. **Guide users toward stable models:** default sketch placement on reference planes, easy
   "sketch on plane offset from face", and a warning icon when a reference was repaired.
5. **Spike in Phase 0:** compare our own naming map against OCCT's OCAF `TNaming` framework and
   published element-map approaches. Record the decision as an ADR.

Assemblies (mates) and drawings (dimensions) use the same persistent references, so this one
system protects the whole product.

### 6.6 Sketch subsystem

| Group | v1 contents |
|---|---|
| **Entities** | Point, Line, Centreline, Midpoint line, Rectangle (corner, centre, 3-point corner, 3-point centre, parallelogram), Circle (centre, perimeter), Arc (centre-point, tangent, 3-point), Slot (straight, centre-point), Polygon, construction toggle |
| **Tools** | Sketch fillet, sketch chamfer, Offset, Project Edges (copy model edges into the sketch), Trim, Extend, Mirror, Move/Copy/Rotate/Scale, linear and circular sketch patterns |
| **Relations** | Horizontal, Vertical, Coincident, Midpoint, Collinear, Parallel, Perpendicular, Tangent, Concentric, Equal, Symmetric, Fix, Merge |
| **Dimensions** | One Dimension command, the type follows the picks: linear (horizontal/vertical/aligned), angular, radius, diameter, arc length; driving vs driven; double-click to edit; values accept equations and units ("25.4mm", "1in") |
| **Inference** | Snaps (endpoint, midpoint, centre, quadrant, intersection, on-curve), inference lines, automatic relations while drawing (horizontal/vertical/coincident/tangent) |
| **Solver** | Own minimum-norm Gauss–Newton on Eigen ([ADR 0007](adr/0007-sketch-solver-own.md)). Degrees-of-freedom analysis drives status colours and the status-bar text: *Under Defined / Fully Defined / Over Defined* |
| **Profiles** | Region finder builds closed loops and faces (with holes) from the sketch, so the user can pick regions for features (contour selection) |

### 6.7 Part features in v1

| Feature | Key options | OCCT basis |
|---|---|---|
| Extrude and Extrude Cut | Blind, Through All, Up To Vertex, Up To Surface, Mid Plane; Direction 2; draft angle; flip side to cut; merge result | `BRepPrimAPI_MakePrism`, `BRepFeat_MakeDPrism`, booleans |
| Revolve and Revolve Cut | Axis from centreline or edge; angle; two directions | `BRepPrimAPI_MakeRevol` |
| Sweep and Sweep Cut | Profile + path; keep normal constant / follow path | `BRepOffsetAPI_MakePipeShell` |
| Loft and Loft Cut | Ordered profiles; optional guide curves (v1.1) | `BRepOffsetAPI_ThruSections` |
| Fillet | Constant radius; edges, faces, features; tangent propagation | `BRepFilletAPI_MakeFillet` |
| Chamfer | Distance-distance, angle-distance | `BRepFilletAPI_MakeChamfer` |
| Shell | Faces to remove, thickness, outward option | `BRepOffsetAPI_MakeThickSolid` |
| Draft | Neutral plane, faces, angle | `BRepOffsetAPI_DraftAngle` |
| Hole / Hole Builder Lite | Simple, counterbore, countersink, tapped (cosmetic thread); ISO metric and ANSI inch size tables; positions from sketch points | Revolved profile + boolean cut; thread metadata stored for drawing callouts |
| Linear / Circular Pattern | Features or bodies; spacing, count, two directions; skip instances | `gp_Trsf` copies + boolean fuse/cut |
| Mirror | Features, faces or bodies about a plane | `BRepBuilderAPI_Transform` + boolean |
| Reference geometry | Plane (offset, angle, 3 points, parallel at point, normal to curve, mid-plane), Axis, Point, Coordinate System | `gp_Pln`, `gp_Ax1`, `gp_Ax3` |
| Combine | Add / subtract / common between bodies | `BRepAlgoAPI_Fuse/Cut/Common` |
| Move/Copy Body | Translate/rotate with dimensions | `BRepBuilderAPI_Transform` |
| Imported body | Dumb solid from STEP/IGES as a base feature; can be built on | `STEPCAFControl_Reader` |

**Evaluate tools:** Measure (distance, angle, radius, area, perimeter between any picks),
Mass Properties (volume, mass, centre of mass, inertia via `BRepGProp`), Section View (live clip
plane), Check Geometry (`BRepCheck_Analyzer`), Rebuild Issues list.

**Materials:** small built-in library (steels, aluminium alloys, ABS, PLA, nylon, brass, wood)
with density, plus user materials in JSON.

**Robustness policy:** fuzzy booleans (`SetFuzzyValue`), `ShapeFix` healing on import, tolerance
checks after each feature, and a clear error when OCCT fails. Never a half-built body.

### 6.8 Assembly subsystem

- **Components:** references to `.blpart` / `.blasm` files (relative path + file UUID) plus a
  transform. Same part used many times = **shared geometry**: the part is opened, built and
  triangulated once, however many components use it. Each component has its own display object
  (§11.5 has what is left to do there).
- **Sub-assemblies** are rigid: the assembly above sees everything in a `.blasm` as one part, with
  face names made unique by component. An assembly cannot be used inside itself.
- **States:** fixed / floating; hidden; suppressed; transparent; isolate.
- **Mates (v1):** Coincident, Parallel, Perpendicular, Tangent, Concentric, Distance, Angle, Lock,
  each with aligned/anti-aligned and flip. Mates live in a *Mates* folder in the tree and under
  each component.
- **Mate solver:** our own on Eigen, with OndselSolver as a reference
  ([ADR 0005](adr/0005-assembly-solver.md)).
  - Each floating component has 7 parameters (position + unit quaternion).
  - Each mate becomes residual equations between referenced geometry (planes, axes, points).
  - Solve with Levenberg–Marquardt from the current positions (minimal movement = predictable
    behaviour). Split the assembly into independent rigid clusters first for speed.
  - The Jacobian rank gives remaining degrees of freedom: drive drag behaviour and
    *under/fully/over-defined* status per component.
  - Redundant or conflicting mates are detected and named in the error message.
- **Drag to move:** the mates always hold exactly; the dragged point follows the pointer along the
  motions they leave free, anywhere on the line of sight.
- **Component patterns and mirrors (Phase 8):** copies of components in a row (along an edge or a
  face's normal), round an axis, or across a plane. The file keeps the pattern, not the copies: the
  rebuild makes them again, with the same ids, so mates to a copy hold. Copies follow what they copy
  and are fixed; they are counted, checked and exported like any component. A placement cannot
  mirror, so a mirrored copy is the part turned: its mirror image when the part is the same on both
  sides of one of its own planes, turned over (and said so) when it is not. Opposite-hand parts, a
  mirrored part file of their own, are for later.
- **Standard parts (Phase 8):** hex bolts, socket head and countersunk screws, nuts, washers, dowel
  pins and ball bearings, metric (ISO) and inch (ASME), made from their standards' tables as
  ordinary part files in a "Standard Parts" folder beside the assembly, and used again from there.
  A plain shank is the default; the thread can be modelled. Picking a hole's round face sizes the
  part for it (a clearance hole takes the largest screw through it, long enough for a nut; a tapped
  one its thread, one and a half diameters long) and mates it in: concentric with the hole and
  seated on the face round its upper end, or the other end.
- **Mechanical mates and limits (Phase 8):** gear (two axes turn at the ratio of their pitch
  diameters, opposite ways or the same), rack and pinion (a straight edge moves as far as the
  pinion's pitch circle rolls), screw (concentric, and a turn moves it along by the pitch, right- or
  left-handed) and hinge (concentric, centres together on circular edges). Distance, angle and hinge
  mates can keep between a smallest and a largest value: a limit that holds counts as a mate at
  that value, and lets go when the motion turns back. Turns are counted from where each solve
  starts, so gears follow drags and turns of a component; a hinge counts from where it was made.
  Limited hinges are revolute joints in URDF. Slot (a pin kept on a straight slot's middle plane and
  between its ends, the slot found from any of its faces) and cam (a follower, a point, ball,
  roller or round edge, kept on a cam's outline, found from one of its faces by cutting across the
  faces round it; arcs kept exact, other curves to 0.1 µm).
- **Exploded views (Phase 8):** named lists of steps, each moving some components a distance along
  a direction (an edge, a face's normal, a plane or an axis). They only move where components are
  shown: placements, mates and drags work as when assembled. One is shown at a time, saved with the
  assembly, with explode lines from where each component was to where it is shown. A drawing view
  can show one, its explode lines drawn as thin chain lines, and balloon it like any other view.
- **Interference detection:** pairwise bounding-box filter, then `BRepAlgoAPI_Common` volume;
  results listed and highlighted in red.
- **BOM data:** per component: part number, description, material, quantity, custom properties;
  a sub-assembly as one item or as its parts. Feeds drawing BOM tables.
- **STEP:** a STEP assembly opens as an assembly of part files in a new folder beside it
  (sub-assemblies flattened, every component fixed where the file has it) or as one part.
  Export keeps each part once, placed by its components.
- **Saving:** assembly saves only its own file; part edits save to their own files. Missing
  references open a "locate file" dialog.

### 6.9 Drawing subsystem and Auto Drawing

**Building blocks**

| Item | v1 contents |
|---|---|
| Sheets | ISO A4–A0 and ANSI A–E; landscape/portrait; multiple sheets per drawing |
| Templates | Sheet sizes, borders, title blocks, standard and notes kept as a `.bldraw-t` file (Save As Template). Title-block fields bind to properties (`{PartNumber}`, `{Material}`, `{Scale}`, `{Sheet}`, `{Date}`, `{DrawnBy}`); a drawing's own property goes before the model's |
| Standards | **ISO** (first-angle projection) and **ANSI** (third-angle). Line weights and types per standard: thick visible, thin dashed hidden, chain centrelines; text heights; arrow styles; decimal places |
| Views | Three-view layout, Model View (eight orientations, like the View Palette), Projected, Section (full; hatched cut faces), Detail (circle + scaled view), Isometric (HLR lines; shaded views come after v1) |
| Engine | OCCT hidden-line removal: **`HLRBRep_Algo`** (exact) up to 1,500 faces, **`HLRBRep_PolyAlgo`** (polygonal) above. Extract visible sharp edges, optional tangent edges, hidden edges, silhouettes. Run per view on worker threads; a view is projected again only when its model or direction changed (ADR 0004) |
| 2D↔3D link | Each projected 2D edge keeps the persistent name of its 3D source edge, so dimensions stay attached after model changes. **Phase 0 spike:** prove this mapping with HLR output |
| Annotations | Dimension (linear, aligned, angular, radius, diameter, ordinate), centre marks, centrelines, notes with property links, hole callouts (from Hole Builder data), cosmetic thread display, balloons |
| Tables | Bill of Materials (top-level or parts-only), general tables |
| Associativity | Model change → views re-project → annotations re-attach via persistent names → anything that cannot re-attach is shown as *dangling* (distinct colour) and listed |
| Export | PDF (vector, via `QPdfWriter`), SVG (own writer: millimetres, layers, real text), DXF (own minimal R2000 ASCII writer; avoids GPL libraries), PNG; print via `QPrinter`, at true size whatever the paper |

**Auto Drawing pipeline (one click: "Make Drawing")**

1. **Pick settings:** template, standard (ISO/ANSI), sheet size. Defaults come from Options and
   the dialog is optional.
2. **Choose the base view:** score each of the six principal orientations by projected area,
   number of visible circular edges and number of feature dimensions that are true-length in that
   view. The best score becomes the Front view (user can override).
3. **Lay out views:** Front + Top + Right (or Left/Bottom per projection angle) + Isometric in the
   free corner. Add a section view automatically when the part has internal features
   (holes/cuts hidden in all three views).
4. **Choose a scale** from the preferred series (1:1, 1:2, 1:5, 1:10, 2:1, 5:1…) so all views fit
   inside the drawing area with margins for dimensions.
5. **Import model dimensions:** take sketch and feature dimensions, place each **once** in the view
   where its entities appear true-length and visible (no duplicate dimensions across views).
6. **Fill gaps:** always add overall length/width/height. Add baseline dimensions for any feature
   still not located.
7. **Add centre marks and centrelines** for holes and cylinders; **hole callouts** for Hole Builder
   holes (for example "4× Ø6.6 THRU, ⌴ Ø11 ↧ 6.4").
8. **Arrange annotations:** move dimensions outside the view outline, stagger parallel dimensions
   by standard spacing, remove overlaps (greedy placement + local repulsion pass).
9. **Assemblies:** isometric view, **BOM table** and **auto balloons** (sorted clockwise, leaders
   not crossing) in addition to the views.
10. **Title block:** fill from document properties; scale and sheet numbers automatic.
11. **Result:** an editable drawing, not a picture. Every view and dimension can be moved or
    changed afterwards.

**Success target:** for the benchmark parts (§12), at least 80% of auto drawings need no manual
change to be readable and fully dimensioned for manufacture of simple parts. Dimension placement
quality is an R&D item; expect iteration.

**As built (Phase 5):** all ten benchmark parts and all three assemblies meet the target, in ISO and in
ANSI. `tests/test_drawing.cpp` checks for each that nothing is undimensioned (`checkDimensions`), that
no texts, views or tables overlap or leave the sheet, and compares the ten part drawings with golden
SVG files.

- **Auto Dimension** works on the model, not on the drawn lines: along each model axis, flat faces and
  the axes of holes and arcs are places, dimensions connect places, and the part is located when
  everything is connected. Dimensions its sketches and features were made with come first; what they
  leave open counts from an edge. It only adds what is missing, so it also completes a drawing made by
  hand or one whose part has changed.
- **Known gaps:** a section line drawn by hand does not follow a hole that moves; an assembly gets no
  overall dimension across a side where a round part is the outermost.

### 6.10 Rendering and viewport

- **Widget:** OCCT `V3d_View` in a `QOpenGLWidget`, MSAA anti-aliasing, gradient background.
- **Display styles** (the usual set): Shaded with Edges, Shaded, Hidden Lines
  Removed, Hidden Lines Visible, Wireframe. Perspective toggle.
- **Selection:** face/edge/vertex/body/component with pre-highlight on hover; selection filters;
  "Select Other" for hidden entities.
- **Helpers:** reference triad (bottom-left), origin markers, `AIS_ViewCube` (optional, off by
  default to keep the classic look), section clipping via `Graphic3d_ClipPlane`, temporary
  axes, dimension display in the model.
- **Previews:** translucent yellow preview for features before OK.
- **Performance:** tessellation quality tied to document "image quality" setting; instanced
  components; frustum culling handled by OCCT; target 60 fps (§11).
- **Fallback:** if OpenGL 3.3 is not available (old GPUs, VMs), warn and offer the software
  OpenGL fallback (Mesa `opengl32.dll`) bundled as an optional component.

### 6.11 Python API and headless use

```python
import brokenliquid as bl

part = bl.new_part(units="mm")
sk = part.sketch(on="Front")
rect = sk.rectangle_center((0, 0), width=100, height=60)
sk.dimension(rect.width, 100)
base = part.extrude(sk, depth=20)
part.fillet(base.edges(parallel_to="Z"), radius=5)
part.hole(face=base.end_cap, kind="counterbore", size="M6",
          positions=[(-35, -20), (35, -20), (-35, 20), (35, 20)])
part.save("plate.blpart")

dwg = bl.auto_drawing(part, standard="ISO", sheet="A3")
dwg.export("plate.pdf")
```

- **In-app:** Python console panel, macro run/record (record = v1.1), plugins.
- **Plugins:** folder per plugin in `%APPDATA%\BrokenLiquid\plugins\` with a `plugin.toml`
  manifest (name, version, min BL version, commands, panels). Loaded after startup; failures are
  isolated and reported, never fatal.
- **Headless CLI:** `BrokenLiquid.exe --headless script.py`, plus `blcli` verbs:
  `blcli run script.py`, `blcli convert in.step out.stl`, `blcli drawing part.blpart out.pdf`,
  `blcli massprops part.blpart`, `blcli info part.blpart`. Same core libraries, no window.
- **Guide:** [PYTHON.md](PYTHON.md), also under Help > Python Guide. Decisions:
  [ADR 0010](adr/0010-embedded-python.md).

### 6.12 Add-ons

Big modules that only some users need (simulation first) are **add-ons** (ADR 0009):

- **One installer carries them all**, packed. Nothing is downloaded separately: Tools > Add-ons
  unpacks one when the user wants it, and a part that needs one asks to install it ("included,
  nothing to download").
- **The core never depends on an add-on.** An add-on is a DLL released with the app that
  registers its commands, feature types, document types, file formats and panels with the core's
  registries. It costs nothing at start-up beyond reading its manifest; its DLL loads on first use.
- **Files keep add-on data** (features with `"addon"`, `model.json`'s `"addons"` object, archive
  files under `addons/`) even when the add-on is missing: the part opens, the rest builds, and
  saving writes the add-on's data back unchanged. Unknown feature types from newer versions are
  kept the same way.
- Assemblies and drawings stay in the core but register through the same registries, so the
  add-on path is in use before the first add-on.

### 6.13 MCP server

AI assistants that speak the Model Context Protocol (MCP) model with BrokenLiquid through
`blcli mcp`: a server on standard input and output (JSON-RPC, one message a line), which the
assistant's app starts. Help > Connect an AI Assistant shows the settings to give it.

- **Where it works.** While BrokenLiquid is open, `blcli mcp` hands each request to the window
  over a local socket that only the same user can reach (`AssistantLink`): the user sees each step,
  every call is one undo step, and Esc stops it. The window asks once per session whether to let
  an assistant in. Otherwise the server works headless, on documents that last as long as the
  session and in the files it saves. Work stays where it began: once something was done headless,
  a window opened later is not used.
- **Tools.**
  - `python`: Python with `import brokenliquid as bl` done (§6.11). What it defines stays for the
    next call, and the value of a last expression is printed, as in the console. `input()` reads
    nothing.
  - `inspect`: the open documents; of a part its features with their state and messages, its bodies
    with volume and size, its values and equations; of an assembly its components and mates; of a
    drawing its sheets and views.
  - `api_reference`: the Python reference (`docs/PYTHON.md`), whole or the sections with a word.
  - `picture`: a PNG of the active document from a standard direction, drawn in software from
    the bodies' triangles (the thumbnail renderer), so that it is the same with and without a
    window; a drawing as its sheet.
- The server's instructions tell the assistant the units, the planes and how to check its work
  (inspect after each step, compare volumes and sizes with what it expected).
- Scripts run with the user's rights, as scripts from the Tools menu do. The server only answers
  on standard output; anything else printed there goes to standard error.

### 6.14 Assistant panel

View > Assistant opens a dock, closed by default. In Options > Assistant enter the server's
base address and model name. Local servers work too. Test asks for the model list. The optional
key is kept separately from settings. No request goes out until Test or Send. Before the first
conversation with a remote address, the panel explains what will be shared and asks permission.

The panel streams replies and uses the four tools of §6.13 in the window. Expand a step for its
arguments and result. Pictures stay in the window unless enabled for the model. Each Python call
is one undo step per changed document. Stop or Esc interrupts it. The default limit is 25 tool
calls per message. Send another message to continue.

The panel asks before file changes and program launches. Allow once, allow for this conversation
or deny. New conversation clears the history, Python names and permissions. These checks cover
the application's file commands and audited Python operations. Scripts retain the user's system
rights. Only connect to a server you trust.

---

## 7. UI specification

### 7.1 Main window layout

```
┌──────────────────────────────────────────────────────────────────────────────────────┐
│ [BL▾]  New Open Save Print │ Undo Redo │ Rebuild Options     Plate.blpart   [⌕ Search commands…] [?] │
├──────────────────────────────────────────────────────────────────────────────────────┤
│  Features │ Sketch │ Evaluate                                         ← Command Bar tabs│
│  [Extrude][Revolve][Sweep][Loft] │ [Extr Cut][Rev Cut][Sweep Cut][Loft Cut][Hole]      │
│  [Fillet▾][Pattern▾][Shell][Draft] │ [Ref Geometry▾][Combine][Move/Copy] │ [Equations] │
├────────────────┬───────────────────────────────────────────────────────────┬─────────┤
│ [🌲][📝][⚙]    │            ⤢ ⬚ ↶ ◧ ⧉ ◐ 👁 🎨 ⚙      ← View HUD          │ Resource│
│ ⌕ filter…      │                                                  ┌──┬──┐  │  Pane   │
│ Plate          │                                                  │✓ │✗ │  │ ─────── │
│  ▸ History     │                                                  └──┴──┘  │ Home    │
│  ◆ Material    │                                   Confirm Corner ↗        │ Files   │
│  ▭ Front Plane │                                                           │ View    │
│  ▭ Top Plane   │                    GRAPHICS AREA                          │ Palette │
│  ▭ Right Plane │                                                           │ Appear- │
│  ⊥ Origin      │                                                           │ ances   │
│  ▣ Extrude1    │                                                           │ Proper- │
│  ◜ Fillet1     │                                                           │ ties    │
│  ━━ rollback ━━│   ⟂ triad                                                 │         │
├────────────────┴───────────────────────────────────────────────────────────┴─────────┤
│ Ready                Extrude depth: 20 mm      Fully Defined   X 12.0  Y 4.5     mm ▾ │
└──────────────────────────────────────────────────────────────────────────────────────┘
```

Left panel tabs: **Feature Tree**, **Property Panel**, **Display/Properties**. When a command
opens the Property Panel it replaces the tree, and the tree flies out over the graphics area.
Panels can float and dock. Multiple documents open as tabs (or tiled windows).

### 7.2 Command Bar tabs per document type

| Document | Tab | Commands |
|---|---|---|
| Part | **Features** | Extrude · Revolve · Sweep · Loft │ Extrude Cut · Revolve Cut · Sweep Cut · Loft Cut · Hole Builder │ Fillet▾ (Fillet, Chamfer) · Pattern▾ (Linear, Circular, Mirror) · Shell · Draft │ Reference Geometry▾ (Plane, Axis, Point, Coordinate System) · Combine · Move/Copy Body │ Equations |
| Part | **Sketch** | Sketch (enter/exit) · Dimension │ Line▾ · Rectangle▾ · Slot▾ · Circle▾ · Arc▾ · Polygon · Point │ Fillet▾ · Offset · Project Edges · Trim▾ · Mirror · Transform▾ · Sketch Pattern▾ │ Add Relation · Show/Delete Relations · Construction · Sketch Doctor |
| Part | **Evaluate** | Measure · Mass Properties · Section View · Check Geometry · Rebuild Issues |
| Assembly | **Assembly** | Insert Components · Mate · Move Component · Rotate Component · Fix/Float · Hide/Show · Interference Detection · Make Drawing |
| Assembly | **Sketch / Evaluate** | As for parts (layout sketches, measure, mass properties of the assembly) |
| Drawing | **View Layout** | **Auto Drawing** ★ · Three Views · Model View · Projected View · Section View · Detail View · Update Views |
| Drawing | **Annotation** | Dimension · Model Dimensions · Auto Dimension · Note · Balloon · Auto Balloon · Centre Mark · Centreline · Hole Callout · BOM Table · Table |
| Drawing | **Sketch** | 2D sketch tools for sheet geometry |
| Drawing | **Sheet** | Sheet Properties · Edit Title Block · Add Sheet · Export PDF/DXF/SVG |

### 7.3 Property Panel specification

- **Header:** feature icon and name; buttons OK (✓, Enter), Cancel (✗, Esc), Preview toggle,
  Help, Pin (keep open for repeated use).
- **Message box:** one or two lines telling the user the next step.
- **Group boxes:** collapsible, with optional enable checkbox (e.g. *Direction 2*, *Draft*).
- **Selection boxes:** one active at a time (accent border + tint); picks from graphics area or
  tree; right-click → Delete / Clear Selections; auto-advance to the next box when filled;
  hovering an item highlights it in the model.
- **Inputs:** numeric spin boxes accept units and equations (`20mm`, `=Width/2`); mouse-wheel
  steps; values with a linked equation show an `Σ` marker. Enter in a box confirms what was typed
  and leaves the panel open (Enter again, with nothing new typed, is OK; Ctrl+Enter is OK at once);
  Esc in a box puts back the value it had.
- **Live handles:** a length that can be shown in the model has an arrow there (extrude depths, an
  offset plane's distance, the section view's offset); dragging it changes the value in round
  steps for the zoom, and the box shows it as it changes. The section view also shows its plane.
- **Keyboard:** Tab through controls, Space toggles checkboxes, arrow keys move between options.
- **Live preview** updates on every change (debounced ~100 ms; heavy features preview on a
  worker thread).
- **Implementation:** each feature declares its panel in a small schema (groups, fields, selection
  boxes, validation). A generic builder creates the Qt widgets, so plugins get native-looking
  panels for free.

### 7.4 Feature Tree specification

- Node types: document, History folder, Material, planes, origin, sketches, features, bodies
  folder, mates folder, components, sheets, views.
- Icons with state overlays: error (red ✕), warning (yellow !), suppressed (grey), under-defined
  sketch prefix `(-)`, over-defined `(+)`, as is common in CAD.
- **Rollback bar:** drag up/down; right-click → Roll to End / Roll to Previous.
- **Context menu:** Edit Feature · Edit Sketch · Suppress/Unsuppress · Hide/Show · Rename (F2) ·
  Delete (with dependency warning) · Parent/Child… · Rollback to here · Add to new folder.
- Drag to reorder (blocked when it would break dependencies, with a message why).
- Filter box at the top; selection in the graphics area auto-expands and scrolls to the node.

### 7.5 Home screen

Shown after the splash unless a file was opened from Explorer.

- **Home:** large buttons for New Part, New Assembly, New Drawing, Open; a grid of recent files with
  thumbnails (read from the file's embedded `thumb.png`, in the background).
- **Work with AI:** a fifth button opens a card below the others and closes it again. With a model chosen
  (Options > Assistant) it is a box to write in: what is written goes to the Assistant panel, which
  opens beside the model. Without one it offers the two ways there are: connecting an AI app that
  speaks MCP (6.13), or choosing a model on this PC or online.
- **Recent:** one click opens; right-click to pin, remove from the list or open the folder. Files that
  are gone are greyed.
- **Learn:** built-in interactive tutorials (first part, first assembly, first drawing), keyboard
  map, link to local documentation. A tutorial sits beside the model, one step at a time; a step ticks
  itself off once the document shows that it was done, whichever way. The ones done have a tick.
- First run only: choose **units** (mm / inch) and **drafting standard** (ISO / ANSI), theme.

### 7.6 Mouse and keyboard defaults (all rebindable)

| Action | Default |
|---|---|
| Rotate view | Middle-mouse drag (middle-click the model first to rotate about that point) |
| Pan | Ctrl + middle-mouse drag |
| Zoom | Mouse wheel (direction configurable), Shift + middle-mouse drag, Z / Shift+Z |
| Zoom to fit | F |
| Standard views | Ctrl+1 Front · Ctrl+2 Back · Ctrl+3 Left · Ctrl+4 Right · Ctrl+5 Top · Ctrl+6 Bottom · Ctrl+7 Isometric · Ctrl+8 Normal To |
| View orientation pop-up | Space |
| Rotate view in steps | Arrow keys (15°), Shift+Arrow (90°) |
| Quick Bar | S |
| Move Confirm Corner to pointer | D |
| Repeat last command | Enter |
| Rebuild everything | Ctrl+B |
| Command search | Ctrl+K |
| Rename in tree | F2 |
| Select with a rectangle | Left-drag: to the right what is inside, to the left also what it crosses |
| Context menu | Right-click |
| New / Open / Save / Undo / Redo | Ctrl+N / Ctrl+O / Ctrl+S / Ctrl+Z / Ctrl+Y |
| Next document | Ctrl+Tab |
| Sketch-mode single keys | L line, C circle, R rectangle, A arc, P point, D Dimension, X construction, T trim, O offset. Enter/Esc end the current chain or value box, never the sketch |

**Options > View** offers other mouse schemes for turning, moving and zooming (Phase 8): the middle
button moves and Shift + middle turns; the right button turns, the middle moves and Shift + right
zooms (a right click that does not move is still a right click); or Alt with the left, middle and right
buttons. Left clicks and drags always select, and Help > Keyboard and Mouse lists the scheme in use.


### 7.7 Options

Options are split into application settings and document settings:

- **Application settings** (per user, `%APPDATA%\BrokenLiquid\settings.json`): general, colours
  (incl. colour-blind palette), size of text and buttons, recent files, autosave, mouse and
  keyboard, theme, export quality, update check (off by default), "Reset" per page and for all.
- **Document settings** (stored inside each file): drafting standard, units and precision,
  dimension/annotation fonts and arrows, image quality (tessellation), material.

### 7.8 Visual identity and themes

- **Name treatment:** wordmark "Broken**Liquid**"; logo = a liquid droplet split by a clean
  crack line, the two halves slightly offset (fluid → engineered).
- **Palette (draft):** Ink Navy `#0E1A2B` · Liquid Cyan `#22C3E6` (accent) · Mercury
  `#C9D3DE` · Signal Orange `#FF7A3D` (warnings) · Steel `#5B6B7F` (secondary text).
- **Themes:** *Light* (default; light-grey chrome, white-to-pale-blue viewport gradient, the
  familiar CAD look) and *Dark* (charcoal chrome, graphite gradient). Implemented with QSS +
  icon tinting; all icons are SVG for crisp HiDPI.
- **Icons:** original two-tone SVG set (outline + accent fill) at 16/24/32 px.
- **Accessibility:** full keyboard reach, Qt accessibility names on all controls, UI scale
  setting, colour-blind palettes for sketch status and interference, respect Windows
  "reduce motion".

---

## 8. Splash screen and startup

### 8.1 Splash design

- **Window:** 760 × 440 logical px (DPI-scaled), frameless, rounded 12 px corners, soft drop
  shadow, centred on the screen where the app was launched.
- **Artwork:** a chrome/liquid-metal droplet frozen mid-splash, drawn with `QPainter`, so it is
  sharp at every scale and adds nothing to the download. The left half is smooth fluid; the right half breaks into crisp faceted shards with thin cyan edge lines:
  *broken liquid*, fluid ideas turning into engineered solids.
  Deep navy background with subtle vignette.
- **Text:** bottom-left wordmark **BrokenLiquid** with tagline *Parametric CAD · Free · Local*.
  Bottom-right: `v1.0.0 · build 1234`. Small status line above a 2 px accent progress bar
  ("Loading geometry kernel…", "Loading plugins…", "Restoring workspace…").
- **Community models:** each release's splash can show a model made in BrokenLiquid, with a
  "Model by …" credit.
- **Motion:** there at once, without fading in (starting up would make that stutter); a soft
  highlight sweeps across the droplet every ~2.5 s; progress bar eases between steps; 200 ms
  cross-fade into the main window. All motion disabled when Windows "reduce motion"/animations are off.
- **Rules:** never artificially delay startup; minimum on-screen time ~700 ms only to avoid a
  flash; `--nosplash` flag and an Options toggle; never shown in headless mode.

### 8.2 Implementation notes

- Frameless `QWidget` with `Qt::SplashScreen | Qt::FramelessWindowHint` and translucent
  background (for rounded corners and shadow); artwork and overlay painted with `QPainter`.
- **First paint under 400 ms:** the first frame has no text, because the first use of a font takes
  longer than all the rest (100 ms of 230). Loading every DLL takes 40 ms, so none is delay-loaded.
  Python is initialised lazily (first script or plugin use, or after the main window shows).
- The log says how long each part of a start took ("main window shown ...").

### 8.3 Startup sequence

1. Process start → **single-instance check** (`QLocalServer`); if BL is already running, pass the
   file path to it and exit.
2. Show splash (first paint).
3. Load settings, theme, fonts; init logging and crash handler.
4. Load the kernel; create a test OpenGL context (fallback prompt if it fails).
5. Register commands, load icons and templates.
6. Load plugins (isolated; failures reported after startup).
7. Check for autosave files → offer recovery.
8. Show the main window with the Home screen, or open the file passed on the command line.
9. Cross-fade out the splash.

---

## 9. File formats and data exchange

### 9.1 Native files

| Type | Extension |
|---|---|
| Part | `.blpart` |
| Assembly | `.blasm` |
| Drawing | `.bldraw` |
| Templates | `.blpart-t`, `.blasm-t`, `.bldraw-t` (same container, flagged as template) |

**Container:** a ZIP file (like `.docx`) that anyone can unzip and inspect. The layout as built
is in [ADR 0008](adr/0008-native-file-format.md):

```
manifest.json        format id, document type, schema version, app version, build, save time
model.json           feature tree, sketches, parameters, equations, properties, appearances
shapes/<id>.brep     OCCT binary B-rep of imported bodies (built geometry is rebuilt on open)
thumb.png            256 × 256 preview (Home screen, Explorer thumbnails)
```

A part can also be saved as plain text for version control: the same content as one JSON
document with sorted keys and no save time, so a change shows as the lines it changed (ADR 0008).

- **Schema versioning** from day one: each release has migration functions `vN → vN+1`. Old files
  always open; newer files show a clear "made with a newer version" message.
- **Assemblies** store component references as relative path + absolute fallback + file UUID; a
  UUID match finds moved files.
- **Drawings** reference models the same way, and cache projected views for fast opening.
- **Safe save:** write to a temp file, check, flush, then atomic replace; keep one `.bak`. Saving asks
  before it replaces a file that changed on the disk since it was opened, and refuses one that is
  open in another tab. Exports are written into a folder beside the target and moved over it only
  when they are complete.
- **Autosave** of parts, assemblies and drawings every N minutes (default 5) to
  `%LOCALAPPDATA%\BrokenLiquid\autosave\`. Each running window owns a locked session folder there. A
  folder left behind with no live owner means a crash, and the next start offers to recover (or
  discard) its documents. An open sketch is in them as it is so far. When Windows shuts down or the
  user signs out, everything is autosaved at once and Windows is told that there is unsaved work.

### 9.2 Exchange formats (v1)

| Format | Import | Export | Via |
|---|---|---|---|
| STEP AP214 / AP242 | ✓ (names, colours of bodies and faces, assembly structure) | ✓ (the same) | OCCT `STEPCAFControl` (XDE) |
| IGES | ✓ (surfaces sewn into solids; names, colours) | ✓ (trimmed surfaces, names, colours) | OCCT `IGESCAFControl`; the file's frame is checked first, as the reader writes out of bounds on damaged ones |
| OCCT BREP | ✓ (text and binary) | ✓ (text) | OCCT `BRepTools`, `BinTools` |
| STL | — | ✓ (quality settings) | OCCT `StlAPI` |
| OBJ | — | ✓ | OCCT `RWObj` |
| glTF 2.0 / GLB | — | ✓ | own GLB writer (OCCT's `RWGltf` needs RapidJSON) |
| PDF / SVG / PNG (drawings) | — | ✓ | Qt |
| DXF (drawings) | — | ✓ | own R2000 writer |

Native files of commercial CAD tools are **not** supported: the formats are proprietary. Users
exchange models with other tools through STEP (see FUTURE_FEATURES.md for options).

---

## 10. Windows packaging and shipping

### 10.1 Build

- **Toolchain:** MSVC x64 (Visual Studio 2022 or newer), C++20, CMake + Ninja, vcpkg manifest
  mode with a pinned baseline. If vcpkg's `opencascade` port lags OCCT 8, build OCCT from source
  as a pinned CMake external project.
- **Release flags:** `/O2 /GL` + `/LTCG` link-time optimisation; PGO later. Keep PDB symbol files
  for every release (needed to read crash dumps).
- **Code quality:** clang-format, clang-tidy, MSVC `/W4`, AddressSanitizer builds in CI.

### 10.2 Deployment layout

```
%LOCALAPPDATA%\Programs\BrokenLiquid\     (per-user, no admin, the default)
  or C:\Program Files\BrokenLiquid\       (per-machine option)
├─ BrokenLiquid.exe · blcli.exe
├─ Qt6*.dll + platforms/, styles/, imageformats/   (via windeployqt)
├─ TK*.dll (OCCT) · tbb*.dll · freetype.dll
├─ python314.dll · python/ (packed standard library; the brokenliquid module is in the programs)
├─ resources/ · templates/ · materials/
├─ addons/    (every add-on, packed: <id>-<version>.blpkg; ADR 0009)
└─ licenses/  (all third-party licence texts)

%APPDATA%\BrokenLiquid\        settings.json, keymap.json, plugins\, user materials
%LOCALAPPDATA%\BrokenLiquid\   cache\, autosave\, logs\, crashdumps\, addons\ (installed add-ons)
Documents\BrokenLiquid\        default save location, user templates
```

### 10.3 Installer

- **Inno Setup 6** script in `installer/`:
  - per-user install by default (no UAC prompt), per-machine optional;
  - Start-menu and optional desktop shortcut;
  - **file associations** for `.blpart`, `.blasm`, `.bldraw` with their own icons and ProgIDs;
  - optional "Open with BrokenLiquid" for `.step/.stp/.iges`;
  - optional software-OpenGL fallback component (after v1: it needs a separately built Mesa);
  - clean uninstall that leaves user files alone;
  - follows the Windows light/dark setting; its picture (`installer/wizard-*.png`) is drawn from
    the app icon by `scripts/wizard-images.ps1`.
- **Portable ZIP** build (settings stored next to the exe when a `portable.flag` file exists).
- **One download for everyone** (ADR 0009): the release's installer is always named
  `BrokenLiquid-Setup.exe`, so INSTALL.md (and the README, once there is a release) links to
  `releases/latest/download/BrokenLiquid-Setup.exe` and the link never changes. It carries every
  add-on packed under `addons/`; INSTALL.md is written for someone who has never used GitHub.
- **Explorer thumbnails:** `BrokenLiquidThumbnails.dll`, a small `IThumbnailProvider` COM DLL
  (`src/shell`) that reads `thumb.png` from the ZIP. It has nothing in it but Windows and the
  statically linked C++ runtime (no Qt, no zlib: it has its own ZIP reader and inflater), because
  it is loaded into Explorer and other programs' file dialogs, which do not look beside it for
  DLLs. Windows' isolated thumbnail process does not see classes registered for one user, so the
  installer marks it `DisableProcessIsolation` and registers it for the three native types. An
  update renames a copy Explorer still has loaded instead of failing on it; an uninstall moves it
  to the temporary folder, so the program folder goes. The portable ZIP carries it but registers
  nothing.
- **Later:** WiX MSI for enterprise deployment; MSIX/Store after checking LGPL compatibility.

### 10.4 Code signing

Unsigned installers trigger SmartScreen "Windows protected your PC" warnings. Options:

- **Azure Artifact Signing** (formerly Trusted Signing): Basic and Premium tiers with a monthly
  fee and a signature quota; billing starts when the account is created; eligibility rules apply.
  Check current pricing and eligibility before committing.
- **OV code-signing certificate** from a public CA (hardware token or cloud HSM).

Sign `BrokenLiquid.exe`, `blcli.exe`, all BL DLLs and the installer with SignTool + RFC 3161
timestamp. SmartScreen reputation builds up over downloads.

### 10.5 Updates, crashes, privacy

- **Update check:** off by default, opt-in on first run or in Options; Help > Check for Updates asks
  once. One HTTPS GET of a public JSON release feed a day; no identifiers sent. Shows release notes
  and a download link, and for an installed copy Install and Restart: it downloads the release's
  `BrokenLiquid-Setup.exe` from the release's own downloads, checks its size and the SHA-256 GitHub
  gives for it, closes the window the usual way (asking to save), and starts the installer silently
  with `/WAITPID` (it waits for the app to end) and `/RELAUNCH=1` (it starts the app again). A
  portable copy only gets the link. On Linux an AppImage updates itself the same way: the release's
  `BrokenLiquid-x86_64.AppImage` is downloaded beside it, checked, moved into its place, and started
  once the running one has ended; a folder unpacked from the `.tar.gz` only gets the link.
  `BL_RELEASE_FEED` points the check at another feed for tests; its installers are then the ones
  beside it.
- **Crash handling:** a crash of any kind (access violation, exception nobody caught, `abort()`, stack
  overflow, pure virtual call) writes a minidump to `%LOCALAPPDATA%\BrokenLiquid\crashdumps\`; the
  next launch puts the last log lines beside it and offers to open the folder. The latest ten are
  kept. No automatic upload. An exception that reaches the event loop is shown as a message and the
  program goes on. On Linux the report is text (`~/.local/share/BrokenLiquid/crashdumps/*.crash`: the
  signal and the stack, read with the symbols kept from packaging), and the crash still ends as one,
  with a core dump where the system keeps them.
- **Versioning:** SemVer (`1.2.3`); stable and beta channels.

### 10.6 CI/CD (GitHub Actions or similar)

- **`windows`** (by hand): restores the vcpkg binary cache, builds RelWithDebInfo, runs the tests.
- **`release`** (for a tag `v<version>`, or by hand without a release): builds the Windows and Linux
  x86-64 packages with the same scripts as on a PC, keeps the symbols, and puts the packages on a draft
  release with the notes of `docs/releases/<version>.md` and checksums. A person tries them and
  publishes the draft ([RELEASING.md](RELEASING.md)). Not there yet: signing, ARM64, macOS.

### 10.7 System requirements (target)

Windows 10 22H2 or Windows 11, x64; GPU with OpenGL 3.3+ (software fallback available);
8 GB RAM (16 GB recommended for large assemblies); 1.5 GB disk. Linux: x86-64 with glibc 2.39 or
newer (Ubuntu 24.04, Debian 13, Fedora 40), X11 or Wayland (through XWayland), OpenGL 3.3+.

### 10.8 Linux

Built and tested on Ubuntu 24.04 (under WSL on the development PC; `scripts/linux/`). The package is
one folder, as on Windows: the programs, their libraries in `lib/` (found through `$ORIGIN`), Qt's
plugins, Python. The libraries every desktop has come from the system: the C and C++ runtimes,
OpenGL, X11 and libxcb, fontconfig, freetype, zlib. `package.sh` checks that nothing else is missing
and runs the packaged programs with an empty environment. It is published as an AppImage (made from
that folder with `appimagetool`; the AppRun also runs `blcli` with `--cli`) and as a `.tar.gz`
whose `install.sh` adds the menu entry, the icon and the file types for the user.

---

## 11. Quality: testing and performance budgets

### 11.1 Tests

| Kind | What it covers |
|---|---|
| Unit | Sketch solver cases, equations, units parsing, naming-map rules, file migrations |
| **Model regression** | ~50 Python scripts that build benchmark parts/assemblies; compare volume, area, face/edge counts, centre of mass to golden values. Catches kernel upgrades and feature regressions |
| **Naming torture tests** | Build a model, change upstream dimensions/sketches, assert downstream fillets, mates and drawing dimensions still hit the right geometry |
| Drawing golden files | Auto Drawing output exported to SVG and diffed against approved baselines (with tolerance) |
| File round-trip | Save → load → save produces identical `model.json`; STEP export → import keeps volume |
| Fuzz | Malformed native files (parts, assemblies, drawings) and STEP files must fail cleanly, never crash; what opens must rebuild, export and save again |
| UI smoke | Qt Test: launch, create part, extrude, save, close; command registry consistency |
| UI robustness | `scripts/monkey.ps1` starts the app with `--monkey <seed>` (`src/ui/MainWindowMonkey.cpp`): copies of three benchmark parts, the bench vice and a drawing are open, then 600 random steps — enabled commands, clicks, drags, keys, OK and Cancel, tab switches, undo and redo — with dialogs answered at random. A crash, a hang (2 minutes without a step) or an error exit fails the seed, and the log names the last steps. Run before each phase end, on the AddressSanitizer build too (§11.4) |

### 11.2 Performance budgets (mid-range laptop, integrated GPU)

Each budget has a benchmark metric (§11.3) that checks it on every benchmark run.

| Metric | Budget | Benchmark metric |
|---|---|---|
| Splash first paint | < 400 ms | `app.startup.splash-first-paint` |
| Launch → Home screen usable | < 3 s | `app.startup.home-usable` |
| Regenerate a 50-feature part | < 1 s | `rebuild.50-features.full`, `rebuild.50-features.first-edit` |
| Feature preview update | < 150 ms typical | `app.preview.extrude-cut`, `app.preview.fillet-12-rims` |
| Viewport frame rate (500k triangles) | ≥ 60 fps | `app.viewport.fps-500k` |
| Open a 200-component assembly | < 10 s | `assembly.open.200`, `app.assembly.open-200` (until its first frame) |
| Auto Drawing for a typical part (4 views) | < 3 s | `drawing.auto.*`, one for each benchmark part (opening it included) |
| Idle memory (empty part) | < 400 MB | `app.memory.empty-part` (working set) |
| Memory left behind by a closed part | < 2 MB | `app.memory.per-closed-part` (private bytes) |

### 11.3 Benchmarks and regression tracking

Tests say whether something works; benchmarks say whether it got slower. The two run separately
because timing needs repeats, an optimised build and a quiet machine, and because a tight timing
limit inside a test fails on a slow machine for no real reason.

**What is measured**

- **`bl_bench`** (`bench/main.cpp`): named scenarios timed in-process. These are rebuilds (plate
  of 12 × 6 holes or pins, a fillet on 72 rims, the 50-feature part, a sheet with 1,024 holes),
  sketch solving and analysis (144 rectangles apart and joined, a clash), regions and Sketch
  Doctor on large sketches, saving and opening a 4,096-circle sketch, meshing for display, and
  open, rebuild, mesh and Auto Drawing for each of the 10 benchmark parts (`bench/parts`, saved by the
  benchmark-part tests with `BL_SAVE_BENCH_PARTS=<dir>`). Each scenario gets one warm-up run,
  then the median of 5 runs.
- **The app's `--bench` mode** (`src/ui/MainWindowBench.cpp`) covers what only the running app
  shows. It measures splash first paint and launch → Home usable (from process creation), and
  working set on the Home screen and with an empty part. It also measures the frame rate on a
  500k-triangle scene shaded with edges (median frame, GPU finished, fixed window size), and
  preview latency from a changed value to the frame that shows it (Extrude Cut, Fillet), and
  the memory each part leaves behind when it is opened, built, shown, saved, drawn and closed
  30 times (a leak shows there; the medians of the first and last rounds are compared, because
  private bytes wander by tens of MB from round to round). It runs 3 times and keeps the median.
- **The models are shared.** `bench/BenchModels` defines the models once. The runner, the app
  and the loose timing guards in `tests/test_performance.cpp` all use them. Those guards only
  catch hangs and quadratic blowups.

**How a run is judged** (`scripts/bench.ps1`)

- The results are merged into `build/bench/latest.json` and compared with the committed
  `bench/baseline.json`.
- **Regression:** a metric more than 20% worse than the baseline, and worse by more than a noise
  floor (2 ms, 15 MB or 3 fps, or the metric's own when it wanders more: 150 ms for the splash's
  first paint, a cold start that the disk cache and the virus scanner move between 100 and 400 ms).
- If the baseline comes from another CPU, the comparison is for information only.
- Every budget in §11.2 is checked on every run.
- Every run is appended to `build/bench/history.jsonl` (local, not committed). At each phase end
  the run is also saved as `bench/results/phase-N.json` (committed).
- The script exits with code 1 on a regression or a newly missed budget. A miss that the
  baseline already had is a known gap (§11.5) and is reported without failing.

**When to run what**

1. **While working:** build only. When chasing a failure, run just the failing test
   (`bl_tests --gtest_filter=…`). Do not run the benchmarks.
2. **Before every commit:** run `scripts/check.ps1`. It builds, and runs only the tests and the
   benchmarks that the uncommitted changes have to do with. `scripts/check-map.psd1` says which
   those are for each source file: a change to sheet metal runs the sheet metal tests, cases and
   scenarios and the ten benchmark parts; a change to a dialog or to a document runs none.
   A changed test, case or scenario runs itself, and a file the map does not know, a dependency
   or a build setting runs everything. `-List` only says what would run, `-Since <commit>` takes in what was
   committed since, and `-NoBench` leaves the benchmarks out.
3. **Before a branch is merged into `main`**, and for a release: `scripts/check.ps1 -All`, on the
   commit to be merged. It runs every test and every benchmark, the acceptance models and the app's
   own benchmarks among them. What the choice of point 2 missed shows here, so nothing reaches
   `main` without it. A test that only fails here also gets its line in the map.
4. **A regression** is either fixed before the commit or accepted on purpose. To accept it, run
   `bench.ps1 -UpdateBaseline` in the same commit and give the reason in the commit message.
   The baseline never moves silently.
5. **Each phase end:** run `bench.ps1 -Snapshot phase-N` for the long-term record.
6. **A new baseline** comes in its own commit when the machine or the toolchain changes (OCCT,
   Qt or compiler upgrade), so code changes and environment changes are never mixed.
7. **Keep it current:**
   - A new source file or test suite that no area of `scripts/check-map.psd1` covers gets a line there.
     The script stops when the map names something that is gone.
   - Anything new that can be slow gets a scenario in `bench/main.cpp`, with its model in
     `bench/BenchModels`, and a loose guard in `tests/test_performance.cpp`.
   - Each new budget gets a metric when its phase lands.
   - New benchmark parts and assemblies join `bench/parts`.

### 11.4 Memory-safety checks

The C++ code relies on RAII, OCCT handles, the fuzz tests (malformed native and STEP files) and
review. On top of these, an **AddressSanitizer build** (MSVC `/fsanitize=address`, the `asan`
preset next to `dev`, option `BL_ASAN`) instruments every target of the project; the dependencies
stay as they are. `scripts/asan.ps1` builds it, runs the full test suite, fuzz tests included,
then starts the app for a set of demos and once in `--bench` mode (portable mode, in
`build/<preset>/asan-runs`). `scripts/monkey.ps1 -Build build/asan-local` then runs the UI
robustness seeds (§11.1) on it and fails a seed whose output has a sanitizer report. It catches use-after-free, heap, stack and global buffer overruns and
double frees that a normal build hides; MSVC's sanitizer has no leak checker. It is run at each
phase end, and after changes to file reading, naming or anything that manages memory by hand. It
needs the *C++ AddressSanitizer* component of the Visual Studio build tools.

The compiler's **code analysis** (`/analyze`) runs over the app's own sources with
`scripts/analyze.ps1`, from the compile database of the developer build; it reports null
dereferences, uninitialised reads, overruns of fixed buffers and misuse of library calls that a
normal build does not warn about. Its first run (Phase 6) found six warnings, none a bug; the
script lists them, so a new one stands out. Run it at each phase end.

### 11.5 Known gaps

Tracked here until closed.

| Gap | Plan |
|---|---|
| All numbers come from the development desktop (8th-gen desktop CPU, discrete GPU); the budgets are for a mid-range laptop with integrated GPU | Before v1 (Phase 6): run `bench.ps1` on such a laptop, keep it as `bench/results/reference-laptop.json`, fix what misses |
| Components of one part share its geometry and triangulation, but each uploads its own copy to the graphics card | Instanced display when large assemblies of detailed parts need it: a benchmark of 200 components of a detailed part first, to see what it saves |
| A STEP assembly's sub-assemblies are flattened on import and on export | With assemblies edited in place (after v1), or earlier if it is asked for |
| Rebuilds and previews run on the window's own thread (§6.3 plans worker threads with cancel): a slow modelling operation freezes the window until it ends. Meanwhile a modelling operation running longer than a second shows the busy pointer and a note in the title bar (nothing of the window may be painted in the middle of it: repainting the status bar painted the 3D view too, which crashed) and stops when Esc is held (`src/ui/LongOperations.cpp`); Shell, whose offsets of free-form bodies took up to nine minutes to fail (a lofted handle), stops each try after 8 s | Rebuild on a worker thread with progress and Cancel |

The benchmark setup (§11.3) closed three earlier gaps:

- The timing tests could only catch a hang (30 s limit), not a 2× slowdown.
- No history of results was kept.
- Startup, frame rate, idle memory and preview latency were not measured.

Closed since:

- Sketch analysis on large joined sketches took about 1.0 s for 144 joined rectangles
  (`sketch.analyse.144-joined`), on every sketch edit. Blocks of 256 values or more are now
  analysed with sparse QR factorisations (rank and free values from one, redundant constraints
  from a second only when there are more equations than the rank): about 2 ms.
- The Fillet preview on a large body took about 200 ms for 12 rims on the plate of 72 holes
  (`app.preview.fillet-12-rims`), over the 150 ms budget. Most of it was the validity check of
  the whole body after each feature (now checking sub-shapes in parallel) and the triangulation
  of the fillet faces for display (now meshed in parallel): about 75 ms.
- Dragging in a 200-component assembly took 57 ms a step, nearly all of it looking up again the
  faces its 497 mates refer to. They are kept now until the reference or its part changes: 3 ms
  (`assembly.drag.200`), 6 ms for a whole frame on screen (`app.assembly.drag-200`).
- There was no AddressSanitizer build. The `asan` preset and `scripts/asan.ps1` (§11.4) now
  exist; the first run was clean: every test (230) and ten app runs (nine demos and `--bench`),
  no reports. The timing guards in the tests allow 4× the time in that build.
- A pattern whose copies all overlap one another (a body turned about an axis through it) got
  slow fast in the one union of the copies: 30 copies took about 1.5 s, 60 about 13 s, 90 over
  a minute. Copies that overlap one another far more than rows of neighbours do are now joined
  in pairs, then the pairs in pairs (`kernel::fuseInPairs`): 1.3 s for 60 copies, 2 s for 90.
  Its joins count as one operation for Esc, which stops operations that have run a second.
  The modelling library's parallel mode was tried first: it halved those times but made
  ordinary parts 5–15% slower, so it stays off.

### 11.6 Release rules

What users of young CAD tools complain about most is rarely a missing feature: it is a file that no
longer rebuilds after an update, a reference that is silently lost, a crash at startup on their
graphics card, an update that goes wrong, and modelling that gets slower from one version to the
next. These rules hold for every release from Phase 8 on, and `scripts/check.ps1` checks the ones a
script can check.

1. **Old files keep working.** Every release opens every part, assembly and drawing saved by any
   earlier release and rebuilds it to the same result. A corpus of files saved by each release
   (the benchmark parts and assemblies at least) is rebuilt by the check and compared: volume, face
   and edge counts, mate results, drawing views. A file saved by a newer release is refused with
   the version it needs, and is never changed.
2. **No silent loss of a reference.** A rebuild that cannot find a face, edge or sketch entity
   again marks the feature, says which reference is gone and keeps the feature's last good result
   until the user repairs or accepts it (§6.5).
3. **Releases are few and stable.** A release comes with notes on what changed, and the file
   format changes only when it must (noted in the release notes). Builds between releases are a
   separate, opt-in channel.
4. **Startup survives the graphics driver.** If the app crashed while setting up graphics, the next
   start uses software OpenGL once, says so, and tries the graphics card again the time after. A
   lost graphics device is recovered without closing the window; if that fails, unsaved work goes
   to crash recovery first.
5. **Updates are safe.** The updater never restarts the computer, keeps the previous version until
   the new one has started, and explains a failed install in plain words with what to do.
6. **No slowdowns.** No release is more than 20% slower than the one before on any benchmark
   (§11.3) without a reason written in its notes. Large sketches (a thousand circles) and patterns
   of fillets are in the benchmark set.
7. **Crash reports are useful and private.** A report carries the stack, the last command and the
   version, stays on the computer, and is sent only by the user (Report a Problem, §12.1).
8. **Nothing blocks a file.** No size limit on parts beyond the computer's memory; a lock left by a
   crashed session never stops the file from opening.

---

## 12. Roadmap

Effort ranges assume **one experienced full-time C++ developer**. Two or three developers can run
phases 2–5 partly in parallel once Phase 1 is done.

| Phase | Version | Duration | Deliverables | Exit criteria |
|---|---|---|---|---|
| **0. Foundations & spikes** | 0.0 | 3–5 wks | Repo, CMake/vcpkg, CI, logging, settings; OCCT viewer in a Qt window; splash + main-window skeleton. **Spikes:** persistent naming prototype vs OCAF; HLR projection of a box-with-holes to SVG with 2D↔3D edge mapping; two-part mate solver prototype (the sketch solver spike moved to Phase 2, ADR 0007) | A STEP file opens, rotates, pans and zooms in a BL window. Spike ADRs written |
| **1. App shell** | 0.1 "Viewer" | 4–6 wks | Command registry, Command Bar, Feature Tree pane, Property Panel framework, Resource Pane, View HUD, status bar, Home screen, themes, command search, undo/redo framework, Options dialogs, document tabs, STEP import as dumb solid, measure | A user can import, view, measure and section a STEP model with the full BL layout |
| **2. Sketcher** | 0.2 "Sketch" | 6–8 wks | Entities, inference/snaps, relations, dimensions, solver + status colours, trim/extend/offset/mirror/project edges, region finder, sketch on planes/faces, Sketch Doctor basics | A typical bracket profile can be drawn and fully defined quickly with keyboard + mouse |
| **3. Part modelling** | 0.3 "Part" | 8–12 wks | Part document, regeneration, all v1 features, reference geometry, persistent naming, rollback, edit/suppress/reorder, equations, materials, mass properties, appearances, native save/load with migrations, STEP/STL/OBJ/glTF export, autosave | All 10 benchmark parts modelled; upstream edits pass naming torture tests |
| **4. Assemblies** | 0.4 "Assembly" | 6–8 wks | Assembly document (through a document-type registry, ADR 0009), components, instancing, mate solver, drag within DOF, mate errors, interference detection, BOM data, STEP assembly import/export | All 3 benchmark assemblies fully mated and moving correctly |
| **5. Drawings** | 0.5 "Drawing" | 8–12 wks | Sheets, templates, title blocks, all v1 views, HLR engine, annotations, model dimensions, Auto Dimension, hole callouts, BOM + auto balloons, **Auto Drawing**, PDF/DXF/SVG export, associative updates | Auto Drawing meets the 80% target on benchmarks; exported PDFs print correctly at scale |
| **6. Polish & ship** | 1.0 | 4–6 wks | Final splash art and icon set, Python console + docs, Learn tutorials, installer, signing, file associations, (thumbnails), update check, crash dumps, performance pass, bug-fix | Performance budgets met; zero known data-loss bugs; installer passes a clean-machine install test (signed once a certificate is chosen, §10.4) |
| **7. Reach** | 1.0 | 6–9 wks | MCP server (`blcli mcp`, §6.13): AI assistants that speak the Model Context Protocol inspect, model, measure, render and export, live in the open window or headless; Help > Connect an AI Assistant gives the settings. In-app update: the installer from the latest release is downloaded, checked against its SHA-256 and installed, and the app starts again. 3D printing: 3MF export; STL, OBJ and 3MF import as bodies. DXF import into sketches and drawings. Linux build (AppImage), built and tested under WSL; macOS later, on a Mac | An assistant models a benchmark part through the MCP server; an update installs itself from a test release feed; exported 3MF files read back the same; the Linux build passes the tests |
| **8. Breadth** | 1.0 | 40–60 wks | What §12.1 lists: sketch splines, text and patterns; threads, primitives and the other part features; configurations; direct face editing; mesh to solid; sheet metal; surfaces; plastic parts and weldments; analysis displays; rendering; exploded views, mechanical mates and motion; standard parts; 3D mouse, assistant panel, more packages and a browser viewer. The release rules of §11.6 apply from here on | Every item has its tests and benchmark scenarios; the acceptance set gains the Phase 8 parts below, each built through the window, Python and MCP; no benchmark is more than 20% slower than at the end of Phase 7 |

**Total:** roughly **85–125 weeks** for one developer (Phases 0–7: 45–66, Phase 8: 40–60). There
is no public beta: the initial scope, Phase 8 included, is finished first. It is: what is left
before the first release is in [PRE_RELEASE.md](PRE_RELEASE.md).

**Every phase** adds benchmark scenarios for what it built and ends with a benchmark snapshot
(§11.3). Phase 6's "performance budgets met" is checked on the reference laptop (§11.5).

**Benchmark set (acceptance models)**

- *Parts:* L-bracket with holes and fillets · flanged shaft (revolve, chamfers) · shelled
  enclosure with draft and bosses · mounting plate with linear pattern of slots · flange with
  circular hole pattern · lofted handle · swept tube/rail · mirrored symmetrical bracket · part
  with counterbore/countersink holes · imported STEP part with added features.
- *Assemblies:* bench vice (~10 parts) · shaft + bearings + pulleys (concentric/distance) ·
  hinge (angle mate, moving).
- *Phase 8 parts:* threaded bolt and nut (external and internal, with a 3D-printing clearance) ·
  sheet-metal bracket with flanges, hem and a flat pattern DXF · surfaced bottle (lofted surface,
  thickened) · enclosure with lip, snap fits and bosses · weldment frame with a cut list · part
  in three configurations from a table · mesh (STL) turned into a solid and then filleted ·
  plate of 1,024 holes drawn in one sketch, changed and rebuilt (in under a second).
- *Phase 8 assemblies:* gear train (gear mates, driven by a motion study) · bench vice exploded,
  with explode lines in its drawing · bolted joint from the standard parts library.

### 12.1 Phase 8: Breadth

Phase 8 widens v1 to the range of tools people now expect of a free CAD application, so that
the first release can replace one for most hobby and small-shop work. Sizes are for one developer:
S is days to 2 weeks, M 2 to 6 weeks, L 1 to 3 months. Items marked *(moved)* came from
FUTURE_FEATURES.md. The order inside each group is the order of work.

**Sketching**

| Item | Size | Notes |
|---|---|---|
| Splines: through points and by control points, with tangent handles *(moved)* | M | Fit and control-point forms, degree 3 and 5; curvature combs while editing; the solver treats control points as points |
| Ellipse, partial ellipse, conic *(moved)* | S | |
| Sketch text from installed fonts, as profiles *(moved)* | M | Font, size, bold/italic, along a line or an arc; extrudes, cuts and embosses |
| Linear and circular patterns of sketch entities | S | With their relations, so a dimension changes every copy |
| Add Relations to a whole sketch at once, curvature-continuous (G2) relation | S | |
| Helix and spiral, curves projected onto faces, intersection curves *(moved)* | M | Paths for sweeps, threads and springs |
| SVG into sketches; a sketch out as DXF or SVG | S | DXF in is Phase 7 |

**Part modelling**

| Item | Size | Notes |
|---|---|---|
| Modelled threads *(moved)* | M | ISO metric, UN and pipe threads, internal and external, on a hole or a shaft; a clearance for 3D printing; the cosmetic thread stays for drawings |
| Primitives: box, cylinder, sphere, cone, torus, coil spring, pipe along a path | S | Each a feature with its own Property Panel; quickest way to block out a part, for people and for scripts |
| Rib, web, dome *(moved)* | S | |
| Emboss, engrave and wrap a sketch or text onto a face *(moved)* | M | |
| Thin extrude and revolve *(moved)* | S | |
| Variable-radius fillets, face fillets, setback corners *(moved)* | M | |
| Pattern along a curve, fill pattern | S | |
| Split body, split face, scale body *(moved)* | S | |
| Direct face editing: push/pull, offset, move, replace and delete faces, also on imported bodies *(moved)* | L | Recorded as features, so they rebuild |
| Configurations: sets of values and suppression states per part, from a table *(moved)* | L | Each configuration can be inserted in an assembly and shown in a drawing |
| Closed meshes (STL, OBJ, 3MF) to solids | M | Flat, cylindrical and other analytic faces recognised; other areas kept as flat facets |
| Plate joints for laser cutting (finger joints, tab and slot) and dogbone reliefs for CNC | S | |

**Sheet metal** *(moved)*: base, edge and mitre flanges with corner options (butt, overlap),
tabs, hems, jogs and sketched bends; converting a solid; fold and unfold; flat pattern with DXF
export and a bend table; rules per material (thickness, bend radius, K-factor); flat-pattern views
in drawings. **L**

**Surfaces** *(moved)*: extruded, revolved, swept and lofted surfaces; boundary and N-sided patch
surfaces; offset and ruled surfaces; knit, trim, untrim, extend and thicken; replace face. **L**

**Plastic parts and weldments** *(moved)*: lip and groove, snap-fit hooks, mounting bosses with
ribs; structural members along sketch lines from a profile library, trims and end caps, gussets,
and a cut list for drawings. **L**

**Analysis displays** *(moved)*: zebra stripes, curvature map and combs, draft analysis, minimum
distance between bodies, deviation between two bodies, saved section views. **M**

**Rendering** *(moved)*: physically based appearances (metal, roughness, glass) and environment
lighting in the viewport; a render mode with path tracing, lights and cameras, and image export.
**L**

**Assemblies**

| Item | Size | Notes |
|---|---|---|
| Exploded views with explode lines *(moved)* | M | Also in drawings, with the BOM |
| Mechanical mates (gear, rack and pinion, screw, cam, hinge, slot) and limit mates *(moved)* | M | |
| Motion studies: drive a mate over time, parts stop at contacts, record and play back *(moved)* | L | |
| Component patterns and mirrored components *(moved)* | S | |
| Editing a part in the context of its assembly *(moved)* | L | References to other parts are listed and can be broken or frozen |
| Standard parts: ISO and ANSI screws, nuts, washers, pins and bearings, sized on insert *(moved)* | M | Generated parts, not files to download |
| Export for robot simulators (URDF) | S | Links from components, joints from mates |

**3D printing and manufacturing**: Send to Slicer (finds installed slicers and opens the 3MF in
one) *(moved)*; point clouds inserted, aligned and compared with a part; board outlines and holes
from PCB (Gerber) files as sketches. **M**

**Platform and reach**

| Item | Size | Notes |
|---|---|---|
| 3D mouse (6-DOF device) support | M | |
| Navigation presets: the mouse and key schemes people bring from other CAD tools | S | The §7.6 defaults stay the default |
| Assistant panel in the window (§6.14) | M | Uses the tools of §6.13 with a model the user chooses, including local models. Asks before file changes and program launches. |
| Report a Problem | S | A prefilled issue draft (version, log, the last command, an optional screenshot) that the user reads and sends; nothing is sent by itself |
| Plugins run only after the user approves their exact contents, and again after they change | S | A hash of the plugin's files, shown with what it asks to do |
| `blcli run --param name=value`; a plain-text form of part files for version-control diffs | S | |
| ARM64 builds for Windows and Linux; .deb, .rpm and Flatpak packages; winget *(moved)* | M | |
| Browser viewer: open, look at, measure and section a shared part or assembly *(moved)* | L | WebAssembly; read-only in v1 |

---

## 13. Risks and mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| Topological naming breaks references | Models silently wrong, and nobody trusts the tool again | Design in Phase 0 (§6.5); torture tests in CI; never silent repair; encourage plane-based sketches |
| OCCT boolean/fillet failures on edge cases | Features fail to build | Fuzzy booleans, healing, tolerance policy, clear errors, fall back to previous result; report minimal repro cases upstream |
| Auto-dimension quality | Drawings need manual clean-up | Scope as "good first draft"; benchmark-driven heuristics; easy manual editing; iterate after v1 |
| 2D↔3D edge mapping from HLR is harder than expected | Drawing dimensions not associative | Phase 0 spike; fallback: re-match projected edges to 3D edges geometrically |
| Scope creep toward a full commercial CAD suite | v1 never ships | FUTURE_FEATURES.md parking lot; feature freeze at Phase 6 start; ADR needed to add scope |
| Large assembly performance | Slow, unusable at scale | Instancing, background loading, cached shapes; lightweight mode later (FUTURE_FEATURES.md) |
| LGPL compliance mistakes | Legal exposure | Dynamic linking, licence texts shipped, third-party licence dialog, checklist in release process |
| Brand and naming confusion | Legal risk | Distinct name, terminology (§3.4), icons and artwork; get advice before public launch |
| GPU/OpenGL driver problems | Crashes or blank viewport | GL capability check at startup, software fallback, driver blacklist notes |
| Single-developer bus factor | Stalls | ADRs, this plan, tests as documentation, clean module boundaries |

---

## 14. Open decisions

| # | Decision | Recommendation |
|---|---|---|
| 1 | BrokenLiquid's own licence (open source? which licence?) | **Decided 2026-11-26: MIT** (`LICENSE`). Compatible with dynamically linked LGPL Qt/OCCT |
| 2 | Default drafting standard and units | ISO + millimetres, chosen again on first run |
| 3 | File extensions | `.blpart` / `.blasm` / `.bldraw` (check for clashes with common apps) |
| 4 | Assembly solver: own vs OndselSolver | Own (Eigen), confirmed by the Phase 0 spike |
| 5 | Installer technology | Inno Setup for v1 |
| 6 | Code-signing route and budget | Azure Artifact Signing if eligible, else OV certificate |
| 7 | Distribution channel | Own website / GitHub Releases for v1 |
| 8 | Circuit boards: our own design tools, or exchange with other programs? | **Decided 2026-12-22: our own, built from the ground up**, after 1.0. The plan is [ELECTRICAL.md](ELECTRICAL.md). It adds the file types `.blpcb` and `.blelec` (check for clashes, as in 3) |

---

## 15. Sources

**Technology**
- [OCCT 8.0.0 release announcement](https://dev.opencascade.org/content/open-cascade-technology-800-release)
- [OCCT 8.0.1 release discussion](https://github.com/Open-Cascade-SAS/OCCT/discussions/1415)
- [Open Cascade Technology (Wikipedia)](https://en.wikipedia.org/wiki/Open_Cascade_Technology)
- [OCCT HLRBRep_PolyAlgo reference](https://dev.opencascade.org/doc/refman/html/class_h_l_r_b_rep___poly_algo.html)
- [OCCT HLRBRep reference (7.9)](https://dev.opencascade.org/doc/occt-7.9.0/refman/html/class_h_l_r_b_rep.html)
- [planegcs (PlaneGCS WebAssembly port, LGPL)](https://github.com/Salusoft89/planegcs)
- [Qt: obligations of the GPL and LGPL](https://www.qt.io/licensing/open-source-lgpl-obligations)
- [Qt 6.10 released](https://www.qt.io/blog/qt-6.10-released)
- [SARibbon (MIT)](https://github.com/czyt1988/SARibbon)
- [Azure Artifact Signing pricing](https://azure.microsoft.com/pricing/details/artifact-signing/)
