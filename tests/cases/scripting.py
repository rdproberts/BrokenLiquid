def case_numbers_that_are_not_finite_are_refused():
    part, base = block()
    s = part.sketch()
    for bad in (NAN, INF, -INF):
        refused(part.box, bad, 10, 10)
        refused(part.box, 10, 10, 10, at=(bad, 0))
        refused(part.move, part.bodies[0], (bad, 0, 0))
        refused(part.move_faces, base.faces(normal="+X"), (2, 0, 0), angle=bad)
        refused(s.circle, (0, 0), bad)
        refused(s.line, (0, 0), (bad, 1))
        refused(part.set_value, "Base1.Width", bad) if "Base1.Width" in part.values else None
        refused(s.spline, [(0, 0), (5, 5), (10, 0)], start_tangent=(bad, 0))
    flat = bl.new_part()
    s = flat.sketch()
    s.rectangle_center((0, 0), 40, 20)
    flat.base_flange(s, 1, 1)
    refused(flat.flat_pattern, grain=NAN)
    bl.open(saved(part, "finite.blpart"))


def case_files_are_named_by_paths():
    part, _ = block()
    s = part.sketch()
    s.rectangle_center((0, 0), 4, 4)
    os.chdir(FOLDER)
    refused(part.save_profile, s, None)
    refused(part.save, 7)
    assert not os.path.exists("None") and not os.path.exists("7")


def case_names_in_use():
    part, base = block(name="Base")
    second = part.box(5, 5, 40, name="Base")
    assert (base.name, second.name) == ("Base", "Base2")
    assert "Base" in refused(setattr, second, "name", "Base")
    s = part.sketch(name="Outline")
    refused(setattr, s, "name", "Base2")
    second.name = "Pin"
    assert [f.name for f in part.features] == ["Base", "Pin", "Outline"]


def case_equations_of_deleted_dimensions_go():
    part = bl.new_part()
    s = part.sketch()
    size = s.dimension(s.line((0, 0), (10, 0)), 10)
    line = s.line((0, 5), (10, 5))
    gone = s.dimension(line, 10)
    part.equations = {"W": "25mm", size.name: "W", gone.name: "W"}
    line.delete()
    assert list(part.equations) == ["W", size.name]
    part.equations = {**part.equations, "W": "30mm"}
    same(size.value, 30)
    part.undo()
    part.undo()
    assert len(part.equations) == 3


def case_a_file_changed_elsewhere_is_not_written_over():
    part, _ = block(100, 60, 6)
    path = saved(part, "trial.blpart")
    other, _ = block(100, 60, 9)
    saved(other, "supplier.blpart")
    assert not part.changed_on_disk
    part.set_value("Box1.Width", 144)
    shutil.copyfile(FOLDER + "supplier.blpart", path)
    later = os.path.getmtime(path) + 5
    os.utime(path, (later, later))
    assert part.changed_on_disk and "trial.blpart" in refused(part.save)
    same(bl.open(FOLDER + "supplier.blpart").volume, 54000)
    part.save(FOLDER + "mine.blpart")
    same(bl.open(FOLDER + "mine.blpart").volume, 144 * 60 * 6)
    first = bl.open(path)
    same(first.volume, 54000)
    first.set_value("Box1.Height", 5)
    os.utime(path, (later + 5, later + 5))
    first.save(replace=True)
    assert not first.changed_on_disk
