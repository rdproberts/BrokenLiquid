"""Fit a component to pads from the measured ends of a saved connector."""


def case_model_footprint():
    os.environ["APPDATA"] = os.environ["XDG_CONFIG_HOME"] = FOLDER
    path = FOLDER + "connector.blpart"

    def make(pitch):
        p = bl.new_part()
        p.box(14, 4, 2, reverse=True)
        for i in range(4):
            p.box(.64, .64, 4, at=(i * pitch - 4, 0), merge=False)
        p.connection_point((-4, 0, 4), "Z", up="Y", per_row=4, last=(3 * pitch - 4, 0, 4))
        p.save(path)
        p.close()

    make(2.54)
    model = bl.model_pins(path)
    group = next(g for g in model["groups"] if len(g["ends"]) == 4 and model["ends"][g["ends"][0]]["out"][2] > .99)
    picks = list(zip(group["ends"], group["numbers"]))
    fp = bl.Footprint("Header")
    fp.from_model(path, picks)
    assert not fp.problems, fp.problems
    assert len(fp.pin_clearances) == 4
    pads = fp.drawing["pads"]
    for i, pad in enumerate(pads):
        same(pad["at"], [i * 2.54, 0], .01)
    saved = fp.drawing
    refused(fp.mount_model, path, [picks[0], picks[0]])
    assert saved == fp.drawing
    fp.mount_model(path, picks)
    assert fp.detached and not fp.problems
    assert fp.undo() and fp.drawing == saved

    entry = bl.LibraryPart("Header", symbol=bl.symbol_from_pins("Block", [(i, "J" + str(i)) for i in range(1, 5)]))
    entry.add_footprint(fp)
    assert not entry.problems, entry.problems
    lib = bl.add_library(FOLDER + "store", name="Test")
    entry.save(lib)
    board = bl.new_board()
    fp.apply_to(board)
    board.undo()
    board.page(1).place(lib.part("Header"), at=(20, 20))
    board.save(FOLDER + "mounted.blpcb")
    make(2.8)
    assert any("moved" in line for line in fp.refresh_model())
    assert fp.drawing == saved
    assert fp.refresh_model(apply=True)
    same(fp.drawing["pads"][3]["at"], [8.4, 0], .01)
    assert fp.undo() and fp.drawing == saved
