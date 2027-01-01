"""A controller in an open-front printed housing. All trial dimensions are in mm."""
from pathlib import Path
import brokenliquid as bl

window = globals().get("WINDOW", False)


def near(a, b):
    assert abs(a - b) < 0.001, (a, b)


def revision(path, second):
    width = 62 if second else 60
    holes = [(6, -6), (54, -34)]
    if second:
        holes.append((45, -6))
    places = [("J1", 18 if second else 14, -18, 8, 5, 11),
              ("J2", 46, -20, 6, 4, 10), ("U1", 32, -25, 7, 7, 2)]
    if not second:
        places.append(("R1", 32, -10, 3, 1, 1))
    if path.suffix == ".board_pcb":
        text = ['(board_pcb (version 20240108) (general (thickness 1.6))',
                f'(gr_rect (start 0 0) (end {width} 40) (layer Edge.Cuts))', '(net 1 "Signal")']
        for i, (x, y) in enumerate(holes, 1):
            text.append(f'(footprint MountingHole (layer F.Cu) (at {x} {-y}) (property Reference H{i}) '
                        '(pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu")))')
        for ref, x, y, w, d, h in places:
            text.append(f'(footprint Trial{ref} (layer F.Cu) (at {x} {-y}) (property Reference {ref}) '
                        f'(pad 1 smd rect (at 0 0) (size {w} {d}) (layers F.Cu) (net 1 Signal)))')
        path.write_text("\n".join(text) + ")", encoding="utf-8")
        return
    plate = bl.new_part()
    if path.suffix == ".emn":
        b = plate.board([(1, 0, -40), (2, width, -40), (3, width, 0), (4, 0, 0)], 1.6,
                        holes=[(f"H{i}", x, y, 3) for i, (x, y) in enumerate(holes, 1)],
                        placements=[dict(reference=r, value=r, at=(x, y), height=h,
                                         box=((-w/2, -d/2), (w/2, d/2))) for r, x, y, w, d, h in places])
        limit = plate.sketch(on=max(plate.faces(normal="+Z"), key=lambda f: f.area))
        limit.rectangle((22, -6), (26, -3))
        b.add_board_area(limit, "height", height=4)
        b.export_idf(str(path))
    else:
        plate.box(width, 40, 1.6, at=(width/2, -20))
        for xy in holes:
            plate.cylinder(3, 2, at=xy, cut=True)
        prefix = "B" if second else "A"
        plate.save(str(path.with_name(prefix + "Plate.blpart")))
        source = bl.new_assembly()
        source.insert(plate)
        for r, x, y, w, d, h in places:
            item = bl.new_part()
            item.box(w, d, h)
            item.save(str(path.with_name(prefix + r + ".blpart")))
            source.insert(item, at=(x, y, 1.6), fixed=True).name = r
        source.export(str(path))
        source.close()
    plate.close()


