"""Connector envelopes, tails and land patterns. Dimensions are in millimetres.

See starter_lands.json for the mechanical drawings and separate layout measurements.
The bodies reserve room for the housing. They do not model moving contacts or latches.
"""

import math

import brokenliquid as bl


# Allowances for hand soldering, not limits. When the drawing lacks a tail
# section use a simple fit gauge for the picture. Check actual stock before use.
RING = .30
MARGIN = .40
TAIL = 3.0
WALL = .65
USB_PIN = .65
USB_TAB = 2.0


class Socket:
    def __init__(self, name, size, centre=(0, 0)):
        self.name = name
        self.size = size
        self.centre = centre
        self.editor = bl.Footprint(name)
        self.tails = []

    def contact(self, at, section, room, *, locator=False, length=TAIL):
        """Drill around the tail, with a solder ring unless this is a locating peg."""
        x, y = at
        if isinstance(section, tuple):
            diameter = math.hypot(*section)
        else:
            diameter = section
        hole = round(diameter + room, 2)
        size = hole if locator else round(hole + 2 * RING, 4)
        shape = "rectangle" if not self.tails else "circle"
        self.editor.pad(dict(number="" if locator else str(len(self.tails) + 1),
                             at=[x, y], hole=hole, plated=not locator,
                             size=[size, size] if shape == "rectangle" else size, shape=shape, paste=False))
        self.tails.append((at, section, length))

    def blade(self, at, section):
        # The slot follows the long side of the blade. These clearances and
        # the ring are editable choices for the thin stamped terminals.
        hole = [max(1., side + .5) for side in section]
        self.editor.pad(dict(number=str(len(self.tails) + 1), at=at, shape="obround", hole=hole,
                             size=[side + 2 * RING for side in hole], paste=False))
        self.tails.append((at, section, TAIL))

    def make(self, part):
        w, d, h = self.size
        part.box(w, d, h, at=self.centre)
        if self.name.startswith("MEC2"):
            part.box(w - 2 * WALL, 1.89, h - WALL, on=part.plane("Front", h), reverse=True, cut=True)
        elif self.name.startswith(("PH-", "XH-", "USB-A")):
            part.box(w - 2 * WALL, d - 2 * WALL, h - WALL, at=self.centre,
                     on=part.plane("Front", h), reverse=True, cut=True)
        elif self.name == "USB-B":
            part.box(w - 2 * WALL, d / 2, h - 2 * WALL, on=part.plane("Front", WALL),
                     at=(0, self.centre[1] - d / 4), cut=True)
        for at, section, length in self.tails:
            if isinstance(section, tuple):
                part.box(*section, length, at=at, reverse=True, merge=False)
            else:
                part.cylinder(section, length, at=at, reverse=True, merge=False)
        x, y = self.centre
        left, right = x - w / 2, x + w / 2
        bottom, top = y - d / 2, y + d / 2
        # Keep copper as well as the moulding inside the placement boundary.
        for pad in self.editor.drawing["pads"]:
            px, py = pad["at"]
            width, depth = pad["size"] if isinstance(pad["size"], list) else [pad["size"]] * 2
            left, right = min(left, px - width / 2), max(right, px + width / 2)
            bottom, top = min(bottom, py - depth / 2), max(top, py + depth / 2)
        left, right = left - MARGIN, right + MARGIN
        bottom, top = bottom - MARGIN, top + MARGIN
        perimeter = [[left, top], [right, top], [right, bottom], [left, bottom]]
        for a, b in zip(perimeter, perimeter[1:] + perimeter[:1]):
            self.editor.draw(dict(layer="top-silkscreen", line=[a, b], width=.12))
        first = self.tails[0][0]
        mark = [first[0], top if first[1] >= y else bottom]
        self.editor.draw(dict(layer="top-silkscreen", line=[mark, mark], width=.4))
        return dict(self.editor.drawing, pinOne=mark, courtyard=perimeter)


def verify(layout, ref, pads):
    """Compare each numbered contact and peg with the separate board drawing."""
    if "positions" in ref:
        expected = ref["positions"]
    elif layout.startswith("MEC2"):
        count = (len(pads) - 2) // 2
        expected = [[(row - (count - 1) / 2) * ref["step"], side * ref["across"] / 2, ref["drill"]]
                    for row in range(count) for side in (-1, 1)]
        expected += [[side * ref["spacing"][str(count)] / 2, 0, ref["locators"]] for side in (-1, 1)]
    else:
        expected = [[(i - (len(pads) - 1) / 2) * ref["step"], 0, ref["drill"]] for i in range(len(pads))]
    if len(expected) != len(pads):
        raise ValueError(layout)
    for i, (pad, (x, y, hole)) in enumerate(zip(pads, expected), 1):
        number = str(i) if pad.get("plated", True) else ""
        drill = pad["hole"]
        same = drill == hole if isinstance(hole, list) else hole <= drill <= hole + ref.get("tolerance", 0) + .0001
        if pad.get("number", "") != number or not same or math.dist(pad["at"], (x, y)) > .001:
            raise ValueError(f"{layout} contact {i}: expected {x}, {y}, {hole}, found {pad}")


