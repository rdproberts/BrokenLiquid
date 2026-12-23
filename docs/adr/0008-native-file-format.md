# 0008. Native files: a ZIP of JSON plus BRep, written through Qt's private zip classes

- **Status:** Accepted (Phase 3; parts first, assemblies and drawings follow the same container)
- **Date:** 2026-11-25

## Context

Phase 3 makes parts editable solids, so they need a native file that keeps everything the user
built: the feature history in order (with suppression and the rollback position), every sketch with
its constraints and dimensions, face references of sketches on faces (ADR 0003), body names,
visibility and colours, and imported geometry that has no source file to read again. The file has
to survive app updates (older files must keep opening), must not be lost to a crash halfway through
a save, and should be easy to inspect when a user reports a problem.

Options looked at:

- **OCAF (`BinOcaf`/`XmlOcaf`)**: the document would have to live in the OCAF label tree, which the
  part model deliberately does not use (ADR 0003 chose our own naming over `TNaming`). Migrations
  would be written against attribute GUIDs.
- **One JSON file** with BRep data base64-encoded inside: simple, but large imports bloat it by a
  third and every save re-encodes everything.
- **SQLite**: transactional and fast for partial writes, but opaque to inspect, and parts are
  small enough to write whole.
- **A ZIP container** with JSON for the model and native BRep for geometry, as `.3mf`, `.docx` and
  several open-source CAD formats do.

## Decision

1. Native files are ZIP archives with BrokenLiquid's own extensions: **`.blpart`** now,
   **`.blasm`** and **`.bldraw`** later with the same layout.
2. Entries of a part:
   - `manifest.json`: `format` (`"BrokenLiquid"`), `type` (`"part"`), `schema` (integer), `app`
     version, `build` id, `saved` (UTC ISO time).
   - `model.json`: units, name counters, rollback index, the features in history order (type, name,
     suppressed, body id, extrude parameters, import body name and source path), the sketches
     (plane origin, normal and x axis, face reference, visibility, solve status, and the sketch
     itself: points, curves and constraints with their stable ids) and the bodies' display
     properties keyed by body id.
   - `shapes/<featureId>.brep`: the shape of each **Import** feature in OCCT's binary format
     (`BinTools`). What features build is made again from the history when a part is opened, so the
     file and the model never disagree; `built.bin` only saves the time.
   - `built.bin` (optional): what the features made, kept for parts that take longer to build than to
     load. It counts only when the same modelling code wrote it, for the same `model.json`; otherwise
     the part is built from its features as if it were not there. Text files have none.
   - `thumb.png` (optional): what is in the file from the isometric direction, or a drawing's first
     sheet, at most 256 x 256 pixels, transparent around it. Drawn on the processor, so files that
     scripts write have one too. Autosaves have none.
3. Zip reading and writing use Qt's private `QZipReader`/`QZipWriter` (`Qt6::CorePrivate`): no new
   dependency, deflate support, and the code using them is confined to `src/doc/Archive.cpp`
   (two functions, `writeArchive` and `readArchive`, which parts and assemblies both use).
4. Saving never overwrites in place: the archive is packed in memory (the zip writer does not notice a
   full disk), written to `<file>.saving`, checked and flushed to the disk. It then takes the old
   file's place in one step (`ReplaceFileW`, `core/SafeFile`), and the old one becomes `<file>.bak`.
   Where a file system cannot do that, the two are renamed one after the other, and the old one is
   put back if the second fails. Files that are read-only or in use are left alone with a message.
5. `schema` starts at 1. A file with a newer schema is refused with a message naming the app
   version that wrote it; older files pass through `migrate()` one schema step at a time before
   loading. Unknown JSON keys are ignored, so additive changes need no new schema.
   *Amended by ADR 0009:* a feature of an unknown type (from an add-on that is not installed, or
   a newer version) is kept and written back unchanged instead of refusing the file, and so are
   `model.json`'s `"addons"` object and the archive's `addons/` files.

## Parts as plain text

*Added in Phase 8 (PLAN.md 12.1).* A part can also be saved as one JSON document with the same
`.blpart` name, for version control: Save As offers it, `doc.save(path, text=True)` in Python and
`blcli convert in out.blpart --text`. It has the manifest's fields at the top level except `saved` and
`build` (which change with every save and every build), `"model"` as `model.json` has it, and
`"files"`: each `shapes/<featureId>.brep` as OCCT's text B-rep (`BRepTools`), a line per array item,
and add-on files as `{"base64": ...}`. Keys are sorted and there is no thumbnail, so saving the same
part twice gives the same bytes and a change shows as the lines it changed. Opening tells the two
forms apart by the first byte (`{` against the ZIP signature), reads both through the same code, and
saves back in the form the file had. Writing goes through `writeFileSafely`, the part of
`writeArchive` that writes, flushes and replaces.

## Assemblies and drawings

They use the same container, writing and recovery. Both point to other files: the path relative to
their own folder, and the `fileId` of the file meant, which finds it after a move.

- **`.blasm`** (Phase 4): `model.json` has the components (file, placement, fixed, suppressed) and mates.
  A sub-assembly that is `flexible` has, under `inside`, where each of its components that can move is, in
  the sub-assembly's coordinates; its own file stays as it is. Steps of exploded views name parts inside a
  sub-assembly the same way (`inside`: the component and the one in it).
- **`.bldraw`** (Phase 5): `model.json` has the sheets with their views and annotations, and the title
  block's properties. `views.json` keeps the lines of every view and what the annotations were attached to as
  last drawn, so a drawing whose model is missing still opens and prints. When the models are as they
  were, these lines are shown at once and nothing is projected again; when they are not, the view is. Templates (`.bldraw-t`) are the same without views, dimensions and the
  drawing's own properties.

## Consequences

- Opening a part costs one full rebuild (milliseconds for typical parts, dominated by booleans), or
  loading `built.bin` where that is quicker; the history stays the truth.
- Qt's private zip API has no compatibility promise between minor Qt versions. If it breaks, the
  fallback is minizip-ng from vcpkg behind the same two functions; nothing outside `Archive.cpp`
  changes. The vcpkg Qt version is pinned, so this cannot happen unnoticed.
- Users and support can unzip a part and read `model.json`. Hand edits are possible but not
  supported; a broken file reports the JSON error instead of guessing.
- Every model change that adds persistent data must extend `model.json` and, when the meaning of an
  existing key changes, bump `schema` and add a migration step with a test file.
