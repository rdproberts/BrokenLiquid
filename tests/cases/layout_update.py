"""The layout follows the circuit: what is different, and an update of all of it or of some lines."""

PADS = {"name": "0603", "pads": [
    {"number": "1", "shape": "rectangle", "at": [-0.8, 0], "size": [0.8, 0.9]},
    {"number": "2", "shape": "rectangle", "at": [0.8, 0], "size": [0.8, 0.9]}]}
LARGE = {"name": "1206", "pads": [
    {"number": "1", "shape": "rectangle", "at": [-1.5, 2], "size": [1.2, 1.7]},
    {"number": "2", "shape": "rectangle", "at": [1.5, 2], "size": [1.2, 1.7]}]}


def row(labels=None):
    """R1, R2 and R3 on the nets IN, MID, LAST and OUT, 10 mm apart on the board, with a track for MID and LAST."""
    b = bl.new_board()
    page = b.page(1)
    b.add_footprint(PADS)
    b.add_footprint(LARGE)
    parts = [page.place("resistor", at=(50, 60 + 20 * i), footprint="0603") for i in range(3)]
    names = ["IN", "MID", "LAST", "OUT"]
    for i, part in enumerate(parts):
        for name, pin in ((names[i], "1"), (names[i + 1], "2")):
            label = page.label(name, at=part.pins[pin])
            if labels is not None:
                labels[part.reference, pin] = label
        b.place(part.reference, at=(10 * i, 0))
    b.track("MID", [(0.8, 0), (9.2, 0)])
    b.track("LAST", [(10.8, 0), (19.2, 0)])
    assert b.compare_with_schematic() == []
    return b, page, parts


def kinds(b):
    return [d.kind for d in b.compare_with_schematic()]


def case_all_at_once():
    b, page, parts = row()
    parts[0].value = "4k7"
    parts[1].footprint = "1206"
    new = page.place("resistor", at=(50, 200), footprint="0603")
    page.label("OUT", at=new.pins["1"])
    parts[2].remove()
    found = b.compare_with_schematic()
    assert [d.kind for d in found] == ["new", "gone", "footprint", "value"]
    assert found[0].reference == new.reference and found[1].reference == "R3"
    assert (found[2].before, found[2].now) == ("0603", "1206") and "4k7" in found[3].text
    assert not any(d.applied for d in found) and all(d.ready == "yes" for d in found)
    # Nothing has happened on the board.
    assert [p.reference for p in b.placements] == ["R1", "R2", "R3"] and b.waiting == [new.reference]
    assert b.placement("R3").at == (20, 0) and len(b.tracks) == 2 and kinds(b) == ["new", "gone", "footprint", "value"]

    # Closed and opened again it still waits.
    name = new.reference
    b.save(FOLDER + "waits.blpcb")
    b.close()
    b = bl.open(FOLDER + "waits.blpcb")
    assert [d.text for d in b.compare_with_schematic()] == [d.text for d in found]
    assert [p.reference for p in b.placements] == ["R1", "R2", "R3"] and b.waiting == [name]

    done = b.update_from_schematic(tracks="take")
    assert [d.text for d in done] == [d.text for d in found] and all(d.applied for d in done)
    assert b.compare_with_schematic() == [] and b.waiting == []
    assert sorted(p.reference for p in b.placements) == sorted(["R1", "R2", name])
    assert b.placement("R2").at == (10, 0) and [p.at for p in b.placement("R2").pads] == [(8.5, 2), (11.5, 2)]
    assert b.placement(name).at[0] > 12
    # The track to R3 is gone. The one to R2 goes on to where its pad is now.
    assert sorted((t.net, t.start, t.end) for t in b.tracks) == [("MID", (0.8, 0), (9.2, 0)), ("MID", (9.2, 0), (8.5, 2))]
    assert b.open_connections == []
    b.undo()
    assert kinds(b) == ["new", "gone", "footprint", "value"] and len(b.tracks) == 2
    b.redo()
    assert b.compare_with_schematic() == []


def case_line_by_line():
    b, page, parts = row()
    parts[0].value, parts[1].value = "1k", "2k"
    one, two = b.compare_with_schematic()
    done = b.update_from_schematic([two])
    assert [d.applied for d in done] == [False, True]
    assert [d.text for d in b.compare_with_schematic()] == [one.text]
    assert "not different any more" in refused(b.update_from_schematic, [two])
    refused(b.update_from_schematic, tracks="leave")
    assert [d.text for d in b.compare_with_schematic()] == [one.text]
    assert b.update_from_schematic([])[0].applied is False

    # Without a footprint a part cannot be placed, and says so.
    page.place("resistor", at=(50, 200))
    odd = [d for d in b.compare_with_schematic() if d.kind == "new"]
    assert [d.ready for d in odd] == ["no"] and "footprint" in refused(b.update_from_schematic, odd)


def case_numbers_and_names():
    b, page, parts = row()
    b.placement("R1").locked = True
    parts[0].reference = "R10"
    b.rename_net("MID", "CLOCK")
    assert kinds(b) == ["reference", "net name"]
    # The board calls them what it did, and both names find them.
    assert b.placement("R1") == b.placement("R10") and b.placement("R10").reference == "R1"
    assert [t.net for t in b.tracks] == ["LAST", "MID"] or [t.net for t in b.tracks] == ["MID", "LAST"]
    b.update_from_schematic()
    assert b.placement("R10").at == (0, 0) and b.placement("R10").reference == "R10"
    assert sorted(t.net for t in b.tracks) == ["CLOCK", "LAST"]
    parts[0].remove()
    gone = b.compare_with_schematic()
    assert [d.kind for d in gone] == ["gone"] and gone[0].locked
    assert not b.update_from_schematic()[0].applied and b.placement("R10").at == (0, 0)
    assert b.update_from_schematic(gone)[0].applied
    refused(b.placement, "R10")


def case_nets_joined_and_parted():
    labels = {}
    b, page, parts = row(labels)
    middle = labels["R2", "1"]
    label = page.label("MID", at=parts[1].pins["2"], join=True)          # right through R2
    found = b.compare_with_schematic()
    # Of two names the first in the alphabet holds: the pins that were on MID go to LAST.
    assert [d.kind for d in found] == ["pins"] and sorted(found[0].pins) == [("R1", "2"), ("R2", "1")]
    assert (found[0].before, found[0].now) == ("MID", "LAST")
    label.remove()
    assert b.compare_with_schematic() == []                              # parted again it is what it was, also on the board
    assert sorted(t.net for t in b.tracks) == ["LAST", "MID"]

    # The two ends of a track are on two nets now. It stays, and is told of until somebody cuts it.
    middle.rename("FAR")
    done = b.update_from_schematic()
    assert [(d.kind, d.applied, d.ready) for d in done] == [("pins", True, "yes"), ("copper", False, "no")]
    assert "FAR and MID" in done[1].text and sorted(done[1].pins) == [("R1", "2"), ("R2", "1")]
    assert len(b.tracks) == 2 and kinds(b) == ["copper"]
    next(t for t in b.tracks if t.net == "MID").remove()
    assert b.compare_with_schematic() == []
