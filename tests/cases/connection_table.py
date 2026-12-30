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

    circuit = FOLDER + "netlist.dat"
    with open(circuit, "w", encoding="utf8") as f:
        f.write("*PART*\nJ1 Plug\nJ2 Socket\nR1 Load\n*NET*\n*SIGNAL* Data\nJ1.1 J2.1 R1.2\n*END*\n")
    p = bl.new_electrical()
    report = p.import_wiring(circuit, preview=True)
    assert report["format"] == "signals" and report["nets"] == ["Data"] and len(report["added"]) == 3
    assert not p.wires and not p.devices
    subset = p.import_wiring(circuit, devices=["J1", "J2"], nets=["Data"])
    assert subset["added"] == ["W1"] and len(p.devices) == 2 and not p.splices
    p.undo()
    assert not p.devices
    p.import_wiring(circuit)
    assert len(p.splices) == 1 and len(p.wires) == 3
    assert len(p.import_wiring(circuit)["unchanged"]) == 3
    for suffix in ("net", "blocks", "signals", "harness", "yaml"):
        out = FOLDER + "wires." + suffix
        p.export_wiring(out)
        other = bl.new_electrical()
        other.import_wiring(out)
        assert len(other.wires) == 3 and all(row["signal"] == "Data" for row in other.wires)
    before = p.wires
    refused(p.import_wiring, circuit, nets=["Missing"])
    refused(p.export_wiring, circuit, "bad")
    assert p.wires == before