def controller(kind):
    folder = Path(FOLDER) / kind
    folder.mkdir()
    path = folder / ("Controller." + kind)
    revision(path, False)
    housing = bl.new_part()
    housing.box(72, 50, 20, at=(30, -20))
    housing.shell(housing.faces(normal="+Y"), 2)
    housing.save(str(folder / "Housing.blpart"))
    case = bl.new_assembly()
    if window:
        bl.run_command("board.insert")
        card, = case.components
    else:
        card = case.insert_board(str(path), heights={"TrialJ1": 11, "TrialJ2": 10, "TrialR1": 1},
                                 output=str(folder / "Card.blpart"))
    assert card.fixed and len(card.board_parts) == 4, card.board_parts
    if kind == "emn":
        assert card.board_part.features[0].board_areas[0]["height"] == 4
    owner = case.insert(housing, at=(0, 0, -9), fixed=True)
    if globals().get("LESSON"):
        revision(folder / "RevisionB.board_pcb", True)
        case.save(str(folder / "Controller.blasm"))
        housing.activate()
        bl.run_command("view.fit")
        return
    edit = case.edit_part(owner)
    wall = max(housing.faces(normal="+Z"), key=lambda f: f.center[2])
    before = housing.volume
    windows = housing.openings(card, ["J1", "J2"], wall=wall, clearance=0.5)
    near(before - housing.volume, 2 * (9 * 6 + 7 * 5))
    edit.finish()
    if window:
        housing.activate()
        bl.run_command("board.bosses")
        posts = housing.features[-1]
    else:
        edit = case.edit_part(owner)
        posts = housing.bosses_on(card)
        edit.finish()
    # The post touches the underside. A locating pin and a gauge mate to
    # the plate, a hole and the connector that moves.
    case.rebuild()
    pin = bl.new_part()
    pin.cylinder(2, 3)
    pin.save(str(folder / "Pin.blpart"))
    hole = min(card.faces(radius=1.5), key=lambda f: f.center[0])
    peg = case.insert(pin, at=(6, -6, 1.6))
    case.mate("concentric", hole, peg.faces(type="cylinder")[0])
    case.mate("coincident", card.board_faces("top")[0], peg.faces(normal="-Z")[0])
    block = bl.new_part()
    block.box(2, 2, 2)
    block.save(str(folder / "Gauge.blpart"))
    gauge = case.insert(block, at=(19, -18, 13))
    case.mate("coincident", card.board_faces("J1", normal="+X")[0], gauge.faces(normal="-X")[0])

    def check(x):
        case.rebuild()
        assert len(case.mates) == 3 and all(m.state == "ok" for m in case.mates), [
            (m.state, m.message) for m in case.mates]
        assert windows.state == posts.state == "ok", (windows.message, posts.message)
        assert len(posts.board_places) == 2 and not any(p["missing"] for p in posts.board_places)
        for p in posts.board_places:
            near(p["at"][2], 9)
        openings = {p["name"]: p["at"] for p in windows.board_places}
        near(openings["J1"][0], x)
        near(openings["J2"][0], 46)
        near(card.board_faces("J1", normal="+Z")[0].center[0], x)
        near(peg.position[0], 6)
        near(gauge.position[0], x + 5)
        hits = case.interference(clearance=0.2, components=owner)
        assert hits and all(r["volume"] < 1e-6 for r in hits), hits

    check(14)
    revision(path, True)
    changes = card.changes()
    assert "J1 moved 4 mm" in changes and "Outline changed" in changes, changes
    assert any("R1" in line and "removed" in line for line in changes), changes
    assert any("added" in line for line in changes), changes
    check(14)
    if window:
        card.board_part.activate()
        bl.run_command("board.reload")
        # Refresh the other document tabs before checking the linked component.
        bl.run_command("view.fit")
    else:
        assert card.reload() == changes
    assert len(card.board_parts) == 3
    check(18)
    part = card.board_part
    out = str(folder / "Revised.dxf")
    if window:
        part.activate()
        bl.run_command("board.outline")
    else:
        part.export_board_outline(part.features[0], out)
    proof = bl.new_part()
    curves = proof.sketch("Front").import_dxf(out)
    lines = [c for c in curves if c.type == "line"]
    lengths = [40, 40, 62, 62]
    if kind == "emn":
        lengths = [3, 3, 4, 4] + lengths  # Height-limit rectangle on its own layer.
    assert len(lines) == len(lengths), [c.length for c in lines]
    for measured, target in zip(sorted(c.length for c in lines), lengths):
        near(measured, target)
    circles = [c for c in curves if c.type == "circle"]
    assert len(circles) == 3
    for c, xy in zip(sorted(circles, key=lambda c: c.center.xy), [(6, -6), (45, -6), (54, -34)]):
        near(c.radius, 1.5)
        for actual, expected in zip(c.center.xy, xy):
            near(actual, expected)
    proof.close()
    part.save()
    housing.save()
    case.save(str(folder / "Controller.blasm"))
    case.activate()
    if window:
        bl.run_command("view.fit")
    print(kind, "3 mates, 2 openings, 2 bosses, DXF 62 x 40 mm with 3 drills")


if globals().get("LESSON"):
    controller("board_pcb")
else:
    for format_name in ([WINDOW] if window else ["board_pcb", "emn", "step"]):
        controller(format_name)
