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
