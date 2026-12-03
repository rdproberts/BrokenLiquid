"""Draws the logo as SVG: a drop split by a crack, smooth chrome on the left and facets on the right,
the same as on the splash screen. Run after changing the design, then render it:

    python scripts/make_app_icon.py
    scripts/build.ps1 -Target make_icons
    make_icons resources/app/app.svg resources/app/BrokenLiquid.ico resources/app/BrokenLiquid-256.png 256

app-small.svg is for 32 pixels and less: no facets, a wider crack. No clip paths, which not every
SVG reader has: the shapes are cut here.
"""
import math
import random
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent / "resources"
CENTRE = (128.0, 128.0)
SCALE = 0.70  # of the splash screen's drop
CRACK = [(1, -152), (-7, -104), (9, -62), (-5, -18), (11, 26), (-8, 74), (6, 116), (-2, 140)]
TIP, BODY, R = (0.0, -150.0), (0.0, 28.0), 104.0


def cubic(a, b, c, d, n=24):
    out = []
    for i in range(1, n + 1):
        t = i / n
        u = 1 - t
        out.append(tuple(u**3 * a[k] + 3 * u * u * t * b[k] + 3 * u * t * t * c[k] + t**3 * d[k] for k in (0, 1)))
    return out


def drop():
    right, left = (BODY[0] + R, BODY[1]), (BODY[0] - R, BODY[1])
    points = [TIP] + cubic(TIP, (22, -102), (right[0], right[1] - 78), right)
    points += [(BODY[0] + R * math.cos(a), BODY[1] + R * math.sin(a)) for a in (math.pi * i / 48 for i in range(1, 49))]
    points += cubic(left, (left[0], left[1] - 78), (-22, -102), TIP)[:-1]
    return points


def crack_at(y):
    for (x0, y0), (x1, y1) in zip(CRACK, CRACK[1:]):
        if y0 <= y <= y1:
            return x0 + (x1 - x0) * (y - y0) / (y1 - y0)
    return CRACK[0][0] if y < CRACK[0][1] else CRACK[-1][0]


def half(sign):
    """The outline on one side of the crack, closed along the crack itself."""
    side = [p for p in drop() if sign * (p[0] - crack_at(p[1])) > 0]
    side.sort(key=lambda p: p[1] if sign > 0 else -p[1])  # down on the right, up on the left
    crack = [p for p in CRACK if TIP[1] < p[1] < BODY[1] + R]
    top, bottom = (crack_at(TIP[1]), TIP[1] + 1), (crack_at(BODY[1] + R), BODY[1] + R)
    line = [top, *crack, bottom]
    return side + (line[::-1] if sign > 0 else line)


def clipped(subject, triangle):
    """What of a polygon is inside a triangle (turning clockwise on the screen)."""
    out = subject
    for i in range(3):
        a, b = triangle[i], triangle[(i + 1) % 3]
        inside = lambda p: (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])
        points, out = out, []
        for p, q in zip(points, points[1:] + points[:1]):
            dp, dq = inside(p), inside(q)
            if dp >= 0:
                out.append(p)
            if (dp >= 0) != (dq >= 0):
                t = dp / (dp - dq)
                out.append((p[0] + t * (q[0] - p[0]), p[1] + t * (q[1] - p[1])))
        if not out:
            return []
    return out


def mix(a, b, t):
    t = max(0.0, min(1.0, t))
    return "#" + "".join(f"{round(x + (y - x) * t):02X}" for x, y in zip(a, b))


def path(points, shift=(0.0, 0.0), scale=SCALE):
    at = [f"{CENTRE[0] + scale * (x + shift[0]):.1f} {CENTRE[1] + scale * (y + shift[1]):.1f}" for x, y in points]
    return "M" + "L".join(at)


