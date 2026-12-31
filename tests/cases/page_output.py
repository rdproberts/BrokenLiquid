"""Signals that go on on other pages, copying circuits, and pages as files."""

import os


def nets(b):
    return sorted(sorted(n.pins) for n in b.nets if len(n.pins) > 1)


def marks(page):
    return [(m["name"], m["text"]) for m in page.page_marks]


def two_pages():
    b = bl.new_board()
    page, more = b.page(1), b.add_page("Output")
    for at, on in ((60, page), (100, page), (60, more)):
        on.place("resistor", at=(100, at), value="10k")
    page.label("SDA", at="R1.1")
    page.label("SCL", at="R2.1")
    more.label("SDA", at="R3.1")
    page.wire("R1.2", "R2.2")
    return b, page, more


def case_page_marks():
    b, page, more = two_pages()
    # R3.1 is at about (92, 60) mm on an A3 page: the second field from the left, the fifth from the top.
    assert marks(page) == [("SDA", "/2.E2")] and marks(more) == [("SDA", "/1.E2")]
    there = page.page_marks[0]
    assert (there["page"], there["field"], there["at"]) == (2, "E2", b.component("R3").pins["1"])
    third = b.add_page("Third")
    third.place("resistor", at=(300, 200))
    third.label("SDA", at="R4.1")
    assert marks(page) == [("SDA", "/2.E2"), ("SDA", "+1")] and marks(more)[0] == ("SDA", "/1.E2")
    more.number = 3                                              # moved to the end, the marks go along
    assert marks(page)[0] == ("SDA", "/2.B6") and marks(more)[0] == ("SDA", "/2.B6")
    b.undo()
    assert marks(page)[0] == ("SDA", "/2.E2")
    b.save(FOLDER + "marks.blpcb")
    assert marks(bl.open(FOLDER + "marks.blpcb").page(1)) == marks(page)


def case_circuits_are_copied():
    b, page, more = two_pages()
    whole = page.copied()
    copy = page.paste(whole, by=(0, 100))                        # the same names: joined with what is there
    assert [c.reference for c in copy.components] == ["R4", "R5"] and not copy.renamed
    assert any("SDA" in n and "SCL" in n for n in copy.notes), copy.notes
    assert nets(b) == [[("R1", "1"), ("R3", "1"), ("R4", "1")], [("R1", "2"), ("R2", "2")], [("R2", "1"), ("R5", "1")], [("R4", "2"), ("R5", "2")]]
    b.undo()
    before = nets(b)
    copy = page.paste(whole, by=(0, 100), names="new", turns=1)  # it stands for itself
    assert copy.renamed == {"SDA": "SDA_2", "SCL": "SCL_2"} and not copy.notes, copy.notes
    assert nets(b) == sorted(before + [[("R4", "2"), ("R5", "2")]]) and b.net("SDA_2").pins == [("R4", "1")]
    b.undo()
    assert nets(b) == before

    # Into another board, after the first one is gone.
    one = page.copied([b.component("R1")])                       # its name comes along, the wire to R2 does not
    b.close()
    other = bl.new_board()
    for copied, count in ((whole, 2), (one, 1)):
        put = other.page(1).paste(copied, by=(0, 0) if count == 2 else (150, 0))
        assert len(put.components) == count and put.components[0].value == "10k"
    assert nets(other) == [[("R1", "1"), ("R3", "1")], [("R1", "2"), ("R2", "2")]]

    before = nets(other)
    refused(other.page(1).paste, whole, by=(0, 0), names="some")
    refused(other.page(1).paste, whole, by=(1e6, 0))
    refused(other.page(1).copied, [])
    refused(other.add_page("Empty").copied)
    refused(other.page(1).copied, [other.add_page("X").place("resistor", at=(50, 50))])
    assert nets(other) == before


def case_pages_as_files():
    b, page, more = two_pages()
    path = b.export_pages(FOLDER + "all.pdf", colour=True)
    assert [os.path.basename(f) for f in path] == ["all.pdf"]
    pdf = open(path[0], "rb").read()
    assert pdf.count(b"/Subtype /Link") >= 2 and b"/Outlines" in pdf and pdf.rstrip().endswith(b"%%EOF")
    files = b.export_pages(FOLDER + "each.svg")
    assert [os.path.basename(f) for f in files] == ["each-Page 1.svg", "each-Output.svg"]
    assert "/2.E2" in open(files[0], encoding="utf-8").read()
    for pages in ("2", 2, [2], more, [more]):
        assert [os.path.basename(f) for f in b.export_pages(FOLDER + "one.dxf", pages)] == ["one.dxf"]
        assert "/1.E2" in open(FOLDER + "one.dxf", encoding="latin-1").read()
    page.export(FOLDER + "page.png")
    page.export(FOLDER + "page.pdf")
    page.export(FOLDER + "plain.svg")
    page.export(FOLDER + "colour.svg", colour=True)
    plain, colour = (open(FOLDER + n + ".svg", encoding="utf-8").read() for n in ("plain", "colour"))
    assert "#006b2d" in colour and "#006b2d" not in plain
    for wrong in ("3", 3, 0, "2-1", [], "x", [bl.new_board().page(1)]):
        refused(b.export_pages, FOLDER + "wrong.pdf", wrong)
    refused(b.export_pages, FOLDER + "wrong.step")
    assert not os.path.exists(FOLDER + "wrong.pdf")