def connectors(add, post):
    # The JST top-entry outlines give a board drill but do not dimension
    # every tail section. The PH rectangular and VH square tails are estimates.
    for series, count, pitch, section, room, depth, height, end, offset, code, mate, terminal, gauges in [
        ("PH", 8, 2, (.5, .3), .12, 4.5, 6, 3.9, 1.7, "B{}B-PH-K-S", "PHR-{}", "SPH-002T-P0.5S", "30–24"),
        ("XH", 7, 2.5, (.64, .64), .09, 5.75, 7, 4.9, 2.35, "B{}B-XH-A", "XHP-{}", "SXH-001T-P0.6", "28–22"),
        ("VH", 5, 3.96, (1, 1), .24, 8.5, 10.9, 3.9, 4.8, "B{}P-VH-B", "VHR-{}N", "SVH-21T-P1.1", "22–18"),
    ]:
        for n in range(2, count + 1):
            span = (n - 1) * pitch
            socket = Socket(f"{series}-{n}", (span + end, depth, height), (0, depth / 2 - offset))
            for i in range(n):
                socket.contact((i * pitch - span / 2, 0), section, room)
            add(f"{series} {n} way {pitch:g} mm", f"connector-{n:02}", series, None,
                f"Top entry, {pitch:g} mm pitch, check tail clearance", "header wire to board through hole",
                model=socket, electrical=dict(kind="plug", maker="JST", number=code.format(n),
                                             series=series, mating_number=mate.format(n),
                                             terminals=[terminal], wire_sizes=["AWG " + gauges]))

    for n in (5, 8):
        # MEC2 TH1, non-polarised. The holes are staggered by number,
        # with 1 at the bottom left when looking down onto the connector.
        span = 2 * (n - 1)
        socket = Socket(f"MEC2-{n}", (span + 5.4, 5.6, 8.75))
        for row in range(n):
            for y in (-1.51, 1.51):
                socket.contact((2 * row - span / 2, y), (.5, .18), .28, length=2.1)
        for x in (-span / 2 - 1.75, span / 2 + 1.75):
            socket.contact((x, 0), 1.32, .13, locator=True, length=1)
        add(f"Card slot {n * 2} contacts", f"connector-{n * 2:02}", "MEC2", None,
            "Vertical edge socket for a 1.6 mm card, no key", "edge card slot connector through hole",
            model=socket, electrical=dict(kind="socket", maker="Samtec", series="MEC2",
                                         number=f"MEC2-{n:02}-01-L-TH1-NP"))

    usb = bl.symbol_from_pins("USB-2", [(str(i), signal, "passive") for i, signal in
                                      enumerate(["VBUS", "D-", "D+", "GND", "SHIELD"], 1)], prefix="J")
    for key, number, style, size, centre, width in [
        ("USB-A", "UJ2-AV-1-TH", "Vertical", (15, 7.2, 14.95), (0, 0), 13.14),
        ("USB-B", "UJ2-B-HR-G-TH", "Right angle", (12, 16.4, 10.9), (0, 8.2 - 10.3), 12.04),
    ]:
        socket = Socket(key, size, centre)
        if key == "USB-A":
            for x in (-3.5, -1, 1, 3.5):
                socket.contact((x, 2.2), USB_PIN, .25)
        else:
            for x, row in [(1.25, 1), (-1.25, 1), (-1.25, 0), (1.25, 0)]:
                socket.contact((x, 2.71 + 2 * row), USB_PIN, .30)
        for x in (-width / 2, width / 2):
            socket.contact((x, 0), USB_TAB, .30)
        add(key + " receptacle", usb, key, None, style + " USB 2.0, check shell and tail fit",
            "socket through hole", pins={"5": ["5", "6"]}, model=socket,
            electrical=dict(kind="socket", series=key, maker="Same Sky", number=number))

    socket = Socket("PJ-007", (11.1, 5, 7.4), (5.55, 0))
    socket.blade((10.9, 0), (.4, 1))
    socket.blade((6, 0), (.2, 1))
    socket.blade((8.3, -2), (1, .4))
    add("Barrel jack 3.5 mm", "connector-03", "PJ-007", None,
        "DC power, 1.3 mm centre pin, check switch and polarity", "socket supply through hole",
        model=socket, electrical=dict(kind="socket", series="PJ", maker="Same Sky", number="PJ-007"))

    signals = "VSS VDD NC RS R/W E DB0 DB1 DB2 DB3 DB4 DB5 DB6 DB7 LED+ LED-".split()
    lcd = bl.symbol_from_pins("LCD-16", [(str(i), name, "not-connected" if i == 3 else "passive")
                                      for i, name in enumerate(signals, 1)], prefix="J")
    add("LCD display header 1x16", lcd, "Post", post(1, 16),
        "2.54 mm, pin 3 unused on this module, post height estimated", "connector display through hole",
        electrical=dict(kind="plug", series="TSW"),
        sheet=dict(title="ACM1602K-FL-YBW-M01 Character Module", revision="1.1", page=6,
                   url="https://www.cloverjapan.com/zettler/images/ACM1602K-FL-YBW-M01%28ZETTLER%20DISPLAYS%29%20ver%201.1.pdf"))
