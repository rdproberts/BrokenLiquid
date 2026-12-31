def wiring_assembly(folder):
    import brokenliquid as bl
    a = bl.new_assembly()
    for tag, direction, x in (("J1", "X", 0), ("J2", "-X", 110)):
        plug = bl.new_part()
        plug.box(8, 48, 10)
        side = 4 if x == 0 else -4
        plug.connection_point((side, -18, 5), direction, last=(side, 18, 5),
                              per_row=10, name="Contacts", pins=[f"P{i+1}" for i in range(10)])
        plug.save(folder + tag + ".blpart")
        a.insert(plug, at=(x, 0, 0), fixed=True)
        plug.close()
    a.save(folder + "Bench.blasm")
    e = bl.new_electrical(a)
    for i in range(1, 11):
        e.connect(f"J1.{i}", f"J2.{i}", wire=f"W{i}", type="UL 1007 24 AWG",
                  colour=("RD", "GN", "BU")[i % 3], cable="C1" if i < 3 else "",
                  harness="Left" if i <= 5 else "Right" if i <= 9 else "")
    e.bind_device("J1")
    assert e.bind_devices() == []
    return a, e


def case_harness():
    a, e = wiring_assembly(FOLDER)
    assert len(e.unrouted) == 10
    refused(lambda: e.harness("Missing", ["bad"]))
    first = e.harness("Left")
    assert len(e.unrouted) == 5
    e.save_report("Cut list", "wires", columns=["Wire", "Length"], filter="Harness=Left")
    assert e.report("Cut list")[1:] == [[f"W{i}", "105.00 mm"] for i in range(1, 6)]
    first.close()
    assert e.report("Cut list")[1] == ["W1", "105.00 mm"]
    first = bl.open(FOLDER + "Left.blpart")
    second = e.harness("Right")
    assert e.unrouted == ["W10"]
    assert sorted(r["part_number"] for r in a.bom()) == ["J1", "J2", "Left", "Right"]
    assert e.harness_current(first)
    parts = first.harness_items
    assert sum(r["count"] for r in parts if r["kind"] == "Terminal") == 10
    assert sum(r["count"] for r in parts if r["kind"] == "Connector") == 2
    # 102 mm between pins, 2% default slack, rounded up to the next mm.
    assert [r["length_mm"] for r in parts if r["kind"] == "Cable"] == [105]
    assert sum(r["count"] for r in parts if r["kind"] == "Wire") == 3
    # Select a table wire by number, leaving the other pin pairs alone.
    guide = [((30, -18, 5), (80, -18, 5), 5)]
    preview = first.route_along(guide, wires=["W1"], preview=True)
    assert len(preview["notes"]) == 4
    assert [w["wire"] for w in preview["wires"] if w["paths"]] == ["W1"]
    assert first.route_along(guide, wires=["W1"]) == preview
    assert e.harness_current(first)
    first.undo()
    # Wires that follow paths stay on them when others leave the harness or come to it.
    first.route_along([((30, -18, 5), (80, -18, 5), 8)], rules={"W2": "locked"})
    before = first.route_along(preview=True)
    change = FOLDER + "members.csv"
    for harness, left in (("Right", 4), ("Left", 5)):  # away, and back
        with open(change, "w", encoding="utf8") as f:
            f.write(f"Wire,Harness\nW5,{harness}\n")
        e.import_connections(change)
        assert not e.harness_current(first)
        e.update_harness(first)
        assert e.harness_current(first)
        now = first.route_along(preview=True)
        assert len(now["wires"]) == left
        assert {w["wire"]: w["paths"] for w in now["wires"]} == {
            w["wire"]: w["paths"] for w in before["wires"] if left == 5 or w["wire"] != "W5"}, now
    e.undo(), e.undo()
    first.undo(), first.undo(), first.undo()
    e.undo()
    assert len(a.components) == 3 and len(e.unrouted) == 5
    a.redo()
    assert len(a.components) == 4 and len(e.unrouted) == 1
    path = FOLDER + "reassign.csv"
    with open(path, "w", encoding="utf8") as f:
        f.write("Wire,Harness,Colour\nW4,Right,RD\n")
    e.import_connections(path)
    assert not e.harness_current(first) and not e.harness_current(second)
    assert all(not row[1] for row in e.report("Cut list")[1:])
    assert e.unrouted == ["W4", "W10"]
    e.update_harness(first)
    assert e.harness_current(first)
    first.undo()
    assert not e.harness_current(first)
    first.redo()
    e.update_harness(second)
    assert e.unrouted == ["W10"]
    assert sum(r["count"] for r in first.harness_items if r["kind"] == "Terminal") == 8
    left = first.features[0]
    run = left.route_segments[2]
    with open(path, "w", encoding="utf8") as f:
        f.write("Wire,Type,Colour\nW3,UL 1007 20 AWG,BU\n")
    e.import_connections(path)
    assert not e.harness_current(first)
    e.update_harness(first)
    assert left.route_segments[2]["id"] == run["id"]
    assert left.route_segments[2]["diameter"] > run["diameter"]
    assert any("20 AWG BU" in item["name"] for item in first.harness_items)
    with open(path, "w", encoding="utf8") as f:
        f.write("Wire,To\nW3,J2.6\n")
    e.import_connections(path)
    assert not e.harness_current(first) and e.unrouted == ["W3", "W10"]
    e.update_harness(first)
    assert e.unrouted == ["W10"]
    assert left.route_segments[2]["length"] > run["length"]
    assert left.route_nodes[5]["pin"] == "6"
    # Replace a plug with the same pin names but different numbers.
    replacement = bl.new_part()
    replacement.box(8, 48, 10)
    replacement.connection_point((-4, -18, 5), "-X", last=(-4, 18, 5),
                                 per_row=10, name="Contacts", first_number=21,
                                 pins=[f"P{i+1}" for i in range(10)])
    replacement.save(FOLDER + "Spare.blpart")
    matches = a.components[1].replace_connector(replacement)
    assert matches
    e.update_harness(first)
    assert e.harness_current(first)
    a.undo()
    replacement.close()
    e.update_harness(first)
    first.save()
    second.save()
    parts = first.harness_items
    e.save(FOLDER + "Harness.blelec")
    a.save()
    second.close()
    first.close()
    e.close()
    a.close()
    part = bl.open(FOLDER + "Left.blpart")
    assert part.harness_items == parts
    again = bl.open(FOLDER + "Harness.blelec")
    assert again.harness_current(part)
    reopened = bl.open(FOLDER + "Bench.blasm")
    assert again.unrouted == ["W10"]
    assert len(reopened.bom()) == 4
    again.close()
    reopened.close()
    part.close()
