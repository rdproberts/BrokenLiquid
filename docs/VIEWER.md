# Sharing a part or assembly

Choose **File > Share for the Browser…** and save a `.blview` file. The file records the visible
bodies in their current positions, including the positions in an exploded view. Hide any bodies
or components you want to leave out. Anyone with the file can recover the exact geometry and
read the names. The file leaves out feature history, scripts, mates and links to source files.

Python can save the same view with `part.share("plate.blview")` or
`assembly.share("drive.blview")`. Both calls write a local file. You decide who gets a copy.

## Open and inspect a view

Open the viewer in a WebGL 2 browser. Choose **Open file** or drop the file on the page.
Once the page finishes loading, you can disconnect and keep opening local files in that tab.
The viewer reads them on the device. Reloading the page needs access to the static files.

For a model already on the same site, a link such as `/viewer/?file=samples/plate.blview`
opens it directly. The browser resolves the path relative to the page. Cross-site addresses
and redirects are refused.

- Drag with the middle button to turn. Hold Ctrl while dragging to pan, or Shift to zoom.
  The wheel also zooms. On a touch screen, drag with one finger to turn, slide two fingers
  to pan or pinch to zoom. Press **F** to fit the visible bodies.
- Choose a standard view from the list. Use the model tree to hide or show a body or an
  entire component. These changes last only for the current view.
- Under **Measure**, choose Face, Edge or Point and pick an entity. Pick a second one for
  distance and, where defined, angle. You can change the entity type between picks.
  **Clear** starts a new measurement.
- Under **Section**, choose X, Y or Z for the plane normal, or **Face** and pick a flat face.
  Slide the plane along its normal. The offset is measured from the origin or the picked face.
  **Flip** changes the side kept. Orange shows the cut faces. Press Escape to close the tool.

A `.glb` file that BrokenLiquid exported opens as well, such as a finished circuit board. It holds
triangles and no exact faces, so there is nothing to measure and no section at a face.

## Build the static files

Use PowerShell 7 on Windows with CMake, Python, Ninja and the desktop build's vcpkg cache.
Set `VCPKG_ROOT` to the vcpkg directory. Set `EMSDK` to an activated Emscripten SDK
(tested with 7.0.5, default `.toolchain/emsdk-main`). The SDK provides Node.

```powershell
pwsh -NoProfile -File scripts/web.ps1
python -m http.server 8080 --bind 127.0.0.1 --directory build/web
```

The script uses cached sources to build OCCT 8.0.1 for wasm32 under `build/wasm32` and
runs the same geometry checks in Node as in the native tests. The initial kernel build
takes longer than subsequent builds. Use `-KernelOnly` to stop after that step.

Visit `http://127.0.0.1:8080/` for a local check. Keep the five files in `build/web` together
(`index.html`, `viewer.css`, `viewer.js`, `view.js` and `view.wasm`). Serve the module as
`application/wasm`. The viewer needs only a static file server.

## File format, version 1

All numbers in the wrapper are little-endian. Counts, indices, flags and lengths are unsigned
32-bit integers. A block starts with its byte length. A finish is six IEEE 754 binary32 values
from 0 to 1 in order of sRGB red, green, blue, metalness, roughness and transparency.

1. Six ASCII bytes `BLVIEW`, then the version, unit system (0 mm, 1 cm, 2 m, 3 inch),
   length decimal places and angle decimal places. Geometry and translations use millimetres.
2. Body count and one record per distinct body definition. Each record contains a block of
   OCCT 8 binary BRep written by `BinTools` without triangulation or normals, the body finish,
   then the face override count and pairs of face index and finish. Face indices start at 1
   in the order returned by `TopExp::MapShapes(shape, TopAbs_FACE, faces)`.
3. Node count and one record per tree node, parents first. A node contains a UTF-8 name block,
   parent index, body index, transparency flag (0 or 1), and twelve IEEE 754 binary64 values
   for the local rigid transform in row order (three rows of four, translation last in each
   row). Indices start at 1. Parent 0 means a root. Body 0 denotes a component. A child inherits
   its ancestors' transforms and transparent display setting. Repeated instances can refer to
   the same body.

The reader accepts at most 128 MiB, 100,000 bodies, 100,000 nodes, 100,000 face overrides per
body and 128 parent links per node. It rejects unknown versions and trailing data.
