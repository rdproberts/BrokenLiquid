"""Make the basic components with 'blcli run tools/starter_library.py' (add --check to compare).

The inputs below are mechanical dimensions in mm. See starter_lands.json for the
drawing references and the independent pad measurements. No network access is needed.
"""

import json
import math
import os
from pathlib import Path
import runpy
import sys
import tempfile

import brokenliquid as bl

HERE = Path(__file__).resolve().parent
LIBRARY = HERE.parent / "resources/electrical/library"
CONNECTORS = runpy.run_path(str(HERE / "starter_connectors.py"))
LANDS = json.loads((HERE / "starter_lands.json").read_text(encoding="utf-8"))

# Length, width, bottom termination, height. The MLCC height depends on the
# capacitance and rating. Use the case width as a clearance estimate, editable
# here, until the exact ordering code is known.
CHIPS = {
    "R0402": ([.95, 1.05], [.45, .55], [.1, .3], [.3, .4]),
    "R0603": ([1.50, 1.65], [.75, .95], [.1, .5], [.4, .5]),
    "R0805": ([1.9, 2.2], [1.1, 1.4], [.1, .5], [.4, .6]),
    "R1206": ([3, 3.3], [1.45, 1.75], [.2, .6], [.5, .6]),
    "R1210": ([3, 3.4], [2.3, 2.7], [.2, .6], [.5, .6]),
    "R2010": ([4.85, 5.15], [2.35, 2.65], [.4, .8], [.5, .7]),
    "R2512": ([6.1, 6.5], [3, 3.3], [.4, .8], [.5, .7]),
    "C0402": ([.95, 1.05], [.45, .55], [.2, .4], .5),
    "C0603": ([1.45, 1.75], [.65, .95], [.2, .5], .8),
    "C0805": ([1.8, 2.2], [1.05, 1.45], [.25, .75], 1.25),
    "C1206": ([3, 3.4], [1.4, 1.8], [.25, .75], 1.6),
    "C1210": ([3, 3.4], [2.3, 2.7], [.25, .75], 2.5),
    "L0805": ([1.8, 2.2], [1, 1.4], .37, [1.05, 1.45]),
    "L1008": ([2.3, 2.7], [1.4, 1.8], [.4, .6], [1.8, 2.2]),
    "FB0603": ([1.4, 1.8], [.6, 1], [.1, .5], [.6, 1]),
    "LED0603": ([1.5, 1.7], [.7, .9], [.2, .4], [.6, .8]),
    "F1206": ([3, 3.2], [1.45, 1.65], [.2, .8], [.5, .7]),
}


def chip(key):
    length, width, end, height = CHIPS[key]
    return dict(name=key, kind="chip", span=length, leadWidth=width, foot=end,
                height=height, polarised=key.startswith("LED"))


# Pitch runs down a column. The next number goes across the row first.
# The height of a post above the board is an estimate for an unshrouded header.
POST_HEIGHT = 8.5


def post(rows, count):
    return dict(name=f"Pin-{rows}x{count}", kind="header", pins=count * rows, pinsAcross=rows,
                pitch=2.54, leadWidth=.64, height=POST_HEIGHT)


