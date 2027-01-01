"""Components of a library: made, saved, found, placed."""


def said(work, words):
    reason = refused(work)
    assert words in reason, reason


def case_library():
    os.environ["APPDATA"] = os.environ["XDG_CONFIG_HOME"] = FOLDER  # not the library of whoever runs this
    team = bl.add_library(FOLDER + "team", name="Team parts")
    assert team.name == "Team parts" and team.parts == [] and not team.read_only and team in bl.libraries()

    r = bl.LibraryPart("Resistor 0603 1%", symbol="resistor", family="resistance", description="Thick film",
                       fields={"Tolerance": "1%"}, words=["chip"], numbers=[("Contoso", "CR0603")])
    assert r.problems == ["It has no footprint: it can be drawn, but not put on a board."]
    assert r.add_footprint(package={"name": "0603", "kind": "chip", "span": [1.5, 1.7], "foot": [0.1, 0.5], "leadWidth": [0.7, 0.9],
                                    "height": [0.35, 0.55]}) == "0603"
    assert r.problems == [] and r.footprints == ["0603"] and r.symbol == "resistor"
    assert r.save(team) == team and team.parts == ["Resistor 0603 1%"]
    assert os.path.exists(FOLDER + "team/footprints/0603.json")
    assert r.check() == [] and team.check() == []
    assert bl.LibraryPart("Empty").check()[0]["area"] == "component"

    ldo = bl.LibraryPart("LDO 3.3 V", symbol="regulator", value="LDO33", data_sheet="https://example.com/ldo.pdf")
    ldo.add_footprint(package={"name": "SOT-223", "kind": "small-outline", "pins": 4, "pitch": 2.3, "span": [6.7, 7.3], "foot": [0.75, 1.15],
                               "leadWidth": [0.6, 0.84], "bodyAcross": [3.3, 3.7], "bodyAlong": [6.3, 6.7], "height": 1.8, "tab": [2.9, 3.15]})
    assert ldo.problems == ["On SOT-223 these pads belong to no pin: 4."]
    ldo.add_footprint(package={"name": "SOT-223", "kind": "small-outline", "pins": 4, "pitch": 2.3, "span": [6.7, 7.3], "foot": [0.75, 1.15],
                               "leadWidth": [0.6, 0.84], "bodyAcross": [3.3, 3.7], "bodyAlong": [6.3, 6.7], "height": 1.8, "tab": [2.9, 3.15]},
                      pins={"2": ["2", "4"]})
    assert ldo.problems == [] and ldo.built == ""
    ldo.save(team)

    # Found by value and size, by maker, and placed with the value that was asked for.
    found = [p for p in bl.find_parts("10k 0603") if p.name == "Resistor 0603 1%"]
    assert len(found) == 1 and bl.find_parts("contoso cr0603")[0].name == r.name
    b = bl.new_board()
    page = b.page(1)
    r1 = page.place(found[0], at=(50, 80))
    r2 = page.place(team.part("Resistor 0603 1%"), at=(80, 80), value="4k7", reference="R9")
    u1 = page.place(bl.library_part("LDO 3.3 V"), at=(120, 80), turns=1)
    assert (r1.reference, r1.value, r1.footprint, r1.part, r1.part_number) == ("R1", "10k", "0603", "Resistor 0603 1%", "")  # a maker's number of a family is no number yet
    assert (r2.reference, r2.value) == ("R9", "4k7") and (u1.value, u1.fields) == ("LDO33", {})
    assert r1.fields == {"Tolerance": "1%"}
    page.label("GND", at=u1.pins["2"])
    pads = {p.number: p.net for p in b.place(u1.reference, at=(20, 20)).pads}
    assert pads["2"] == pads["4"] == "GND", pads
    b.save(FOLDER + "with parts.blpcb")

    # What the library changes does not change the board, and the other way round.
    again = team.part("Resistor 0603 1%")
    again.description = "Thin film"
    again.words = ["precision"]
    again.save(team)
    assert bl.library_part("Resistor 0603 1%").description == "Thin film" and bl.find_parts("precision 0603")[0].name == again.name
    assert all(issue["part"] != r.name for issue in b.library_check())
    change, = b.library_changes()
    assert change["name"] == r.name and change["references"] == ["R1", "R9"]
    assert any(d["before"] == "Thick film" and d["after"] == "Thin film" for d in change["differences"])
    said(lambda: b.save_to_library(r.name, team), "different component")
    said(lambda: b.update_from_library(["missing"]), "Cannot update")
    assert b.update_from_library([r.name]) == 1 and b.library_changes() == []
    assert not b.save_to_library(r.name, team)
    b.undo()
    assert page.place(again, at=(50, 120), value="1k").part == "Resistor 0603 1% (2)"
    team.delete("LDO 3.3 V")
    assert team.parts == ["Resistor 0603 1%"]

    said(lambda: bl.LibraryPart("x", symbol="nothing"), "no symbol")
    said(lambda: bl.LibraryPart("x", family="taste"), "family")
    said(lambda: bl.LibraryPart(" "), "name")
    said(lambda: r.add_footprint(), "package")
    said(lambda: r.add_footprint(package={"name": "x", "kind": "cube"}), "cube")
    said(lambda: page.place(again, at=(0, 0), footprint="0805"), "0805")
    said(lambda: page.place(bl.LibraryPart("bare"), at=(0, 0)), "no symbol")
    said(lambda: team.part("LDO 3.3 V"), "LDO")
    said(lambda: bl.library_part("no such part"), "no such part")
    program = [x for x in bl.libraries() if x.read_only][0]
    said(lambda: r.save(program), "own library")
    # Import is a preview. Only save writes to a library.
    symbol = FOLDER + "probe.board_sym"
    foot = FOLDER + "probe.board_mod"
    with open(symbol, "w") as f:
        f.write('(symbol Probe (property Reference TP) (property Source "Drawn here") '
                '(property Footprint Pad) (pin passive line (at 0 0 90) (length 2.54) (name Test) (number 1)))')
    with open(foot, "w") as f:
        f.write('(footprint Pad (pad 1 smd circle (at 0 0) (size 2 2) (layers F.Cu F.Mask)))')
    probe, = bl.import_parts([symbol, foot])
    assert probe.fields["Source"] == "Drawn here" and probe.omitted == []
    assert probe.library_checks and "Probe" not in team.parts
    probe.save(team)
    placed = page.place(team.part("Probe"), at=(120, 80))
    assert placed.reference == "TP1" and placed.footprint == "Pad"
    assert bl.import_parts(symbol)[0].omitted
    with open(foot, "w") as f:
        f.write("(footprint")
    said(lambda: bl.import_parts(foot), "bracket")

    team.remove()
    assert team not in bl.libraries() and os.path.exists(FOLDER + "team/library.json")
    said(lambda: team.parts, "list")
