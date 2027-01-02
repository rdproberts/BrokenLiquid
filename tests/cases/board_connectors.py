"""The connectors of a board, as connection points of an assembly and as the pins of a device in a wiring project."""

HEADER = {"name": "Header 2", "kind": "header", "pins": 2, "pitch": 2.54, "leadWidth": 0.64, "bodyAcross": 2.5, "bodyAlong": 5.0, "height": 8.5}


def controller(name):
    """Two headers of two pins: J1 with VIN and GND, J2 with OUT and GND."""
    b = bl.new_board()
    page, marks = b.page(1), {}
    plug = bl.LibraryPart("Plug", symbol="connector-02")
    plug.add_footprint(package=HEADER)
    for i, (reference, nets) in enumerate({"J1": ("VIN", "GND"), "J2": ("OUT", "GND")}.items()):
        page.place(plug, at=(50 + 60 * i, 100), reference=reference)
        for pin, net in enumerate(nets, 1):
            marks[f"{reference}.{pin}"] = page.label(net, at=f"{reference}.{pin}")
    b.set_rectangle(40, 30)
    b.place("J1", at=(10, 15))
    b.place("J2", at=(30, 15))
    b.save(FOLDER + name)
    return b, marks


def signals(b):
    return {f"{c['reference']}.{p['number']}": p["signal"] for c in b.connectors for p in c["pins"]}


def case_connectors():
    b, _ = controller("connectors.blpcb")
    assert signals(b) == {"J1.1": "VIN", "J1.2": "GND", "J2.1": "OUT", "J2.2": "GND"}, b.connectors
    assert [c["out"] for c in b.connectors] == ["up", "up"]
    b.set_connector("J1", "-X")
    assert b.connectors[0]["out"] == "-X"
    b.place("J1", at=(10, 15), angle=90)                    # it turns with its part
    assert b.connectors[0]["out"] == "-Y", b.connectors[0]
    b.set_connector("J1", False)
    assert [c["reference"] for c in b.connectors] == ["J2"]
    b.set_connector("J1", None)
    assert b.connectors[0]["out"] == "up"
    b.undo()
    assert len(b.connectors) == 1
    assert "+X" in refused(lambda: b.set_connector("J2", "sideways"))
    assert "no part called" in refused(lambda: b.set_connector("J9", "up"))


def case_wiring():
    b, marks = controller("main.blpcb")
    p = bl.new_electrical()
    first = p.add_board(b)
    p.add_board(FOLDER + "main.blpcb", tag="SPARE")
    assert [d["tag"] for d in p.devices] == ["A1", "SPARE"]
    assert p.devices[0]["board"].endswith("main.blpcb")
    assert {x["number"]: x["signal"] for x in p.pins if x["device"] == first} == signals(b)
    p.connect("A1.J1.1", "SPARE.J1.1", wire="W1")
    p.connect("A1.J1.2", "SPARE.J1.2", wire="W2")
    assert p.board_changes == [] and p.board_problems == {}
    p.save(FOLDER + "main.blelec")

    # Another revision: the supply comes in on the other pin.
    marks["J1.1"].rename("GND", join=True)
    marks["J1.2"].rename("VIN")
    b.save()
    changes = p.board_changes
    assert len(changes) == 4, changes                       # two pins on each of the two
    assert {c["kind"] for c in changes} == {"signal"}
    assert {w for c in changes for w in c["wires"]} == {"W1", "W2"}
    one, = [c for c in changes if c["device"] == first and c["number"] == "J1.1"]
    assert (one["before"], one["now"], one["wires"]) == ("VIN", "GND", ["W1"]), one
    assert "A1.J1.1" in one["text"]
    assert p.update_boards([first]) and len(p.board_changes) == 2
    assert p.update_boards() and p.board_changes == [] and not p.update_boards()
    p.undo()
    assert len(p.board_changes) == 2
    assert "holds no circuit board" in refused(lambda: p.add_board(saved(block()[0], "plain.blpart")))


def case_from_a_file():
    path = FOLDER + "plugs.board_pcb"
    with open(path, "w") as f:
        f.write("""(board_pcb (version 20240108) (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "GND") (net 2 "/SDA") (net 3 "Net-(J1-Pad3)")
  (gr_rect (start 0 0) (end 40 20) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "Header_Vertical" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
    (pad "1" thru_hole circle (at 0 0) (size 1.8 1.8) (drill 1) (layers "*.Cu") (net 1 "GND") (pinfunction "Ground"))
    (pad "2" thru_hole circle (at 2.54 0) (size 1.8 1.8) (drill 1) (layers "*.Cu") (net 2 "/SDA"))
    (pad "3" thru_hole circle (at 5.08 0) (size 1.8 1.8) (drill 1) (layers "*.Cu") (net 3 "Net-(J1-Pad3)")))
)""")
    part = bl.new_part()
    board = part.board_from_file(path)
    j1, = board.board_connectors
    assert [(x["number"], x["name"], x["signal"]) for x in j1["pins"]] == [("1", "Ground", "GND"), ("2", "", "SDA"), ("3", "", "")], j1
    assert j1["out"] == "up"
    board.set_board_connector("J1", "+X")
    assert board.board_connectors[0]["out"] == "+X"
    board.set_board_connector("J1", False)
    assert board.board_connectors == []
    part.undo()
    p = bl.new_electrical()
    p.add_board(saved(part, "trial.blpart"))
    assert [x["number"] for x in p.pins] == ["J1.1", "J1.2", "J1.3"]
    assert "J1.9" in refused(lambda: p.connect("A1.J1.9", "M1.1"))