def populate(add):
    for key in CHIPS:
        if key.startswith("R"):
            add("Resistor " + key[1:], "resistor", key, chip(key), "Chip resistor",
                "smd thick film ohm", family="resistance")
        if key.startswith("C"):
            add("Capacitor " + key[1:], "capacitor", key, chip(key),
                "Ceramic capacitor, check height for the chosen rating", "smd mlcc x7r", family="capacitance")

    for value, voltage, d, h in [("1000u", 10, 10, 12.5), ("470u", 63, 13, 20)]:
        key = f"Can-{d}"
        can = dict(name=key, kind="upright", span=5, bodyAcross=[d - .5, d + .5],
                   leadWidth=[.58, .62], height=[h - 1.5, h + 1.5], polarised=True)
        add(f"Electrolytic {value}F {voltage}V", "capacitor-polarised", key, can,
            "Radial capacitor, positive lead 1", "aluminium polarised through hole", value=value)
    for size, value in [("0805", "330n"), ("1008", "1u")]:
        add(f"Inductor {size} {value}H", "inductor", "L" + size, chip("L" + size),
            "Wire wound ceramic coil", "smd choke", value=value)
    for z in (40, 60):
        add(f"Ferrite bead 0603 {z} ohm", "ferrite-bead", f"Bead-{z}", chip("FB0603"),
            "Impedance at 100 MHz", "emi suppression filter smd", value=f"{z}R")
    sma = dict(name="SMA", kind="moulded", span=[4.93, 5.28], foot=[.76, 1.52], leadWidth=[1.25, 1.65],
               bodyAcross=[3.99, 4.50], bodyAlong=[2.54, 2.79], height=[1.98, 2.29])
    for name, symbol in [("Diode", "diode"), ("Schottky diode", "diode-schottky")]:
        add(name + " SMA", symbol, "SMA", sma, "Rectifier, cathode on pad 1", "smd DO-214AC")
    for colour in ("red", "green", "blue"):
        add(f"LED {colour} 0603", "led", colour, chip("LED0603"),
            "Indicator, cathode on pad 1", "smd light diode", value=colour)

    sot = dict(name="SOT-23", kind="small-outline", pins=6, pitch=.95, without=["2", "4", "6"],
               span=[2.6, 3], foot=[.3, .6], leadWidth=[.3, .5], leadThickness=[.08, .2],
               bodyAcross=[1.4, 1.8], bodyAlong=[2.8, 3.1], height=[.85, 1.25])
    # The regulator's symbol counts IN, GND, OUT. In this package the output is lead 2 as a rule, with ground and
    # input either way round (both in the Diodes Incorporated AP7313 data sheet, pin descriptions).
    for name, symbol, order, pins in [
        ("NPN transistor", "transistor-npn", "B E C", None), ("PNP transistor", "transistor-pnp", "B E C", None),
        ("N-channel MOSFET", "mosfet-n", "G S D", None), ("P-channel MOSFET", "mosfet-p", "G S D", None),
        ("Voltage regulator", "regulator", "GND OUT IN", {"1": ["3"], "2": ["1"], "3": ["2"]}),
    ]:
        note = "Check the pin order (1 to 3) " + order
        sheet = None
        if symbol == "regulator":
            note = "AP7313 SOT23R order (1 to 3) " + order + ". The SA variant swaps 1 and 3."
            sheet = dict(title="Diodes AP7313", revision="Rev. 2", page=3,
                         url="https://www.diodes.com/datasheet/download/AP7313.pdf")
        add(name + " SOT-23", symbol, "SOT", sot, note, "smd SOT23", pins=pins, sheet=sheet)
    xtal = dict(name="Crystal-3225", kind="no-lead-two", pins=4, pitch=1.6, span=[3.1, 3.3],
                bodyAlong=[2.4, 2.6], foot=.9, leadWidth=.8, height=.7)
    add("Crystal 3225 40MHz", "crystal-4", "Crystal", xtal, "Grounded case on pads 2 and 4",
        "smd quartz clock", value="40MHz", pins={"2": ["2", "4"]})
    add("Fuse 1206", "fuse", "F1206", chip("F1206"), "Fast acting chip fuse", "smd protection", family="current")

    # Opposite legs across the 6.5 mm span are common (see Tact in the
    # land table). Our footprint numbers across each row first.
    push = dict(name="Tact-6", kind="header", pins=4, pinsAcross=2, pitch=4.5, span=6.5,
                leadWidth=.3, leadThickness=.7, bodyAcross=6.2, bodyAlong=6.2, height=5)
    add("Push button 6 mm", "push-button", "Tact", push, "Momentary, normally open",
        "tactile switch through hole", pins={"1": ["1", "2"], "2": ["3", "4"]}, model="button")
    slide = dict(name="Slide-3", kind="header", pins=3, pitch=2.5, leadWidth=.3, leadThickness=.5,
                 bodyAcross=3.5, bodyAlong=8.5, height=5.5)
    add("Slide switch SPDT", "switch-changeover", "Slide", slide, "Changeover, common on pad 2",
        "through hole", model="slide")
    add("Test point pin", "test-point", "Post", post(1, 1), "Single square post, height estimated",
        "probe through hole")
    add("Mounting hole M3 spacer", "mounting-hole", "Spacer", None, "4 mm spacer, plain locating hole",
        "standoff screw fixing", model="spacer")
    for rows, sizes in [(1, (2, 3, 4, 5, 6, 8, 10)), (2, (2, 3, 4, 5, 6, 8, 10))]:
        for n in sizes:
            add(f"Header {rows}x{n}", f"connector-{n * rows:02}", "Post", post(rows, n),
                "Straight pin header, 2.54 mm pitch, height estimated", "connector through hole male")
    for n, width, height in [(2, 9, 12.6), (3, 7.5, 9.9)]:
        terminal = dict(name=f"Terminal-{n}", kind="header", pins=n, pitch=5, leadWidth=[.9, 1.1],
                        bodyAcross=width, bodyAlong=5 * n, height=height)
        add(f"Screw terminal {n} way", f"connector-{n:02}", f"Block-{n}", terminal,
            "Terminal block, 5 mm pitch", "connector through hole wire", model="terminal")


