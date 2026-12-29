def case_pin_list():
    os.environ["APPDATA"] = os.environ["XDG_CONFIG_HOME"] = FOLDER  # not the libraries of whoever runs this
    pins = [(1, "VCC", "power"), ("2-9", "D", "input"), (10, "GND", "ground")]
    chip = bl.symbol_from_pins("Port", pins)
    assert chip["name"] == "Port"
    rows = chip["units"][0]["pins"]
    assert len(rows) == 10
    assert rows[0]["side"] == "top" and rows[-1]["side"] == "bottom"
    board = bl.new_board()
    page = board.add_page()
    component = page.place(chip, (50.8, 50.8))
    assert len(component.pins) == 10
    assert len(page.place("Port", (127, 50.8)).pins) == 10
    # Another symbol of that name leaves the one that is there alone.
    other = page.place(bl.symbol_from_pins("Port", [(1, "A")]), (200, 50.8))
    assert len(other.pins) == 1 and len(component.pins) == 10
    refused(page.place, dict(chip, units=[]), (0, 0))
    refused(page.place, chip, (0, 0), unit=2)
    refused(page.place, 7, (0, 0))
    part = bl.LibraryPart("Port chip", symbol=chip)
    team = bl.add_library(FOLDER + "symbols", name="Symbols")
    part.save(team)
    assert len(page.place(team.part("Port chip"), (200, 127)).pins) == 10
    pins.append(dict(number="11", name="Q", kind="output", unit="B"))
    assert len(bl.symbol_from_pins("Port", pins)["units"]) == 2
    refused(bl.symbol_from_pins, "Bad", pins + [(1, "D0")])
    refused(bl.symbol_from_pins, "Bad", [])
