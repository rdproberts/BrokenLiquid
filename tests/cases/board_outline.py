"""The outline of a board, its holes and its keep-outs, drawn with the functions of a part's sketches."""


def box_of(points):
    xs, ys = [p[0] for p in points], [p[1] for p in points]
    return min(xs), min(ys), max(xs), max(ys)


def case_a_rectangle_and_its_dimensions():
    b = bl.new_board()
    assert b.outline is None and b.outline_points == [] and b.holes == []
    s = b.set_rectangle(80, 50, radius=3, hole=3.2, inset=5)
    assert s.name == "Outline" and s.status == "fully defined", s.status
    assert b.outline.name == "Outline" and not b.problems, b.problems
    edge, = b.outline_points
    assert box_of(edge) == (0, 0, 80, 50)
    assert [h.name for h in b.holes] == ["H1", "H2", "H3", "H4"]
    assert [h.at for h in b.holes] == [(5, 5), (75, 5), (75, 45), (5, 45)]
    width = next(d for d in s.dimensions if abs(d.value - 80) < 1e-9)
    b.form.set_value(width.name, 100)
    assert box_of(b.outline_points[0]) == (0, 0, 100, 50)
    assert b.hole("H2").at == (95, 5)
    b.undo()
    assert box_of(b.outline_points[0]) == (0, 0, 80, 50)
    b.redo()
    assert box_of(b.outline_points[0]) == (0, 0, 100, 50)
    b.form.equations = {"Case": "90mm", width.name: "Case - 4mm"}
    assert box_of(b.outline_points[0])[2] == 86
    b.form.set_value("Case", 70)
    assert box_of(b.outline_points[0])[2] == 66
    for wrong in [(0, 10), (10, -1), (NAN, 5), (1e9, 5)]:
        refused(b.set_rectangle, *wrong)
    refused(b.set_rectangle, 20, 20, radius=11)
    refused(b.set_rectangle, 20, 20, hole=5, inset=1)
    assert box_of(b.outline_points[0])[2] == 66


def case_drawn_by_hand():
    b = bl.new_board()
    s = b.set_outline()
    assert "outline" in " ".join(b.problems).lower(), b.problems
    s.polyline([(0, 0), (40, 0), (40, 30), (0, 30)], closed=True)
    assert not b.problems, b.problems
    s.rectangle((10, 10), (20, 15))
    s.slot((25, 20), (32, 20), 2)
    s.circle((5, 25), diameter=3)
    assert len(b.outline_points) == 2 and not b.problems, b.problems
    slot = next(h for h in b.holes if h.ends[0] != h.ends[1])
    assert slot.size == 2 and slot.at == (28.5, 20)
    slot.name, slot.plated = "Tab", True
    assert b.hole("Tab").plated
    drill = next(h for h in b.holes if h != slot)
    drill.size = 3.5
    assert drill.size == 3.5 and any(abs(c.radius - 1.75) < 1e-9 for c in s.curves if c.type == "circle")
    refused(setattr, drill, "name", "Tab")
    refused(setattr, drill, "size", 0)
    refused(b.hole, "H99")
    path = saved(b, "outline.blpcb")
    again = bl.open(path)
    assert again.outline_points == b.outline_points and again.hole("Tab").plated and again.hole(drill.name).size == 3.5
    drill.remove()
    refused(lambda: drill.size)
    b.undo()
    assert drill.size == 3.5


def case_mistakes_are_told():
    b = bl.new_board()
    b.set_outline([(0, 0), (40, 0), (40, 30), (0, 30)])
    s = b.outline
    s.circle((39, 15), diameter=4)
    assert any("edge" in p for p in b.problems), b.problems
    b.undo()
    assert not b.problems
    s.line((10, 10), (20, 10))
    assert any("close" in p for p in b.problems), b.problems
    b.undo()
    b.set_outline([(0, 0), (40, 30), (40, 0), (0, 30)])
    assert any("cross" in p for p in b.problems) and b.outline_points == [], b.problems
    refused(b.set_outline, [(0, 0), (1, 1)])
    refused(b.set_outline, [(0, 0), (1, 1), (NAN, 2)])
    refused(b.set_outline, FOLDER + "missing.dxf")
    refused(b.set_outline, 5)