# The outline sheets precede the land drawings in starter_lands.json. Heights
# with only an upper limit use that limit as a clearance envelope.
OUTLINES = {
    "SOIC-8-SN": dict(pins=8, pitch=1.27, span=6, foot=[.4, 1.27],
                      leadWidth=[.31, .51], leadThickness=[.17, .25], bodyAcross=3.9,
                      bodyAlong=4.9, height=1.75),
    "SOIC-14-SL": dict(pins=14, pitch=1.27, span=6, foot=[.4, 1.27],
                       leadWidth=[.31, .51], leadThickness=[.17, .25], bodyAcross=3.9,
                       bodyAlong=8.65, height=1.75),
    "SOT23-6-DBV": dict(pins=6, pitch=.95, span=[2.6, 3], foot=[.3, .6], leadWidth=[.25, .5],
                        leadThickness=[.08, .22], bodyAcross=[1.45, 1.75], bodyAlong=[2.75, 3.05],
                        height=[.9, 1.45]),
    "SOIC-8": dict(pins=8, pitch=1.27, span=[5.8, 6.19], foot=[.41, 1.27],
                   leadWidth=[.31, .51], leadThickness=[.13, .25], bodyAcross=[3.81, 3.98],
                   bodyAlong=[4.81, 5], height=1.75),
    "SOIC-14": dict(pins=14, pitch=1.27, span=[5.8, 6.2], foot=[.40, 1.27],
                    leadWidth=[.31, .51], leadThickness=[.13, .25], bodyAcross=[3.8, 4],
                    bodyAlong=[8.55, 8.75], height=1.75),
    "SOT23-6": dict(pins=6, pitch=.95, span=[2.6, 3], foot=[.3, .6], leadWidth=[.3, .5],
                    leadThickness=[.09, .2], bodyAcross=[1.5, 1.75], bodyAlong=[2.8, 3.05],
                    height=[.9, 1.45]),
}

# The entries run in physical pin order, starting at one. Open drain and
# open collector both pull low. Passive is used for the protected data lines.
KINDS = dict(i="input", o="output", b="bidirectional", t="tri-state", c="open-collector",
             g="ground", p="power-input", v="power-output", n="not-connected", x="passive")


def pin_table(sheet):
    rows = []
    for number, cell in enumerate(sheet["pins"].split(), 1):
        kind, name = cell.split(":")
        rows.append((str(number), name, KINDS[kind]))
    return rows


def chips(add):
    for sheet in read(HERE / "starter_pins.json"):
        key = sheet.get("outline", sheet["package"])
        package = dict(name=key, kind="small-outline", **OUTLINES[key])
        for code in sheet["parts"].split():
            name = code + " " + sheet["package"]
            symbol = bl.symbol_from_pins(code, pin_table(sheet))
            add(name, symbol, key, package, sheet["description"] + ", " + key, "ic smd chip",
                value=code, sheet=sheet)


def verify_pins(root):
    # Read the stored symbol back. A change to table import, pin inference
    # or library serialisation must not move a signal to another lead.
    for sheet in read(HERE / "starter_pins.json"):
        for code in sheet["parts"].split():
            symbol = read(root / "symbols" / (code + ".json"))
            actual = [(pin["number"], pin["name"], pin["kind"])
                      for unit in symbol["units"] for pin in unit["pins"]]
            if sorted(actual) != sorted(pin_table(sheet)):
                raise ValueError(f"{code}: check the pin names, numbers and kinds against {sheet['title']}")


