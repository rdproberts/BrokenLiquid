# 0010. Python: the interpreter ships with the app, scripts use the same documents as the user

- **Status:** Accepted
- **Date:** 2026-12-03

## Context

PLAN.md 6.11 promises scripts, plugins, a console and runs without a window. Three things had to be
decided: which Python runs them, how they reach the model, and what happens when one goes wrong.

Options looked at:

- **Use the Python on the PC:** nothing to ship, but most users have none, others have several, and
  every version needs its own binding. Rejected.
- **A module for other Pythons** (`pip install brokenliquid`): useful to programmers, useless in the
  app. Can be added later from the same code.
- **An own small script language:** no library, nothing to look up. Rejected.
- **Python inside the app, with its standard library packed beside it:** chosen.

## Decision

1. **CPython 3.14 and pybind11 from vcpkg**, as a DLL next to the programs. The standard library is
   packed into `python/python314.zip` by `scripts/pack_python.py` when the app is built. The
   interpreter is isolated: it ignores Python variables of the PC, the registry, other Pythons and
   user folders. Own modules go into the `python` folder of the settings.
2. **It starts when it is first needed** (a script, the console, a plugin's command). A start of the
   app does not pay for it, except for reading each plugin's `plugin.toml` once there are plugins.
3. **`brokenliquid` is one layer above the document libraries** (`src/python`) and knows nothing of
   the window. What it needs from outside (which documents are open, saving, the selection) comes
   through `python::Host`, with one implementation in the main window and one without
   (`HeadlessHost`). `blcli`, `BrokenLiquid --headless` and the tests use the second.
4. **Scripts make what users make.** Every call is a transaction on the open document: a feature of
   the history with its references by persistent name, not a loose shape. A script's part can be
   edited by hand afterwards.
5. **A call that fails raises `brokenliquid.Error` and changes nothing.** A feature that does not
   build is not added. This differs from the window, where it stays with its message: a script cannot
   see a red mark.
6. **A run in the window is one undo step per document.** Documents hold their signals back until the
   script is done, so nothing is drawn in between.
7. **Numbers are millimetres and degrees**, always. Text can carry a unit. A script thus means the
   same in an inch document.
8. **Handles, not pointers.** Python objects hold a document and an id that is looked up at each use.
   A closed document or deleted feature gives an error, never a crash.
9. **Scripts run in the app's thread.** OCCT, the documents and Qt's widgets all live there. Esc held
   down stops a script between two statements.
10. **No sandbox.** A script can do what the user can do. The guide and the plugin folder say so.

## Consequences

- The download grows by about 12 MB, and the app does not depend on anything installed.
- Changing the Python version is a rebuild of everything with it: compiled packages of users have to
  match it. Pure Python packages go on working.
- A long kernel operation inside a script cannot be stopped, only the next statement.
- The reference part of `docs/PYTHON.md` is written by `scripts/python_reference.py` from the module
  itself, and has to be run after the API changed.
- Model regression tests (PLAN.md 11.1) can be scripts.
