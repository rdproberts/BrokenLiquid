# BrokenLiquid: features for after v1

*Draft, November 2026. See also [PLAN.md](PLAN.md) for v1 and [LONG_TERM.md](LONG_TERM.md) for
the bigger ideas after v2 (simulation, electrical, piping, 2D drafting, CAM and more).*

Nothing in this file is in v1, except the rows whose tier reads **v1**: those moved into the first
release with Phase 8 (PLAN.md §12.1, ADR 0011), some only in part, as §12.1 says. The rest is here
so good ideas have somewhere to go instead of creeping into the first release. The v1 design
(command registry, face naming, document model, Python API) was chosen so each of these can be
added later without rewriting what's there.

## How to read this file

- **Tier A (v1.x):** small or medium jobs that build directly on v1.
- **Tier B (v2):** new modelling areas or big subsystems.
- **Tier C (v3 or later):** large pieces of work, close to separate products.
- **Tier D (research):** worth looking into, no promises.
- **Size**, for one developer: S is days to 2 weeks, M is 2 to 6 weeks, L is 1 to 3 months, XL is
  more than 3 months.
- **Moving an item into a release:** write an ADR in `docs/adr/`, add it to the roadmap in
  PLAN.md and list what it depends on.
- Licences listed here are a starting point and need checking. GPL tools should run as separate
  programs so they don't affect BrokenLiquid's own licence.

---

## 1. User interface and workflow

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Gesture Wheel (right-drag radial menu) | A | S | Radial mouse-gesture menu; 4/8 slots per document type; reads from the command registry |
| Selection breadcrumbs | A | S | Shows the hierarchy of the current selection (face → feature → body → component) |
| Live Handles (drag handles on features) | A | M | Drag arrows to change extrude depth, fillet radius, plane offset; rulers with snapping |
| Multiple viewports (1/2/4) | A | M | Each with its own orientation and display style |
| Toolbar and Command Bar customisation | A | M | Drag commands between tabs; save/load UI profiles |
| Macro recorder | A | M | Record UI actions as Python code via the command registry |
| Parts library pane | A | M | Drag and drop reusable parts, features and sketches from folders |
| Tags, comments and markups in the tree | B | M | Notes on features; markups exported as images/PDF |
| Display overview panel | B | S | Overview of visibility, colour, transparency per item |
| Touch and pen support | C | M | Multi-touch navigation; pen sketching |
| Localisation (translations) | B | M | Qt Linguist; community translations; metric/imperial defaults per locale |
| Screen-reader-friendly tree and panels | B | M | Deeper accessibility pass beyond v1 basics |
| Video capture of the viewport | B | S | Record MP4 of model rotation or motion studies |

## 2. Sketching

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Splines (B-spline/NURBS) with handles | **v1** | M | Strong v1.1 candidate; needs new solver equations (ADR 0007) |
| Ellipse, partial ellipse, parabola, conic | **v1** | S | |
| Sketch text (fonts → profiles) | **v1** | M | OCCT `Font_BRepTextBuilder`; single-line fonts for engraving |
| Sketch blocks | B | M | Reusable grouped sketch geometry, for layout and mechanism sketches |
| Sketch pictures (trace over an image) | A | S | Image plane with scale/rotate calibration |
| 3D sketch | B | L | Lines/splines in space; needed for sweeps and weldment frames |
| Curves: helix/spiral, projected, composite, curve through points | **v1** | M | Helix needed for springs and modelled threads |
| Equation-driven curves | B | S | `y = f(x)` and parametric curves |
| Sketch Doctor (full) | A | M | Suggests which relations/dimensions to remove for over-defined sketches |

## 3. Part modelling

