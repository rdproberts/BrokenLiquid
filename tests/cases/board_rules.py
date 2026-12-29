"""Rule values are in mm and a class belongs to the circuit."""


def case_board_rules():
    b = bl.new_board()
    page = b.page(1)
    r1 = page.place("resistor", at=(50, 80))
    r2 = page.place("resistor", at=(90, 80))
    page.wire(r1.pins["2"], r2.pins["1"])
    page.label("MID", at=r1.pins["2"])
    rules = b.rules
    assert rules.class_of("MID") == "signal"
    assert rules.get("clearance")["value"] == 0.2
    assert rules.get("track_max")["value"] is None
    assert rules.get("via_hole")["value"] == 0.3
    assert rules.get("via_diameter")["value"] == 0.6
    assert rules.get("edge")["value"] == 0.3
    rules.define_class("bus", ["M?D", "DATA*"])
    assert rules.class_of("MID") == "bus"
    rules.assign("MID", "supply")
    assert rules.class_of("MID") == "supply"
    b.undo()
    assert rules.class_of("MID") == "bus"
    rules.set({"track_width": 0.45, "via_hole": 0.35, "via_diameter": 0.8}, net_class="bus")
    rules.set({"track_width": 0.55}, layer="bottom-copper", net_class="bus")
    rules.set({"clearance": 0.7}, net_class="bus", other_class="bus")
    assert rules.get("clearance", "MID", "MID")["value"] == 0.7
    assert rules.get("track_width", "MID", layer="bottom-copper") == dict(
        value=0.55, net_class="bus", other_class="", layer="bottom-copper")
    assert b.track("MID", [(0, 0), (1, 1)])[0].width == 0.45
    assert b.track("MID", [(0, 0), (0, 1)], layer="bottom-copper")[0].width == 0.55
    assert b.track("MID", [(0, 0), (1, 0)], width=0.32)[0].width == 0.32
    via = b.via("MID", (1, 1))
    assert via.size == 0.8 and via.hole == 0.35
    rules.set({"track_width": None}, layer="bottom-copper", net_class="bus")
    assert rules.get("track_width", "MID", layer="bottom-copper")["value"] == 0.45
    file = FOLDER + "sizes.json"
    rows = rules.rows
    rules.save(file)
    assert not rules.compare(file)
    assert any(d["result"] == "stricter" for d in rules.compare("two-layer"))
    rules.load("two-layer")
    assert rules.get("track_min")["value"] == 0.1 and rules.origin["date"]
    assert rules.class_of("MID") == "bus"
    rules.load("four-layer")
    assert rules.get("clearance")["value"] == 0.09
    assert any(d["result"] == "looser" for d in rules.compare("two-layer"))
    rules.load(file)
    assert rules.rows == rows
    rules.assign("MID", "fast")
    rules.assign("MID")
    assert rules.class_of("MID") == "bus"
    for change in [{"track_max": 0.1}, {"ring": -0.1}, {"via_hole": 1.0},
                   {"edge": NAN}, {"edge": "x"}, {"bad": 0.5}, {"via_diameter": None}]:
        refused(rules.set, change)
        assert rules.rows == rows
    refused(rules.set, {"clearance": 0.35}, net_class="none")
    refused(rules.load, FOLDER + "missing.json")
    refused(rules.assign, "MID", "missing")
    refused(rules.get, "ring", "missing")
    assert rules.rows == rows
