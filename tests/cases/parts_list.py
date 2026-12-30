"""References by rule, components in several pieces, and the parts list."""

import csv


def case_parts_numbering():
    b = bl.new_board()
    page = b.page(1)
    r1, r2, r3 = (page.place("resistor", at=(x, 100), value="10k") for x in (150, 100, 50))
    mains = page.place("connector-04", at=(50, 150), reference="MAINS")
    assert [r.reference for r in (r1, r2, r3)] == ["R1", "R2", "R3"]
    page.wire("R1.1", "R2.2")
    nets = [sorted(n.pins) for n in b.nets]
    assert nets == [[("R1", "1"), ("R2", "2")]]

    # A preview changes nothing.
    changes = b.number_components(preview=True)
    assert [(c, old, new) for c, old, new in changes] == [(r3, "R3", "R1"), (r1, "R1", "R3")]
    assert r1.reference == "R1" and not b.doubled_references
    r1.locked = True
    assert [(old, new) for _, old, new in b.number_components()] == [("R3", "R2"), ("R2", "R3")]
    assert [r.reference for r in (r1, r2, r3, mains)] == ["R1", "R3", "R2", "MAINS"]
    assert [sorted(n.pins) for n in b.nets] == [[("R1", "1"), ("R3", "2")]]
    b.undo()
    assert [r.reference for r in (r1, r2, r3)] == ["R1", "R2", "R3"]
    b.redo()

    # Only the new ones, and each page from its own start.
    r3.reference = "R1"
    assert b.doubled_references == ["R1"]
    second = b.add_page("Output")
    r4 = second.place("resistor", at=(50, 100))
    assert r4.reference == "R2"
    b.number_components(new_only=True, page_starts={"Output": 40})
    assert [r.reference for r in (r1, r2, r3, r4)] == ["R1", "R3", "R101", "R40"] and not b.doubled_references
    assert second.place("resistor", at=(90, 100)).reference == "R41"
    b.number_components(page_starts=True)
    assert r2.reference == "R102"
    b.number_components(order="columns", first=5)
    assert (r3.reference, r2.reference, r1.reference) == ("R5", "R6", "R1")
    assert "rows" in refused(lambda: b.number_components(order="up"))
    assert "start with" in refused(lambda: b.number_components(first=-1))
    assert "no page Input" in refused(lambda: b.number_components(page_starts={"Input": 5}))


def case_parts_pieces():
    b = bl.new_board()
    page = b.page(1)
    u1 = page.place("gate-nand-quad", at=(50, 100))
    assert page.place(u1, at=(100, 100)) == u1  # the next free piece
    names = [name for _, name, _ in u1.units]
    assert names == ["U1A", "U1B", "U1C", "U1D", "U1E Supply"], names
    assert [on.name if on else None for *_, on in u1.units] == ["Page 1", "Page 1", None, None, None]
    pins = dict(u1.pins)
    u1.swap(1, u1, 2)
    assert u1.pins != pins and sorted(u1.pins.values()) == sorted(pins.values())
    u1.swap(2, u1, 3)
    assert [on is not None for *_, on in u1.units] == [True, False, True, False, False]
    assert "different pins" in refused(lambda: u1.swap(1, u1, 5))
    assert "Neither" in refused(lambda: u1.swap(2, u1, 4))
    page.place(u1, at=(50, 150), unit=5)
    for x in (150, 200):
        page.place(u1, at=(x, 150))
    assert "placed" in refused(lambda: page.place(u1, at=(250, 150)))

    # Two chips, one of which nothing is left of.
    u2 = page.place("gate-nand-quad", at=(50, 50))
    u1.remove()
    u1 = page.place("gate-nand-quad", at=(100, 50))
    u1.swap(1, u2, 2)
    assert [c.reference for c in b.components] == ["U2"] and len([1 for *_, on in u2.units if on]) == 2

    # The supply pins of a controller apart from the others.
    chip = bl.symbol_from_pins("Controller", [(1, "VDD", "power"), (2, "IN", "in"), (3, "OUT", "out"), (4, "GND", "ground")], supply_apart=True)
    u3 = page.place(chip, at=(150, 50))
    assert [name for _, name, _ in u3.units] == ["U1A", "U1B Supply"] and sorted(u3.pins) == ["2", "3"]
    page.place(u3, at=(200, 50))
    assert sorted(u3.pins) == ["1", "2", "3", "4"]


