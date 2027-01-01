def case_arrange_harness():
    part = bl.new_part()
    first = part.connection_point((0, 0, 0), "X", name="J1")
    last = part.connection_point((140, 0, 0), "-X", name="J2")
    part.route(first, last, "UL 1007 24 AWG")
    saved(part, "test-loom.blpart")
    d = bl.new_drawing()
    for style in ("true", "compact"):
        v = d.harness_view(part, style=style, at=(200, 150), single=True)
        line, = v.harness_runs
        start, end = line["parent"], line["child"]
        def node(which):
            return next(n for n in v.harness_nodes if n["id"] == which)
        x, y = node(start)["at"]
        v.arrange_harness("move", end, at=(x + 65, y))
        same(v.harness_runs[0]["drawn"], 140 if style == "true" else 65)
        v.arrange_harness("turn", line["id"], angle=31)
        dx, dy = node(end)["at"]
        same(math.degrees(math.atan2(dy - y, dx - x)), 30)
        v.arrange_harness("rotate", end, angle=87)
        same(node(end)["angle"], 90)
        d.undo()
        same(node(end)["angle"], 0)
        d.redo()
        same(node(end)["angle"], 90)
        v.arrange_harness("bend", line["id"], angle=-30, fraction=.4)
        assert line["id"] + "/leg" in v.harness_lines
        dimension, = v.dimension_harness(start, end, tolerance=1.5)
        same(dimension.value, 140)
        assert "1.5" in dimension.text, dimension.text
        d.undo()
        assert not v.dimensions
        d.redo()
        same(v.dimensions[0].value, 140)
        refused(v.arrange_harness, "move", end, at=(NAN, 30))
        refused(v.arrange_harness, "bend", line["id"], angle=180)
        refused(v.dimension_harness, start, start)
        refused(v.dimension_harness, tolerance=-2)
        assert len(v.dimensions) == 1
    path = saved(d, "arrangement.bldraw")
    d.close()
    again = bl.open(path)
    for v in again.views:
        assert any(n["angle"] == 90 for n in v.harness_nodes)
        assert any(name.endswith("/leg") for name in v.harness_lines)
        same(v.dimensions[0].value, 140)
        v.arrange_harness("again")
        assert all(n["angle"] == 0 for n in v.harness_nodes)
        assert not any(name.endswith("/leg") for name in v.harness_lines)
        assert v.dimension_harness() == []  # it has its dimension
        refused(v.dimension_harness, *(n["id"] for n in v.harness_nodes))
        same(v.dimensions[0].value, 140)


def case_clip_added_after_dimension():
    part = bl.new_part()
    first = part.connection_point((0, 0, 0), "X", name="J1")
    last = part.connection_point((140, 0, 0), "-X", name="J2")
    clip = part.clip_point((80, 12, 0), "X", name="Keeper")
    w = "UL 1007 24 AWG"
    run = part.route(first, last, w)
    path = saved(part, "clip-change.blpart")
    d = bl.new_drawing()
    v = d.harness_view(part, at=(200, 150))
    line, = v.harness_runs
    v.arrange_harness("rotate", line["child"], angle=45)
    between, = v.dimension_harness(line["parent"], line["child"])
    same(between.value, 140)
    part.route(first, last, w, through=[clip], replace=run)
    part.save(path)
    d.rebuild()
    assert between.state == "ok", between.message
    same(between.value, run.route_length)
    assert between.value > 140
    assert any(n["angle"] == 45 for n in v.harness_nodes)
    assert any(n["kind"] == "clip" for n in v.harness_nodes)
    lengths = v.dimension_harness(overall=False)
    assert len(lengths) == 2
    same(sum(m.value for m in lengths), run.route_length)
