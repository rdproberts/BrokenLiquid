def case_a_renamed_variable_keeps_its_cells():
    part, _ = block(100, 20, 5)
    part.equations = {"n": "4mm", "Box1.Height": "n"}
    part.add_configuration("s", {"n": "30mm"})
    part.active_configuration = "s"
    part.equations = {"k": "4mm", "Box1.Height": "k"}
    same(part.volume, 60000, 1e-3)
    assert part.configurations["s"] == {"k": "30mm"} and not part.errors
    assert "s" in refused(setattr, part, "equations", {"Box1.Height": "3mm"})
    same(part.volume, 60000, 1e-3)


def case_an_equation_of_a_deleted_feature_holds_up_nothing():
    part, _ = block(100, 20, 5)
    part.cylinder(4, 20, at=(45, 0), cut=True, name="H")
    part.equations = {"n": "4mm", "H.Diameter": "n"}
    part.add_configuration("s", {"n": "3mm"})
    part.add_configuration("b", {"n": "6mm"})
    part.active_configuration = "s"
    part.feature("H").delete()
    assert list(part.equations) == ["n"] and not part.errors, part.errors
    part.active_configuration = "b"
    part.add_configuration("c", {"n": "5mm"})
    refused(part.add_configuration, "d", {"H.Diameter": "5mm"})


def case_broken_rows_can_be_taken_out_one_by_one():
    part, _ = block(100, 20, 5)
    part.cylinder(4, 20, at=(45, 0), cut=True, name="H")
    part.add_configuration("x", {"suppress:H": True})
    part.add_configuration("y", {"suppress:H": True})
    part.feature("H").delete()
    refused(setattr, part, "active_configuration", "x")
    part.delete_configuration("x")
    part.set_configuration("y", {})
    part.active_configuration = "y"
    assert not part.errors


def case_a_variable_can_be_set():
    part, _ = block(10, 10, 10)
    part.equations = {"Width": "60mm", "Box1.Width": "Width"}
    part.set_value("Width", 80)
    same(part.volume, 8000, 1e-3)
    refused(part.set_value, "Box1.Width", 5)
    refused(part.set_value, "Width", -5)
    same(part.volume, 8000, 1e-3)
    refused(setattr, part, "equations", {"material": "8mm"})


def case_tables_as_spreadsheets_write_them():
    part = bl.new_part()
    part.box(60, 40, 20, name="Box1")
    part.equations = {"Width": "60", "Box1.Width": "Width"}
    path = FOLDER + "table.csv"
    for data in (
        "Configuration;Width\r\nØ33;33,5\r\nplain;20\r\n".encode("cp1252"),
        "Configuration\tWidth\r\nØ33\t33,5\r\nplain\t20\r\n".encode("utf-16"),
        "Configuration,Width\r\nØ33,33.5\r\nplain,20\r\n".encode("utf-8-sig"),
        '"Configuration";"Width"\n"Ø33";"33,5 mm"\n"plain";"20"\n'.encode("utf-8"),
    ):
        with open(path, "wb") as f:
            f.write(data)
        part.import_configurations(path)
        assert "Ø33" in part.configurations, (part.configurations, data)
        part.active_configuration = "Ø33"
        same(part.values["Box1.Width"], 33.5)


def case_a_variable_is_set_and_renamed():
    part = bl.new_part()
    part.box(60, 40, 20, name="Box1")
    part.equations = {"Width": "60", "Box1.Width": "Width * 2"}
    part.add_configuration("Wide", {"Width": 70})
    part.set_value("Width", 50)
    part.rename_variable("Width", "PlateWidth")
    assert part.equations["Box1.Width"] == "PlateWidth * 2", part.equations
    part.active_configuration = "Wide"
    same(part.values["Box1.Width"], 140)
    refused(part.rename_variable, "Width", "Other")
    refused(part.rename_variable, "PlateWidth", "Box1")
    refused(part.rename_variable, "PlateWidth", "2 wide")
    refused(part.rename_variable, "PlateWidth", "")
    part.rename_variable("PlateWidth", "PlateWidth")


def case_a_row_that_does_not_build_is_told():
    part, base = block(60, 40, 20, name="Box1")
    part.hole(face=base.end_cap, positions=[(20, 0)], diameter=5)
    assert not told(part.add_configuration, "Wide", {"Box1.Width": 90})
    assert "Hole" in told(part.add_configuration, "Narrow", {"Box1.Width": 20})
    assert not told(part.add_configuration, "Narrower", {"Box1.Width": 15}, check=False)
    assert "Hole" in told(part.set_configuration, "Wide", {"Box1.Width": 25})
    assert not part.errors


def case_a_table_as_spreadsheets_save_it_is_read():
    part, base = block(60, 40, 20, name="Box1")
    for text in ("sep=;\r\nConfiguration;Box1.Width\r\nA;12,5\r\n;\r\n;\r\n", "Configuration,Box1.Width\r\nA,12.5\r\n,\r\n\r\n",
                 "SEP=,\nConfiguration,Box1.Width\nA,12.5\n"):
        with open(FOLDER + "table.csv", "w", encoding="utf-8", newline="") as f:
            f.write(text)
        part.import_configurations(FOLDER + "table.csv")
        assert list(part.configurations) == ["A"], part.configurations
        part.active_configuration = "A"
        same(part.values["Box1.Width"], 12.5)


def case_a_variable_named_like_a_feature_is_renamed_alone():
    part = bl.new_part()
    part.box(80, 40, 5, name="Stock")
    part.equations = {"Stock": "5mm", "Stock.Height": "Stock"}
    part.add_configuration("Plus", {"Stock.Width": 105, "Stock": "6mm"})
    part.active_configuration = "Plus"
    part.rename_variable("Stock", "Thickness")
    again = bl.open(saved(part, "renamed.blpart"))
    assert not again.errors and set(again.equations) == {"Thickness", "Stock.Height"}, (again.errors, again.equations)
    same(again.volume, 105 * 40 * 6)


def case_a_variable_named_configuration_goes_through_a_table():
    part = bl.new_part()
    part.box(10, 10, 4)
    part.equations = {"Configuration": "12mm", "Box1.Width": "Configuration"}
    part.add_configuration("XL", {"Configuration": "30mm"})
    part.export_configurations(FOLDER + "own.csv")
    part.import_configurations(FOLDER + "own.csv")
    part.active_configuration = "XL"
    same(part.volume, 30 * 10 * 4)