def case_parts_list():
    b = bl.new_board()
    page = b.page(1)
    caps = [page.place("capacitor", at=(30 + 20 * i, 200), value=v) for i, v in enumerate(["100n", "0.1 µF", "0.1uF", "10u"])]
    r1 = page.place("resistor", at=(30, 150), value="4k7")
    r2 = page.place("resistor", at=(60, 150), value="100R")
    r2.do_not_fit = True
    rows = b.parts_list()
    assert [(r["references"], r["quantity"], r["value"], r["do_not_fit"]) for r in rows] == [
        (["C1", "C2", "C3"], 3, "100n", False), (["C4"], 1, "10u", False), (["R1"], 1, "4k7", False), (["R2"], 1, "100R", True)], rows
    assert rows[0]["components"] == caps[:3]
    assert len(b.parts_list(grouped=False)) == 6

    # All of a row at once, as one step.
    b.set_parts(rows[0]["components"], part_number="CT-100N", maker="Contoso", alternatives=[("FK-100N", "Fabrikam"), "NW-1"], fields={"Voltage": "16 V"})
    assert all(c.part_number == "CT-100N" and c.fields == {"Maker": "Contoso", "Voltage": "16 V"} for c in caps[:3])
    assert caps[1].value == "0.1 µF" and caps[1].alternatives == [("FK-100N", "Fabrikam"), ("NW-1", "")]
    assert b.parts_list()[0]["alternatives"] == "FK-100N (Fabrikam); NW-1"
    b.undo()
    assert not caps[0].part_number and not caps[0].alternatives
    b.redo()
    assert "no footprint" in refused(lambda: b.set_parts(caps[0], footprint="0402"))
    assert "not colour" in refused(lambda: b.set_parts(caps[0], colour="red"))
    r1.part_number = "CT-100N"
    assert "CT-100N" in b.parts_list_problems()[0]
    r1.set_field("Tolerance", "=1%")
    r1.set_field("tolerance", "=5%")
    assert r1.fields == {"Tolerance": "=5%"}

    # The file is for spreadsheets, which must not run what stands in it.
    b.parts_columns = ["References", "quantity", "Part number", "Tolerance"]
    assert b.parts_columns == ["references", "quantity", "part_number", "Tolerance"]
    b.export_parts_list(FOLDER + "parts.csv")
    with open(FOLDER + "parts.csv", encoding="utf-8-sig", newline="") as file:
        table = list(csv.reader(file))
    assert table == [["References", "Quantity", "Part number", "Tolerance", "Do not fit"], ["C1, C2, C3", "3", "CT-100N", "", ""],
                     ["C4", "1", "", "", ""], ["R1", "1", "CT-100N", "'=5%", ""], ["R2", "1", "", "", "Do not fit"]], table
    b.list_not_fitted = False
    b.export_parts_list(FOLDER + "bought.csv", columns=["value", "quantity"])
    with open(FOLDER + "bought.csv", encoding="utf-8-sig", newline="") as file:
        assert list(csv.reader(file)) == [["Value", "Quantity"], ["100n", "3"], ["10u", "1"], ["4k7", "1"]]

    # On the page, and back from a file.
    assert page.place_parts_list(at=(200, 250)) == 0
    page.export(FOLDER + "parts.svg")
    drawn = open(FOLDER + "parts.svg", encoding="utf-8").read()
    assert "PART NUMBER" in drawn and "C1, C2, C3" in drawn, drawn[:500]
    b.save(FOLDER + "parts.blpcb")
    again = bl.open(FOLDER + "parts.blpcb")
    assert again.parts_columns == b.parts_columns and not again.list_not_fitted
    assert [r["references"] for r in again.parts_list()] == [["C1", "C2", "C3"], ["C4"], ["R1"]]
    page.remove_parts_list()
    page.export(FOLDER + "parts.svg")
    assert "PART NUMBER" not in open(FOLDER + "parts.svg", encoding="utf-8").read()