| Feature | Tier | Size | Notes |
|---|---|---|---|
| **Variants (configurations)** | **v1** | L | Multiple dimension/suppression sets per part; table-driven (spreadsheet/CSV design table). High value for families of parts |
| Variable-radius and face fillets, setback corners | **v1** | M | OCCT supports variable radius |
| Rib, dome, wrap, indent, flex, deform | **v1** | M each | Rib first (common in plastics) |
| Modelled threads | **v1** | M | Helical sweep cut; cosmetic threads stay the default for speed |
| Full Hole Builder | A | M | More standards (DIN/JIS), slots, tapered pipe threads, hole series across bodies |
| Feature patterns: curve-driven and fill pattern | **v1** | S | |
| Feature patterns: table-driven and sketch-driven | A | M | |
| Thin features (thin extrude/revolve) | **v1** | S | |
| Split, intersect, delete/keep body, save bodies to parts | **v1** | M | Multibody workflows |
| Library features | B | M | Save a feature set with references; drop onto new parts |
| Direct editing (move/delete/offset faces on imported geometry) | **v1** | L | OCCT `BRepOffsetAPI`/defeaturing; essential for STEP-heavy users |
| Defeature / simplify | B | M | OCCT `BRepAlgoAPI_Defeaturing` |
| Mold tools (parting line, core/cavity, draft analysis) | C | L | |
| Draft, thickness, curvature and zebra-stripe analysis | **v1** | M | Evaluate-tab visual checks |

## 4. Surfacing

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Extruded / revolved / swept / lofted surfaces | **v1** | M | Same machinery as solid features, open shells |
| Boundary surface, filled surface (N-sided patch) | **v1** | L | OCCT `BRepFill_Filling` |
| Offset, ruled, planar surfaces | **v1** | M | |
| Knit, trim, untrim, extend, thicken, replace face | **v1** | L | Turns surface models into solids |

## 5. Sheet metal

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Base flange, edge flange, mitre flange, tab, hem, jog, sketched bend | **v1** | L | Bend allowance via K-factor / bend tables |
| Convert solid to sheet metal; insert bends | **v1** | L | |
| Flat pattern + DXF export for laser/waterjet | **v1** | M | Very high value for makers; bend lines and notes on the DXF |
| Forming tools (louvres, dimples, ribs) | C | M | |
| Sheet-metal drawing views with bend tables | **v1** | M | |

## 6. Weldments and structures

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Structural members from a profile library along 3D sketch lines | **v1** | L | ISO/EN/ANSI profiles (box, angle, channel, I-beam, pipe) |
| Trim/extend, end caps, gussets, corner treatments | **v1** | M | |
| Cut list with lengths and angles; cut-list table in drawings | **v1** | M | |
| Weld beads and weld symbols | C | M | |

## 7. Assemblies

| Feature | Tier | Size | Notes |
|---|---|---|---|
| **Exploded views** with explode lines | **v1** | M | First thing after v1, since assembly drawings and instructions need it |
| Advanced mates: width, symmetric, limit (distance/angle), path, linear coupler, profile centre | **v1** | M | Same solver, new residual equations |
| Mechanical mates: gear, rack & pinion, screw, cam, hinge, slot, universal joint | **v1** | M | Coupling equations between DOFs |
| Drag-to-mate (hold a key and drop one part onto another) | A | S | Infer the mate type from the picked geometry |
| Component patterns (linear, circular, pattern-driven) and mirror components | **v1** | M | |
| Edit part in context (top-down design) with external references | **v1** | L | Reference management and "lock references" are the hard parts |
| Layout sketches driving parts (skeleton modelling) | B | M | |
| Collision detection while dragging; physical dynamics | B | M | Uses interference engine incrementally |
| Lightweight / large-assembly mode | B | L | Load display meshes only; resolve on demand; LOD |
| Simplified representations (envelope/defeatured exports) | C | M | Share models without exposing detail |
| Assembly features (cuts/holes across components) | B | M | |
| Pack & Bundle (collect all referenced files into a folder/zip) | A | S | Copy with path rewrite and optional rename |
| Replace component, find references, reload | A | S | |
| Standard Parts Library (parametric ISO/ANSI fasteners, washers, nuts, bearings, pins) | **v1** | L | Generated on demand from tables; drag onto holes to auto-mate and auto-size |

