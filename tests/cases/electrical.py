def case_wiring_project():
    a = bl.new_assembly()
    refused(bl.new_electrical, a)
    assert bl.active() == a
    a.save(FOLDER + "frame.blasm")
    d = bl.new_electrical(a)
    assert isinstance(d, bl.Electrical) and d.assembly_path.endswith("frame.blasm")
    assert not d.assembly_problem
    j = d.add_device("J1", "Header")
    one = d.add_pin(j, "1", "Supply", "power-input")
    two = d.add_pin(d.add_device(), "2", kind="passive")
    refused(d.add_device, "J1")
    refused(d.add_pin, j, "1")
    refused(d.add_pin, j, "3", kind="unknown")
    refused(d.add_wire, one, j)
    assert len(d.devices) == len(d.pins) == 2 and not d.wires
    w = d.add_wire(one, two, "24")
    assert len(d.signals) == 1
    d.undo()
    assert len(d.signals) == 2
    d.redo()
    d.name_signal(one, "Supply")
    assert d.signals[0]["name"] == "Supply" and d.signals[0]["wires"] == [w]
    assert d.wires[0]["from"] == one and d.wires[0]["to"] == two
    assert d.pins[0]["kind"] == "power-input"
    branch = d.add_wire(d.add_splice("S1"), one)
    d.add_cable("C1", [w, branch])
    d.add_harness("Supply", [w, branch])
    refused(d.add_cable, "C2", [w])
    assert [s["tag"] for s in d.splices] == ["S1"] and d.wires[1]["from"] == d.splices[0]["id"]
    assert d.cables[0]["tag"] == "C1" and d.cables[0]["cores"] == [w, branch]
    assert d.harnesses[0]["name"] == "Supply" and d.harnesses[0]["wires"] == [w, branch]
    expected = d.devices, d.pins, d.wires, d.signals, d.splices, d.cables, d.harnesses
    path = FOLDER + "supply.blelec"
    for plain in (True, False):
        d.save(path, text=plain)
        assert not d.modified
        d.close()
        d = bl.open(path)
        assert expected == (d.devices, d.pins, d.wires, d.signals, d.splices, d.cables, d.harnesses)
        assert not d.assembly_problem and d.assembly_path.endswith("frame.blasm")
    d.link_assembly(None)
    assert not d.assembly_path
    d.link_assembly(a.path)
    assert d.assembly_path.endswith("frame.blasm")
    assert not bl.new_electrical().assembly_path
