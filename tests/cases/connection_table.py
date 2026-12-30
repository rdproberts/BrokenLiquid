def case_table():
    project = bl.new_electrical()
    a = project.connect("J1.3", "M1.U", wire="W1", colour="red", size="0,75", cable="C1", core="A", harness="H")
    b = project.connect("J1.3", "M1.V", wire=2, colour="BU")
    assert a != b and len(project.pins) == 3
    assert project.wires[0]["from"] == project.wires[1]["from"]
    assert project.wires[0]["size"] == "0.75 mm²"
    refused(project.connect, "J5.2", "M2.1", wire="W1")
    refused(project.connect, "J5.2", "M2.1", colour="something")
    assert len(project.devices) == 2
    path = FOLDER + "rows.csv"
    project.export_connections(path)
    d = bl.new_electrical()
    preview = d.import_connections(path, preview=True)
    assert not d.wires and preview["added"] == ["W1", "2"]
    assert d.import_connections(path) == preview
    assert d.import_connections(path)["unchanged"] == ["W1", "2"]
    assert d.wires[0]["core"] == "A" and d.wires[0]["harness"] == "H"
    d.undo()
    assert not d.wires and not d.devices
    d.redo()
    old = d.wires
    with open(path, "w", encoding="utf8") as f:
        f.write("Wire,Colour\nW1,green\n2,BU\n")
    changes = d.import_connections(path)
    assert changes["changed"] == ["W1"] and changes["unchanged"] == ["2"]
    assert d.wires[0]["id"] == old[0]["id"] and d.wires[0]["colour"] == "GN"
    d.undo()
    assert d.wires == old
    with open(path, "w", encoding="utf8") as f:
        f.write("Wire,Colour\nW1,rainbows\n")
    refused(d.import_connections, path)
    assert d.wires == old
    refused(d.delete_wires, ["W1", "W9"])
    d.delete_wires(["w1"])
    assert [row["number"] for row in d.wires] == ["2"]
    d.undo()
    assert d.wires == old
