"""Names of nets: labels, supplies, "not connected" marks and buses, and another name everywhere at once."""


def nets(b):
    return sorted(tuple(sorted(n.pins)) for n in b.nets)


def saved(b, name):
    b.save(FOLDER + name)
    return bl.open(FOLDER + name)


def case_labels_and_their_reach():
    b = bl.new_board()
    page, more = b.page(1), b.add_page("Two")
    r = [page.place("resistor", at=(50, 60 + 20 * i)) for i in range(3)]
    s = [more.place("resistor", at=(50, 60 + 20 * i)) for i in range(2)]
    here = page.label("SDA", at="R1.2", everywhere=False)
    assert (here.kind, here.text, here.everywhere, here.at) == ("label", "SDA", False, r[0].pins["2"])
    own = here.net
    assert own.endswith("/SDA")                                          # called by its page
    page.label("SDA", at="R2.2", everywhere=False)
    more.label("SDA", at="R4.2", everywhere=False)
    assert sorted(b.net(own).pins) == [("R1", "2"), ("R2", "2")]         # the other page has one of its own
    here.everywhere = True                                               # this one holds everywhere now, and so does its wire's
    assert sorted(b.net("SDA").pins) == [("R1", "2"), ("R2", "2")]
    # On one page a name is one net: one for all pages takes the page's own along, and that is not done in silence.
    assert "SDA" in refused(more.label, "SDA", at="R5.2")
    more.label("SDA", at="R5.2", join=True)
    assert sorted(b.net("SDA").pins) == [("R1", "2"), ("R2", "2"), ("R4", "2"), ("R5", "2")]
    kept = b.net("SDA").id

    # Two nets that have names are not joined in silence, and nothing is changed then.
    page.label("SCL", at="R3.2")
    before = nets(b)
    assert "SCL" in refused(page.label, "SDA", at="R3.2") and nets(b) == before
    for wrong in "", " ", "D[0..", "A}":
        refused(page.label, wrong, at="R3.1")
    assert nets(b) == before
    both = page.label("SDA", at="R3.2", join=True)
    assert len(b.net("SCL").pins) == 5 and any("SDA" in p and "SCL" in p for p in b.problems)
    both.remove()
    assert nets(b) == before and not b.problems                          # parted again; one of the two is a new net now
    b.undo()
    b.undo()
    assert nets(b) == before and b.net("SDA").id == kept                 # undone, both are the nets they were

    # Dragged off its wire a name leaves the net; back again it is the same.
    here.move((150, 150))
    assert here.net is None and ("R1", "2") in b.open_pins
    b.undo()
    assert nets(b) == before and here.net == "SDA"
    assert nets(saved(b, "reach.blpcb")) == before

    # A wire that gets its name as it is drawn.
    page.wire("R1.1", (20, r[0].pins["1"][1]), label="LED")
    assert b.net("LED").pins == [("R1", "1")]
    refused(page.wire, "R2.1", (20, r[1].pins["1"][1]), label="D[0..3]")
    assert ("R2", "1") in b.open_pins


def case_supplies_and_marks():
    b = bl.new_board()
    page = b.page(1)
    page.place("resistor", at=(50, 60))
    page.place("resistor", at=(50, 90))
    page.place("resistor", at=(50, 120))
    five = page.supply("+5V", at="R1.1")
    page.supply("+5V", at="R2.1")
    page.supply("GND", at="R1.2")                                        # the ground symbol by itself
    assert five.kind == "supply" and five.everywhere and sorted(b.net("+5V").pins) == [("R1", "1"), ("R2", "1")]
    page.supply("+3V3", at="R1.1")                                       # no other net has that name: one more for this one
    assert "+3V3" in b.problems[0] and sorted(b.net("+3V3").pins) == [("R1", "1"), ("R2", "1")]
    b.undo()
    page.supply("+3V3", at="R3.1")
    refused(page.supply, "+3V3", at="R1.1")                              # now there is one, and this would join the two
    refused(page.supply, "D[0..3]", at=(100, 100))
    refused(page.supply, "X", at=(100, 100), symbol="resistor")

    mark = page.no_connect("R2.2")
    assert mark.kind == "not connected" and ("R2", "2") not in b.open_pins
    refused(page.no_connect, "R1.1")
    refused(page.no_connect, (150, 150))
    page.wire("R2.2", (120, b.component("R2").pins["2"][1]), label="OUT")
    assert any("Pin 2 of R2" in p for p in b.problems), b.problems              # marked, and connected all the same
    mark.remove()
    assert not b.problems and len(page.marks) == 5

    own = {"name": "rail", "title": "Rail", "supply": True, "units": [{
        "pins": [{"number": "1", "at": [0, 0], "side": "bottom", "length": 2.54}], "iec": [{"line": [[-2, 2.54], [2, 2.54]]}],
        "fields": [{"name": "value", "at": [0, 3]}]}]}
    page.supply("+48V", at=(100, 50), symbol=own)
    page.supply("+48V", at=(110, 50), symbol="rail")                     # the design has it now

    usual = bl.supplies()
    assert ("GND", "ground") in usual and set(k for _, k in usual) <= set(bl.supply_symbols())
    try:
        bl.set_supplies([("+1V8", "supply"), ("0V", "ground")])
        assert bl.supplies() == [("+1V8", "supply"), ("0V", "ground")]
        page.supply("0V", at=(100, 80))
        refused(bl.set_supplies, [("X", "no such symbol")])
        refused(bl.set_supplies, [("", "supply")])
        assert len(bl.supplies()) == 2
    finally:
        bl.set_supplies(None)
    assert bl.supplies() == usual