## 8. Drawings and documentation

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Auxiliary, broken, broken-out, crop, half-section, aligned-section views | A | M each | |
| GD&T: feature control frames, datums, datum targets (ISO 1101 / ASME Y14.5) | A–B | M | |
| Surface-finish, weld and edge symbols | A | S | |
| Revision tables and revision clouds | A | S | |
| Hole tables, general tolerance tables | A | S | |
| Exploded-view drawings with BOM | A | S | After exploded views |
| Drawing layers, line styles editor | A | S | |
| Better auto-dimension placement (optimisation-based) | B | L | Learn from user corrections on benchmark drawings |
| DWG import/export | B | M | Options: ODA Drawings SDK (commercial membership) or LibreDWG (GPL, separate process only) |
| Multi-sheet PDF sets and batch printing | A | S | Through `blcli` |
| Model-based definition (3D annotations, STEP AP242 PMI export) | C | L | OCCT XDE supports PMI data |
| Auto-tolerancing assistant | C | L | |
| Tolerance stack-up analysis | C | L | |
| Assembly instruction documents (step-by-step exploded images) | C | M | |

## 9. Analysis and simulation

Simulation ships as an **add-on** (ADR 0009): packed in the same installer, installed from
Tools > Add-ons when wanted, and costing nothing to people who never use it.

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Linear static stress (guided, single part) | B | L | Mesh with **Netgen** (LGPL) or **Gmsh** (GPL, external process); solve with **CalculiX** (GPL, external process) or **Elmer** (ElmerSolver LGPL); results plotted on the model |
| Modal (natural frequency) analysis | B | M | Same pipeline |
| Thermal steady-state | C | M | |
| Motion study (kinematics) | **v1** | L | Drive mates with motors over time using the assembly solver; plots; animation export |
| Rigid-body dynamics (contacts, gravity, springs) | C | XL | Candidate engine: Project Chrono (BSD-3) |
| Topology optimisation / generative design | D | XL | Voxel or level-set methods; OpenVDB (MPL-2.0) for volumes |
| CFD hand-off | D | L | Export clean geometry + setup to OpenFOAM (GPL, external) |
| Design checks (DFM: min wall, draft, hole depth/diameter) | B | M | Rule engine over B-rep |
| Cost estimation (material + machining time heuristics) | C | M | |
| Sustainability / embodied-carbon estimate | D | M | Material database × mass |

## 10. Manufacturing

| Feature | Tier | Size | Notes |
|---|---|---|---|
| 3MF export with colours/materials | A | S | lib3mf (BSD-2) |
| Direct "send to slicer" (common 3D-printing slicers) | **v1** | S | Export + launch external app |
| 2.5D CAM: pocket, profile, drill, face | C | XL | OpenCAMLib (LGPL) for toolpaths; post-processors for common controllers |
| 3-axis surface CAM | D | XL | |
| Laser/plasma nesting from flat patterns | C | L | |
| G-code simulation / stock removal preview | C | L | |

## 11. Visualisation and rendering

| Feature | Tier | Size | Notes |
|---|---|---|---|
| PBR materials and environment lighting in the viewport | **v1** | M | OCCT already supports PBR shading |
| Appearance library, decals, scenes | A–B | M | |
| Photoreal rendering (path tracing) | **v1** | L | Options: OCCT ray tracing, Embree (Apache-2.0) / OSPRay (Apache-2.0), or Cycles standalone (Apache-2.0); or one-click export to an open-source 3D suite |
| Turntable and exploded-view animations | B | M | |
| Vulkan or Direct3D 12 renderer | C | XL | Behind the render abstraction; for very large assemblies |
| VR/AR design review | D | L | OpenXR (Apache-2.0) |

## 12. Data management and collaboration

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Local version history per file (snapshots, compare, restore) | A | M | Built on the ZIP container + content hashes |
| Visual diff between two versions of a part | B | M | Highlight added/removed/changed faces using persistent names |
| Git-backed project vaults (with LFS), check-in/out and file locking | B | L | Local-first PDM; works with any git host |
| Where-used and reference graph browser | A | S | |
| Revision schemes, release states, approvals | C | L | Light PDM |
| Real-time multi-user collaboration | D | XL | CRDT on the document model; contradicts "local first" unless self-hosted |
| Optional self-hosted sync server | D | XL | |