def case_from_somewhere_else():
    part = bl.new_part()
    part.box(60, 40, 5)
    b = bl.new_board()
    b.set_outline(max(part.faces(normal="+Z"), key=lambda f: f.area))
    x0, y0, x1, y1 = box_of(b.outline_points[0])
    same(sorted([x1 - x0, y1 - y0]), [40, 60])
    pin = bl.new_part()
    pin.cylinder(10, 5)
    assert "flat" in refused(b.set_outline, pin.faces(type="cylinder")[0])
    drawn = part.sketch()
    drawn.circle((0, 0), diameter=50)
    drawn.circle((0, 0), diameter=10)
    b.set_outline(drawn)
    same(box_of(b.outline_points[0]), (-25, -25, 25, 25))
    assert b.holes[0].size == 10
    path = FOLDER + "round.dxf"
    drawn.export(path)
    other = bl.new_board()
    other.set_outline(path)
    same(box_of(other.outline_points[0]), (-25, -25, 25, 25))
    # Drawn in the part afterwards, it is another sketch: the board has a copy.
    drawn.circle((0, 0), diameter=60)
    same(box_of(b.outline_points[0]), (-25, -25, 25, 25))


def case_keep_outs():
    b = bl.new_board()
    b.set_rectangle(80, 50)
    k = b.add_keep_out([(10, 10), (20, 10), (20, 20), (10, 20)], name="Antenna", parts=False)
    low = b.add_keep_out([(30, 10), (60, 10), (60, 40), (30, 40)], name="Cover", tracks=False, vias=False, areas=False, side="top", height=2.5)
    assert b.keep_outs == [k, low] and k.name == "Antenna" and k.side == "both" and low.side == "top" and low.height == 2.5
    assert not k.parts and k.tracks and not low.tracks and low.parts
    assert box_of(low.outline) == (30, 10, 60, 40)
    refused(setattr, low, "height", -1)
    refused(setattr, low, "side", "left")
    low.sketch.circle((45, 25), diameter=6)          # free inside
    assert not b.problems, b.problems
    k.name = "Aerial"
    assert k.sketch.name == "Aerial"
    b.save(FOLDER + "keep-outs.blpcb")
    again = bl.open(FOLDER + "keep-outs.blpcb")
    assert [(x.name, x.side, x.height, x.outline) for x in again.keep_outs] == [(x.name, x.side, x.height, x.outline) for x in b.keep_outs]
    k.remove()
    assert b.keep_outs == [low]
    refused(lambda: k.sketch)
    b.undo()
    assert k.sketch.name == "Aerial"


def case_the_edge_moves_and_parts_stay():
    b = bl.new_board()
    page = b.page(1)
    page.place("resistor", at=(50, 80))
    b.add_footprint({"name": "0603", "pads": [
        {"number": "1", "shape": "rectangle", "at": [-0.8, 0], "size": [0.8, 0.9]},
        {"number": "2", "shape": "rectangle", "at": [0.8, 0], "size": [0.8, 0.9]}]})
    b.component("R1").footprint = "0603"
    part = b.place("R1", at=(70, 20))
    b.set_rectangle(80, 50)
    assert b.outside == [] and not b.problems, b.problems
    width = next(d for d in b.outline.dimensions if abs(d.value - 80) < 1e-9)
    b.form.set_value(width.name, 70)
    assert b.placement("R1").at == (70, 20)
    assert len(b.outside) == 1 and "R1" in b.outside[0] and b.outside[0] in b.problems, b.outside
    b.undo()
    assert b.outside == []
