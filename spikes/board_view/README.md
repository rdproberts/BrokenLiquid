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

## Compatibility

The renderer uses Qt's current desktop OpenGL context and framebuffer. It
doesn't assume the surface has a native window handle. The preview probes
for desktop OpenGL 3.3 before creating a widget. With an older driver, a
failed context or only OpenGL ES it shows a message to check the driver.
A shader or framebuffer error is logged and the view shows a message. No
other editor needs to change context. The trial exits with a diagnostic if
it cannot create or initialise its context.

For visual inspection run the board-renderer smoke demo. Check round joins,
the four open mounting holes, lettering, corners, layer crossings and the
thin lines at the bottom. The smoke run saves its own picture and exits
automatically. To inspect the same scene interactively, run
`build/dev-local/bin/spike_board_view.exe --preview`. Drag to pan and
use the wheel to zoom at the pointer.