def case_buses():
    assert bl.bus_signals("D[0..3]") == ["D0", "D1", "D2", "D3"] and bl.bus_signals("D[3..0]") == ["D3", "D2", "D1", "D0"]
    assert bl.bus_signals("I2C{SDA SCL}") == ["I2C.SDA", "I2C.SCL"] and bl.bus_signals("RESET") == ["RESET"]
    b = bl.new_board()
    page = b.page(1)
    left = page.place("connector-08", at=(200, 100))
    right = page.place("connector-04", at=(200, 160))
    bus = page.bus((150, 60), (150, 180), name="D[0..7]")
    assert bus.kind == "bus" and bus.net is None and b.nets == []        # nothing is on it, so there is no net yet
    rows = page.join_bus(bus, left, start="1")
    assert rows == [(f"D{i}", str(i + 1), "") for i in range(8)]
    # Four pins and eight signals: those that are asked for, the other way round.
    rows = page.join_bus("D[0..7]", right, pins=[1, 2, 3, 4], signals=["D0", "D1", "D2", "D3"], reverse=True)
    assert [r[:2] for r in rows] == [("D0", "4"), ("D1", "3"), ("D2", "2"), ("D3", "1")]
    assert sorted(b.net("D1").pins) == [("J1", "2"), ("J2", "3")] and len(b.nets) == 8 and not b.problems
    b.undo()
    assert b.net("D1").pins == [("J1", "2")]
    b.redo()
    before = nets(b)
    assert nets(saved(b, "bus.blpcb")) == before
    refused(page.join_bus, "Q[0..7]", left, start=1)
    refused(page.join_bus, bus, left, start=99)
    refused(page.join_bus, bus, left)
    refused(page.bus, (10, 10), (10, 50), name="CLK")
    assert nets(b) == before

    # Another stem for all of them. Every net stays the one it was.
    ids = {n.name: n.id for n in b.nets}
    assert len(b.rename_bus("D[0..7]", "Q", preview=True)) > 8 and "D0" in ids and b.net("D0")
    b.rename_bus("D[0..7]", "Q")
    assert {n.name.replace("Q", "D"): n.id for n in b.nets} == ids and bus.text == "Q[0..7]" and nets(b) == before
    refused(b.rename_bus, "Q[0..7]", "D[0..3]")
    b.undo()
    assert bus.text == "D[0..7]" and {n.name: n.id for n in b.nets} == ids


def case_rename_net():
    b = bl.new_board()
    page, more = b.page(1), b.add_page("Two")
    for i in range(3):
        page.place("resistor", at=(50, 60 + 20 * i))
        more.place("resistor", at=(50, 60 + 20 * i))
    page.wire("R1.2", "R3.1")
    page.label("SDA", at="R1.2")
    more.label("SDA", at="R2.2")
    page.label("SCL", at="R5.2")
    b.track("SDA", [(0, 0), (10, 0)])
    b.rules.define_class("bus", ["SD*"])
    kept, before = b.net("SDA").id, nets(b)
    tracks = [t.net for t in b.tracks]

    plan = b.rename_net("SDA", "DATA", preview=True)
    assert [(p, k, was, now) for p, k, was, now in plan] == [(page.name, "label", "SDA", "DATA"), ("Two", "label", "SDA", "DATA")]
    assert b.net("SDA").id == kept
    assert b.rename_net("SDA", "DATA") == plan
    assert b.net("DATA").id == kept and nets(b) == before and b.rules.class_of("DATA") == "bus"
    assert tracks == ["SDA"] == [t.net for t in b.tracks]     # the board calls it so until it is brought up to date
    assert [d.text for d in b.update_from_schematic() if d.applied] == ["The net SDA is called DATA now"]
    assert [t.net for t in b.tracks] == ["DATA"]
    b.undo()
    b.undo()
    assert b.net("SDA").id == kept and nets(b) == before

    assert "SCL" in refused(b.rename_net, "SDA", "SCL")
    refused(b.rename_net, "SDA", "D[0..7]")
    refused(b.rename_net, "nothing", "X")
    assert nets(b) == before
    b.rename_net("SDA", "SCL", join=True)
    assert ("R5", "2") in b.net("SCL").pins and ("R1", "2") in b.net("SCL").pins
    b.undo()

    # One that nobody named gets a label.
    page.wire("R1.1", (20, b.component("R1").pins["1"][1]))
    name = next(n.name for n in b.nets if n.pins == [("R1", "1")])
    assert b.rename_net(name, "IN")[0][1] == "new label"
    assert b.net("IN").pins == [("R1", "1")]