def limited_lands(package):
    """Use the package's pitch and pin order but limit the solder extension.

    The normal rule leaves more room at the heel than the SN and SL drawings
    allow. Limit the length to the exposed span plus the allowance below,
    with the rows centred 0.30 mm in from each tip. See C04-2065A and C04-2057-SN F.
    """
    editor = bl.Footprint(package["name"])
    editor.generate(package)
    drawing = editor.drawing
    allowance = .50 if package["name"] == "SOIC-8-SN" else .45
    length = (package["span"] - package["bodyAcross"]) / 2 + allowance
    centre = package["span"] / 2 - .30
    for pad in drawing["pads"]:
        pad["at"][0] = math.copysign(centre, pad["at"][0])
        pad["size"] = [length, .60]
        pad["corner"] = .15
    editor.drawing = drawing
    if editor.problems:
        raise ValueError(editor.problems)
    return editor.drawing


def verify(name, key, pads):
    """Check every centre and size against the maker's drawing, in mm."""
    ref = LANDS[key]
    if not all(ref.get(k) for k in ("title", "revision", "page", "url")):
        raise ValueError(f"{key} has no drawing reference")
    if "positions" in ref or key in ("PH", "XH", "VH", "MEC2"):
        return CONNECTORS["verify"](key, ref, pads)
    xs = sorted({pad["at"][0] for pad in pads})
    ys = sorted({pad["at"][1] for pad in pads})
    errors = {}

    def compare(field, got):
        if field in ref:
            delta = round(got - ref[field], 4)
            if field.startswith("min"):
                delta = min(0, delta)
            if field.startswith("max"):
                delta = max(0, delta)
            if abs(delta) > ref.get("tolerance", .1):
                errors[field] = delta

    for axis, field in ((xs, "across"), (ys, "step")):
        if abs(axis[0] + axis[-1]) > .01:
            raise ValueError(f"{name} is off centre")
        for a, b in zip(axis, axis[1:]):
            compare(field, b - a)
    for pad in pads:
        if "drill" in ref:
            compare("drill", pad["hole"])
            compare("diameter", pad["size"])
        else:
            length, width = pad["size"]
            span = abs(pad["at"][0]) * 2
            compare("outer", span + length)
            compare("gap", span - length)
            compare("maxGap", span - length)
            compare("length", length)
            compare("minLength", length)
            compare("width", width)
            compare("minWidth", width)
    if errors != ref.get("difference", {}) or (errors and not ref.get("reason")):
        raise ValueError(f"{name} differs from {ref['title']} by {errors} mm")


# Separate solids for the pins let the checks measure them on the finished model.
# Actuators and screw heads are simple clearance shapes. The visible recesses
# and the lead lengths below the board are estimates for the picture.
TAIL = 3
RECESS = .6
SPACER_OD, BORE, LIP, HEIGHT = 6, 3.3, 4.2, 4
SOLDER_EDGE = .7  # radial allowance, chosen for this hand-soldered spacer
HOLE_ROOM = .2    # diametral clearance, as for normal drilled lands


def spacer(part):
    for diameter, length, reverse in [(SPACER_OD, HEIGHT, False), (LIP, 1.4, True)]:
        ring = part.sketch(on="Front")
        ring.circle((0, 0), diameter=diameter)
        ring.circle((0, 0), diameter=BORE)
        part.extrude(ring, length, reverse=reverse, merge=False)
    land = SPACER_OD + 2 * SOLDER_EDGE
    c = land / 2 + .3
    return dict(name="Spacer-M3", courtyard=[[-c, -c], [c, -c], [c, c], [-c, c]],
                pads=[dict(number="", at=[0, 0], shape="circle", size=land,
                           hole=LIP + HOLE_ROOM, plated=False, paste=False)])


