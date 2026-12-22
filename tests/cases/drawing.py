def sheet():
    part, _ = block()
    saved(part, "block.blpart")
    d = bl.new_drawing()
    return d, d.view(part, "Front", at=(100, 100))


def case_what_is_placed_is_on_the_sheet():
    d, view = sheet()
    refused(d.note, "n", (NAN, 50))
    refused(d.note, "n", (50, 50), height=INF)
    refused(setattr, view, "position", (INF, 50))
    for scale in (INF, NAN, 1e300, 1e-300, 0, -1):
        refused(setattr, d, "scale", scale)
    bl.open(saved(d, "sheet.bldraw"))


def case_sheets_have_their_own_names():
    d, _ = sheet()
    d.add_sheet("Details")
    refused(d.add_sheet, "Details")
    assert d.sheets.count("Details") == 1
