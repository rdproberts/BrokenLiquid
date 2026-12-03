# 0009. Add-ons: optional modules inside the one installer, installed from within the app

- **Status:** Accepted. The file rules (7) are in place since Phase 3; the add-on host, the
  Add-ons page and the packaging come with the first add-on (after v1, simulation being the
  likely first). Assemblies and drawings register through the same registries from Phase 4 (5).
- **Date:** 2026-12-03

## Context

Some later features are big and only some users need them. Simulation, for example, brings a
mesher, a solver and a results viewer: 100 to 300 MB, against about 90 MB for the whole app
today. People who never use them should not pay for them in disk space or start-up time.

How BrokenLiquid reaches people matters as much: many will come from a GitHub link without ever
having used GitHub. Getting it must be one obvious download and one installer, with nothing to
find or fetch later. The size of that download does not matter.

Options looked at:

- **Everything always installed and loaded:** simplest, but every user pays for every module.
- **Add-ons as separate downloads** from a web page: the smallest first download, but more steps
  and more ways to get it wrong. Rejected.
- **The app downloads add-ons from a server:** needs hosting, a network connection and signed
  downloads. Rejected: no separate downloads.
- **One installer that carries every add-on packed, installed from within the app:** chosen.

## Decision

1. **One download.** Each release has one installer, `BrokenLiquid-Setup.exe`, with the same
   name every time, so the README's download link
   (`releases/latest/download/BrokenLiquid-Setup.exe`) never changes. A portable ZIP is the only
   other asset. The installer holds the core and every first-party add-on.
2. **Add-ons stay packed until wanted.** The installer puts each add-on next to the app as one
   compressed package (`addons/<id>-<version>.blpkg`, a ZIP), not unpacked and not loaded.
   **Tools > Add-ons** lists them with what they do and their size. **Install** unpacks one into
   the user's add-on folder (`%LOCALAPPDATA%\BrokenLiquid\addons\<id>\`, or next to the program in
   portable mode) and turns it on: no download, no administrator rights. **Remove** deletes the
   unpacked files and keeps the package, so it can be installed again at any time.
3. **Asked for when needed.** Opening a part that uses an add-on that is included but not
   installed asks, once: *"This part uses the Simulation add-on. Install it now? It is included
   with BrokenLiquid (180 MB once installed), nothing to download."* If the user says no, the
   part opens anyway (rule 7).
4. **Released together.** Add-ons are built and released with the app from the same source tree,
   with the same compiler, Qt and Open CASCADE. An update brings new packages and reinstalls the
   installed add-ons from them at its first start. There is no promise of a stable C++ plugin
   interface to anyone else; other people's extensions are Python plugins (PLAN.md 6.11).
5. **Code: the core never knows an add-on.** An add-on is a DLL (with its data, and any helper
   programs, for example GPL solvers that must run as separate processes) with one entry
   function. That function registers its parts with the core's registries: commands, feature
   types (reading, writing, building, editing), document types, importers and exporters, panels
   and Options pages. The core never includes an add-on's headers or links its libraries (the
   layer rule of PLAN.md 6.1). Assemblies and drawings stay in the core, because every user needs
   them, but register through those same registries, so the path is in use long before the first
   add-on.
6. **Nothing at start-up.** An installed add-on's manifest (`addon.json`: id, name, version, size,
   its commands with labels and icons, feature and file types) is read at start-up so its
   commands show; its DLL is loaded the first time one of them, or a file needing it, is used.
7. **Files survive a missing add-on.** Add-on data sits where the core keeps it without
   understanding it:
   - a feature of an add-on has its own `type` and `"addon": "<name>"`;
   - data for the whole part goes in `model.json`'s `"addons"` object, under the add-on's id;
   - files go under `addons/<id>/` in the part's archive.

   Without the add-on, the part opens and everything else builds. The add-on's features stay in
   the history with a puzzle-piece icon and an error that names the add-on. Saving writes all of
   it back unchanged. Renaming, suppressing and deleting those features still work; editing them
   does not. Feature types from a newer version of BrokenLiquid are kept the same way. (This
   amends ADR 0008, which refused unknown feature types.)

## Consequences

- The installer grows with every add-on; accepted.
- Packed add-ons still take disk space, compressed: typically a third to a half of their
  installed size. The saving is the rest of it, and the start-up and memory cost, which is all of
  it. The Add-ons page may later offer to delete a package too, with the note that getting it
  back means running the installer again.
- Add-on features must take part in rebuilds, undo and files like core features. Today the core
  dispatches its features with a `switch` over `FeatureType`; add-on feature types need a registry
  instead (read, write, build, edit), which the first add-on brings. Phase 4's assembly document
  is the first new document type, so it gets a document-type registry rather than another branch.
- Releases bundle everything, so one release pipeline and one version number cover the app and
  its add-ons; an add-on cannot ship a fix on its own.
- Opening and saving with a version that lacks an add-on cannot damage the add-on's data, which
  `tests/test_file_compat.cpp` checks. A version can still not *use* that data; the message says
  which add-on is needed.
