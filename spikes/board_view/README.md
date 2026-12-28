# View trial

The budget in BD0 is 60 frames per second with 100,000 tracks and pads. This
corresponds to 16.67 ms per frame. The standalone spike_board_view target uses
a Qt offscreen surface with the desktop graphics driver. It never opens a view
in a running session.

## Method

Model.h lays out 50,000 round-ended tracks and 50,000 pads on two copper layers
in a 400 by 250 mm field. Half the pads are round and half are rounded boxes.
Each drawing instance takes 48 bytes. The first draw uploads the 4,800,000
bytes and sets up the buffers. The trial then draws 180 frames at 1920 by 1080,
panning on an ellipse and zooming between 4 and 12 pixels per mm. Everything
stays resident, including the items outside the view. Each layer is drawn into
a coverage mask and composited once so opacity is independent of overlaps.

Time the draw through glFinish on the calling thread. This includes submission,
rasterisation and compositing. Window presentation, display synchronisation,
readback, text layout and the first upload are outside the interval. Inspect
the median and maximum and check for zero geometry transfers on every frame.
After timing, change one colour and read back a centre pad, then replace a
track and require one 48-byte transfer.

## Result

The trial met the frame budget on this PC. The 180 completed frames took
**0.23175 ms median and 1.4787 ms worst** on a GeForce RTX 2080 SUPER,
desktop OpenGL 3.3, driver 610.88, Windows x64. Navigation and the colour
change uploaded zero bytes. The pad readback and 48-byte update both passed.
This measures the renderer on one desktop, not the reference laptop or an
end-to-end display rate. Requesting software OpenGL reported a missing
opengl32sw module and fell back to the same card, so there is no independent
software result.

## What became of it

The renderer of this trial now draws under the canvas of schematics and
drawings (`ui/electrical/SheetCanvas.h`), from a `board::Scene`. The trial
fills such a scene and so measures what the editors use. Marks (lit up, under
the pointer, selected) have a buffer of their own, so lighting up a net sends
four bytes for each of its shapes and leaves the shapes alone. With that the
same frames took 0.27 ms, and 1.1 ms at worst.

## Without the card

The canvas asks for desktop OpenGL 3.3 before it makes the surface. Where it
is missing, or a shader or the context fails later, the same scene is painted
by the processor, and the status bar says that it is slower. Shapes, order,
colours and picking are the same. A 3D view beside the board and the board
itself have separate contexts.

For visual inspection run the smoke demos: `board-canvas`, `-below` for the
other side, `-slow` for the painted way, `-beside` with a 3D view next to it,
and `-beside-alone` and `-beside-left` where one of the two is closed. The log
says how many pixels differ between the two ways. To move about in a scene,
run `build/dev-local/bin/spike_board_view.exe --preview`. Drag to pan and use
the wheel to zoom at the pointer.
