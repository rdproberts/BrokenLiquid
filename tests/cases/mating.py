"""A socket on a circuit and its plug on a cable."""


def case_mating():
    import shutil

    os.environ["APPDATA"] = os.environ["XDG_CONFIG_HOME"] = FOLDER
    library = bl.add_library(FOLDER + "store", name="Connectors")
    for kind, number, other, beside in (("socket", "J74", "P74", False), ("plug", "P74", "J74", True)):
        p = bl.new_part()
        p.box(12, 8, 6)
        path = FOLDER + "store/" + kind + ".blpart"
        if beside:
            p.save(path)
            with open(path, "rb") as f:
                original = f.read()
        point = p.connection_point((-2, 0, 6), "Z", up="Y", per_row=2, last=(2, 0, 6), separate=beside)
        p.electrical = dict(kind=kind, maker="Field", number=number, series="Bay", mating_number=other,
                            description="Test pair", wire_sizes=["22 AWG"], terminals=["T5"], accessories=["Boot"],
                            point=point, pins=[dict(name="Return", signal="GND"), "Sense"], separate=beside)
        expected = p.electrical
        assert expected["pins"][0] == dict(number="1", name="Return", signal="GND")
        refused(setattr, p, "electrical", dict(kind="bad"))
        assert p.electrical == expected
        p.undo()
        assert "maker" not in p.electrical
        p.redo()
        if not beside:
            p.save(path)
        p.close()
        if beside:
            with open(path, "rb") as f:
                assert f.read() == original
        p = bl.open(path)
        assert p.electrical == expected, (kind, p.electrical, expected)
        if kind == "socket":
            symbol = bl.symbol_from_pins("Socket", [(1, "Return"), (2, "Sense")])
            entry = bl.LibraryPart("Panel socket", symbol=symbol)
            entry.add_footprint(package={"name": "Contacts", "kind": "chip", "span": [4.5, 4.7],
                                         "foot": [0.3, 0.6], "leadWidth": [0.7, 0.9], "height": [0.35, 0.55]})
        else:
            entry = bl.LibraryPart("Flying plug")
        entry.electrical = p.electrical
        entry.part_file = kind + ".blpart"
        entry.save(library)
        p.close()

    assert bl.find_parts("Bay plug")[0].name == "Flying plug"
    library.remove()
    shutil.copytree(FOLDER + "store", FOLDER + "second")
    library = bl.add_library(FOLDER + "second")
    socket = library.part("Panel socket")
    plug = library.part("Flying plug")
    assert socket.electrical["mating_number"] == plug.electrical["number"]
    board = bl.new_board()
    j = board.page(1).place(socket, at=(50, 80))
    assert j.part_number == "J74"
    assert len(board.place(j.reference, at=(10, 12)).pads) == 2
    a = bl.new_assembly()
    base = a.insert(os.path.join(library.folder, socket.part_file), at=(10, 20, 30))
    flying = a.insert(os.path.join(library.folder, plug.part_file), at=(80, 0, 5))
    flying.rotate("X", 41)
    start = flying.position
    refused(a.plug, base, flying)
    assert not a.mates
    m = a.plug(flying, base)
    assert m.state == "ok" and m.contacts == [("1", "1"), ("2", "2")], m.contacts
    same(flying.position, (10, 20, 42))
    a.undo()
    same(flying.position, start)
    assert not a.mates
    a.redo()
    refused(a.plug, flying, base)
    assert [(r["maker"], r["part_number"]) for r in a.bom()] == [("Field", "J74"), ("Field", "P74")]
    a.save(FOLDER + "mated.blasm")
    a.close()
    a = bl.open(FOLDER + "mated.blasm")
    assert a.mates[0].contacts == [("1", "1"), ("2", "2")]
    flying = a.components[1]
    a.unplug(flying)
    assert not a.mates
    flying.position = start
    same(flying.position, start)

    # A real cable run after unplugging. The device tags differ from the files.
    flying.position = (10, 20, 142)
    a.save(FOLDER + "free.blasm")
    e = bl.new_electrical(a)
    e.add_device("X1", part_number="P74")
    e.add_device("X2", part_number="J74")
    e.connect("X1.1", "X2.1", wire="W1", type="UL 1007 24 AWG", harness="Lead")
    assert e.bind_devices() == []
    lead = e.harness("Lead")
    saved = lead.path
    lead.close()
    lead = bl.open(saved)
    assert sorted((r["maker"], r["name"]) for r in lead.harness_items if r["kind"] == "Connector") == [
        ("Field", "J74"), ("Field", "P74")]
    library.remove()


def case_other_stock():
    os.environ["APPDATA"] = os.environ["XDG_CONFIG_HOME"] = FOLDER
    store = bl.add_library(FOLDER + "stock", name="Loose parts")
    for kind in ("terminal", "cable"):
        part = bl.LibraryPart("Field " + kind)
        part.electrical = dict(kind=kind, maker="Field", number="T" if kind == "terminal" else "C")
        part.save(store)
        assert store.part(part.name).electrical == part.electrical
        assert bl.find_parts(kind + " Field")[0].name == part.name
    store.remove()