## 13. Data exchange and interoperability

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Opening native files of commercial CAD tools | D | XL | Proprietary formats; realistic only through licensed commercial SDKs. STEP remains the supported route |
| Proprietary kernel exchange formats | C | M | Requires a commercial translator licence |
| JT import | D | L | Commercial translators (e.g. via OCCT's commercial components or third parties) |
| IFC (BIM) export | C | M | |
| Mesh-to-solid / reverse engineering (STL/point cloud → B-rep) | D | XL | Segmentation + surface fitting |
| STEP AP242 with PMI and full colours/layers | B | M | |
| Python-based import/export plugin SDK | A | S | Community formats without core changes |

## 14. Platform, extensibility and distribution

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Linux build (AppImage/Flatpak) | **v1** | M | Qt + OCCT are cross-platform; mostly packaging and testing |
| macOS build (Apple Silicon) | **v1** | L | OpenGL is deprecated on macOS (still works); long-term needs a Metal path or MoltenVK |
| Stable C ABI for C++ plugins | B | L | Versioned, so plugins survive app updates |
| Plugin manager / marketplace (local index, signed plugins) | C | L | |
| In-app updater with delta patches | A | M | WinSparkle (MIT) or custom |
| Microsoft Store / winget distribution | **v1** | S | winget is easy; Store needs an LGPL compatibility check |
| Web viewer for shared models (opencascade.js / WASM) | **v1** | L | Read-only viewing of `.blpart` and drawings in a browser |
| Mobile viewer | D | L | |
| Headless server mode for batch jobs and CI pipelines | B | M | Extend `blcli` (drawings, exports, checks in CI) |

## 15. AI and automation

| Feature | Tier | Size | Notes |
|---|---|---|---|
| Natural-language command bar ("add 4 M6 counterbored holes 10 mm from the edges") | C | L | An LLM writes Python calls against the BL API; the user previews and accepts like any feature. Opt-in and clearly marked when data leaves the machine; local-model option |
| AI-assisted auto-dimension placement | C | L | Train/score placement on corrected benchmark drawings |
| Drawing checker (missing dimensions, over-dimensioning, standard violations) | B | M | Rule-based first, AI second |
| Sketch from photo/scan | D | L | Edge detection → sketch entities → user cleans up |
| Design-intent suggestions (relations, symmetric features) | D | L | |
| Script assistant inside the Python console | C | M | Explains and completes BL API code |
| Feature recognition on imported STEP (holes, fillets, pockets → editable features) | D | XL | Makes dumb solids parametric again |

---

## Explicitly not planned

| Idea | Why not |
|---|---|
| Required accounts, logins or cloud licensing | BrokenLiquid must always work offline, with no account |
| Telemetry on by default | Privacy. Any data collection stays opt-in |

---

## Rough order after v1.0

1. **v1.1:** exploded views, splines, Live Handles, Gesture Wheel, breadcrumbs, more mates,
   Pack & Bundle, macro recorder.
2. **v1.2:** Variants (configurations) and design tables, the full Hole Builder, the Standard Parts
   Library, GD&T and revision tables, multi-sheet PDF export.
3. **v1.3:** sheet metal with flat-pattern DXF, 3MF export, send to slicer, local version history.
4. **v2.0:** surfacing, weldments, direct editing of imported geometry, motion studies, a Linux
   build.
5. **v2.x and on:** basic stress analysis, photoreal rendering, project vaults, macOS, CAM, an AI
   command bar.

After v2 the work is grouped into bigger tracks (simulation, electrical, piping, 2D drafting,
manufacturing, automation, other ways to model, sharing, version control).
[LONG_TERM.md](LONG_TERM.md) has the details and a rough order for v3 to v5.
