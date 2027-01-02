"""Wiring diagram positions belong to the project. Export uses all its pages."""


def case_wiring_diagram():
    p = bl.new_electrical()
    wire = p.connect("A.1", "B.1", wire="W10", colour="GNYE", size=0.75)
    first = p.wiring_diagram()
    assert first["pages"] == 1 and len(first["items"]) == 5
    pin = next(i for i in first["items"] if i["kind"] == "pin")
    side = "right" if pin["side"] == "left" else "left"
    p.move_in_diagram(pin["id"], side=side)
    p.move_in_diagram(wire, row=10)
    p.connect("A.1", "B.2", wire="W20")
    layout = {i["id"]: i for i in p.wiring_diagram()["items"]}
    assert layout[pin["id"]]["side"] == side and layout[wire]["row"] == 10
    assert any(i["new"] and i["name"] == "W20" for i in layout.values())
    p.undo()
    assert len(p.wires) == 1
    p.redo()
    refused(p.move_in_diagram, wire, row=1000)
    refused(p.wiring_diagram, FOLDER + "invalid.blpart")
    path = saved(p, "diagram.blelec")
    again = bl.open(path)
    assert {i["id"]: i for i in again.wiring_diagram()["items"]} == layout
    assert not any(i["new"] for i in again.wiring_diagram(review=True)["items"])
    for suffix in ("pdf", "svg", "dxf"):
        files = again.wiring_diagram(FOLDER + "sheet." + suffix)["files"]
        assert len(files) == 1 and files[0].endswith(suffix)