def housing(part, kind, spec):
    width, depth, height = spec["bodyAcross"], spec["bodyAlong"], spec["height"]
    if kind == "button":
        part.box(width, depth, 3.5)
        part.cylinder(3.5, height)
    elif kind == "slide":
        part.box(width, depth, 3.5)
        part.box(1.5, 1.5, height)
    else:
        part.box(width, depth, height)
    columns = spec.get("pinsAcross", 1)
    rows = spec["pins"] // columns
    for row in range(rows):
        y = (.5 * (rows - 1) - row) * spec["pitch"]
        for col in range(columns):
            x = (col - .5 * (columns - 1)) * spec.get("span", spec["pitch"])
            if kind == "terminal":
                part.cylinder(3, RECESS, on=part.plane("Front", height), at=(x, y), reverse=True, cut=True)
                part.cylinder(sum(spec["leadWidth"]) / 2, TAIL, at=(x, y), reverse=True, merge=False)
            else:
                part.box(spec["leadWidth"], spec["leadThickness"], TAIL, at=(x, y), reverse=True, merge=False)


def make(folder, parts, drafts):
    entries = {}

    def add(name, symbol, key, package, description, words, *, value="", family="", pins=None,
            model=None, sheet=None, electrical=None):
        source = sheet or LANDS[key]
        item = bl.LibraryPart(name, symbol=symbol, value=value, family=family, description=description,
                              words=words.split(), data_sheet=source["url"])
        if sheet:
            item.fields = {"Pin reference": f"{sheet['title']}, {sheet['revision']}, p. {sheet['page']}"}
        if electrical:
            item.electrical = electrical
        mapping = pins or {}
        if key in ("SOIC-8-SN", "SOIC-14-SL"):
            footprint = item.add_footprint(limited_lands(package), package=package)
        elif not model:
            footprint = item.add_footprint(package=package, pins=mapping)
        else:
            part = bl.new_part(units="mm")
            if isinstance(model, CONNECTORS["Socket"]):
                pads = model.make(part)
            elif model == "spacer":
                pads = spacer(part)
            else:
                housing(part, model, package)
                # The header rule uses the diagonal of a square post. For a round
                # pin give it a square with the same diagonal as the pin diameter.
                layout = dict(package)
                if model == "terminal":
                    layout["leadWidth"] = [d / math.sqrt(2) for d in package["leadWidth"]]
                draft = bl.LibraryPart(name, symbol=symbol)
                base = draft.add_footprint(package=layout, pins=mapping)
                draft.save(drafts)
                pads = read(folder / "drafts/footprints" / (base + ".json"))
            path = folder / (pads["name"] + ".brep")
            part.export(str(path))
            footprint = item.add_footprint(pads, pins=mapping, model=str(path))
        if item.problems:
            raise ValueError((name, item.problems))
        item.save(parts)
        entries[name] = (footprint, key)

    populate(add)
    chips(add)
    CONNECTORS["connectors"](add, post)
    return entries


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def build(check=False):
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        root = folder / "parts"
        parts = bl.add_library(str(root), name="Basic components")
        try:
            drafts = bl.add_library(str(folder / "drafts"), name="Temporary footprints")
            try:
                entries = make(folder, parts, drafts)
            finally:
                drafts.remove()
        finally:
            parts.remove()
        for name, (footprint, key) in entries.items():
            pads = read(root / "footprints" / (footprint + ".json"))["pads"]
            verify(name, key, pads)
        # The library supplies the standard symbols. Include the new symbols
        # but leave the temporary folder's identity behind.
        verify_pins(root)
        for section in ("components", "footprints", "bodies", "symbols"):
            for file in (root / section).iterdir():
                target = LIBRARY / section / file.name
                data = file.read_bytes()
                if file.suffix == ".brep":
                    # The text writer leaves blanks at the ends of records.
                    data = b"".join(line.rstrip() + b"\n" for line in data.splitlines())
                if check:
                    if target.read_bytes().replace(b"\r\n", b"\n") != data.replace(b"\r\n", b"\n"):
                        raise ValueError(f"Out of date: {file.name}")
                else:
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(data)
        if len(entries) != 100 or set(LANDS) != {key for _, key in entries.values()}:
            raise ValueError("Missing components or unused land references")
        print(f"{len(entries)} basic components {'checked' if check else 'written'}")


if __name__ == "__main__":
    build("--check" in sys.argv)