def facets(shift, step=44.0):
    """Triangles over the right half, lit from the upper left with some variation."""
    rng = random.Random(7)
    outline = half(1)
    x0, y0, rows, cols = -30.0, -175.0, 9, 5
    grid = {}
    for j in range(rows):
        for i in range(cols):
            grid[i, j] = (x0 + i * step + (j % 2) * step / 2 + rng.uniform(-9, 9), y0 + j * step * 0.95 + rng.uniform(-9, 9))
    out = []
    for j in range(rows - 1):
        for i in range(cols - 1):
            a, b, d, e = grid[i, j], grid[i + 1, j], grid[i, j + 1], grid[i + 1, j + 1]
            # The diagonal that fits the way this row is shifted.
            for tri in ([a, b, d], [b, e, d]) if j % 2 == 0 else ([a, e, d], [a, b, e]):
                piece = clipped(outline, tri)
                if len(piece) < 3:
                    continue
                cx, cy = sum(p[0] for p in tri) / 3, sum(p[1] for p in tri) / 3
                shade = 0.95 - 0.5 * cx / R - 0.4 * (cy + 150) / 280 + rng.uniform(-0.17, 0.17)
                colour = mix((0x1E, 0x38, 0x57), (0xD4, 0xE2, 0xEE), shade)
                out.append(f'<path d="{path(piece, shift)}Z" fill="{colour}" stroke="#22C3E6" stroke-width="1" stroke-opacity=".7"/>')
    return out


HEAD = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
<defs>
<linearGradient id="tile" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#0A1424"/><stop offset="1" stop-color="#17375A"/></linearGradient>
<radialGradient id="halo" gradientUnits="userSpaceOnUse" cx="136" cy="134" r="122"><stop offset="0" stop-color="#22C3E6" stop-opacity=".38"/><stop offset="1" stop-color="#22C3E6" stop-opacity="0"/></radialGradient>
<radialGradient id="chrome" gradientUnits="userSpaceOnUse" cx="98" cy="124" r="126" fx="88" fy="106"><stop offset="0" stop-color="#F4FAFF"/><stop offset=".3" stop-color="#B7CBDD"/><stop offset=".68" stop-color="#4A6A8C"/><stop offset="1" stop-color="#10223A"/></radialGradient>
</defs>
<rect width="256" height="256" rx="52" fill="url(#tile)"/>
"""


def large():
    shift = (18.0, -8.0)
    line = [p for p in CRACK if p[1] < 125]
    lines = [HEAD, '<rect width="256" height="256" rx="52" fill="url(#halo)"/>']
    lines.append(f'<path d="{path(half(-1), (-4.0, 2.0))}Z" fill="url(#chrome)"/>')
    lines += facets(shift)
    lines.append(f'<path d="{path(half(1), shift)}Z" fill="none" stroke="#22C3E6" stroke-width="2"/>')
    for at in ((-4.0, 2.0), shift):
        lines.append(f'<path d="{path(line, at)}" fill="none" stroke="#5FE0F6" stroke-width="9" stroke-opacity=".22" stroke-linejoin="round" stroke-linecap="round"/>')
        lines.append(f'<path d="{path(line, at)}" fill="none" stroke="#8FE9F8" stroke-width="3" stroke-linejoin="round" stroke-linecap="round"/>')
    return "\n".join(lines) + "\n</svg>\n"


def small():
    scale = 0.80
    left, right = (-9.0, 2.0), (17.0, -4.0)
    return "\n".join([
        HEAD,
        f'<path d="{path(half(-1), left, scale)}Z" fill="#E4EDF5"/>',
        f'<path d="{path(half(1), right, scale)}Z" fill="#22C3E6"/>',
    ]) + "\n</svg>\n"


def main():
    (ROOT / "app" / "app.svg").write_text(large(), encoding="utf-8", newline="\n")
    (ROOT / "app" / "app-small.svg").write_text(small(), encoding="utf-8", newline="\n")
    (ROOT / "icons" / "app.svg").write_text(large(), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
