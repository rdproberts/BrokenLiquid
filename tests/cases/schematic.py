"""The pages of a circuit: placing, turning, copying, page order and paper."""


def said(work, words):
    reason = refused(work)
    assert words in reason, reason


def case_schematic_pages():
    b = bl.new_board()
    page = b.page(1)
    r1 = page.place("resistor", at=(50, 80), reference="R1", value="10k")
    assert r1.at == (50.8, 78.74) and r1.turns == 0 and not r1.mirrored
    r2 = page.place("resistor", at=(80, 80), value="22k")
    assert r2.reference == "R2"

    # A turn and a mirror about its own place, and back.
    before = dict(r1.pins)
    r1.turn()
    assert r1.turns == 1 and r1.at == (50.8, 78.74) and r1.pins != before
    r1.turn(-1)
    assert r1.pins == before
    q1 = page.place("transistor-npn", at=(120, 80))
    pins = dict(q1.pins)
    q1.mirror()
    assert q1.mirrored and {n: (round(2 * q1.at[0] - x, 6), y) for n, (x, y) in q1.pins.items()} == {n: (round(x, 6), y) for n, (x, y) in pins.items()}
    q1.move((130, 90))
    assert q1.at == (129.54, 88.9)
    b.undo()
    assert q1.at == (119.38, 78.74)

    # An operational amplifier of two units: one component, drawn twice.
    u1 = page.place("opamp-dual", at=(60, 140))
    said(lambda: page.place(u1, at=(90, 140), unit=1), "is on")
    said(lambda: page.place(u1, at=(90, 140), unit=9), "units")
    assert page.place(u1, at=(90, 140), unit=2) == u1 and len(b.components) == 4

    # Copies get references of their own.
    copies = page.copy([r1, r2], by=(0, 30))
    assert [c.reference for c in copies] == ["R3", "R4"] and [c.value for c in copies] == ["10k", "22k"]
    assert round(copies[0].at[1] - r1.at[1], 3) == 30.48
    second = b.add_page("Output")
    assert [c.reference for c in second.copy([q1], by=(0, 0))] == ["Q2"]
    said(lambda: page.copy([r1, b.component("Q2")], by=(0, 0)), "different pages")

    # Pages: order, paper, and gone with what is on them alone.
    assert second.number == 2 and page.paper == "A3" and not page.portrait
    second.number = 1
    assert [p.name for p in b.pages] == ["Output", "Page 1"] and page.number == 2
    said(lambda: setattr(second, "number", 3), "There are 2 pages")
    second.paper, second.portrait = "A4", True
    assert (second.paper, second.portrait, page.paper) == ("A4", True, "A3")
    said(lambda: setattr(page, "paper", "Letter"), "no paper")

    b.title_block = {"Title": "Bench supply", "DrawnBy": "Contoso"}
    assert b.symbol_style == "IEC" and b.sheet_standard == "ISO"
    page.export(FOLDER + "iec.svg")
    b.symbol_style = "ANSI"
    page.export(FOLDER + "ansi.svg")
    iec, ansi = (open(FOLDER + n + ".svg", encoding="utf-8").read() for n in ("iec", "ansi"))
    assert iec != ansi and all("Bench supply" in s and "10k" in s and "2 / 2" in s for s in (iec, ansi))
    said(lambda: page.export(FOLDER + "page.txt"), ".svg")
    said(lambda: setattr(b, "symbol_style", "DIN"), "IEC")

    b.save(FOLDER + "pages.blpcb")
    b.close()
    b = bl.open(FOLDER + "pages.blpcb")
    assert (b.symbol_style, b.title_block["Title"], b.page("Output").paper, b.page(1).name) == ("ANSI", "Bench supply", "A4", "Output")
    b.page("Output").remove()
    assert len(b.pages) == 1 and "Q2" not in [c.reference for c in b.components]
    said(lambda: b.page(1).remove(), "needs a page")
    b.component("U1").remove()
    b.close()


def case_schematic_wires():
    b = bl.new_board()
    page = b.page(1)
    a = page.place("resistor", at=(40, 60))
    c = page.place("resistor", at=(130, 90))
    said(lambda: page.wire("R1.3", "R2.1"), "No pin")
    assert not b.nets
    page.wire("R1.2", "R2.1")
    assert len(b.nets) == 1 and sorted(b.nets[0].pins) == [("R1", "2"), ("R2", "1")]
    name = b.nets[0].name
    c.move((140, 100))
    assert len(b.net(name).pins) == 2
    b.undo()
    assert c.at == (129.54, 88.9)
    b.undo()
    assert not b.nets
    page.wire("R1.2", (80, 60), (80, 90), "R2.1")
    assert len(b.nets) == 1 and len(b.nets[0].pins) == 2
    refused(lambda: c.move(a.at))
    assert c.at == (129.54, 88.9)
    b.close()
