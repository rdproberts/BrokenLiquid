"""The files a board is made from: names, what is in them, one origin, and what is refused."""
import os


def factory_board():
    """Two resistors and a part with pins, 40 x 30 mm, with an area of GND."""
    b = bl.new_board()
    page = b.page(1)
    for footprint in (
            {"name": "0603", "pads": [
                {"number": "1", "shape": "rectangle", "at": [-0.8, 0], "size": [0.8, 0.9]},
                {"number": "2", "shape": "rectangle", "at": [0.8, 0], "size": [0.8, 0.9]}]},
            {"name": "pins", "pads": [
                {"number": "1", "shape": "circle", "at": [-1.27, 0], "size": 1.7, "hole": 1.0},
                {"number": "2", "shape": "circle", "at": [1.27, 0], "size": 1.7, "hole": 1.0}]}):
        b.add_footprint(footprint)
    for i, footprint in enumerate(("0603", "0603", "pins")):
        r = page.place("resistor", at=(50, 80 + 30 * i), footprint=footprint)
        page.label("GND", at=r.pins["1"])
        page.label("A", at=r.pins["2"])
    b.place("R1", at=(10, 10))
    b.place("R2", at=(30, 10), side="bottom")
    b.place("R3", at=(20, 20))
    return b


def case_layers_and_holes():
    b = factory_board()
    folder = FOLDER + "factory"
    os.mkdir(folder)
    refused(b.export_layers, folder)  # there is no outline
    assert os.listdir(folder) == []
    b.set_rectangle(40, 30)
    b.area("GND", [(1, 1), (39, 1), (39, 29), (1, 29)])
    refused(b.export_layers, folder)  # the area is not filled
    b.fill_copper()
    paths = b.export_layers(folder)
    names = sorted(os.path.basename(path) for path in paths)
    assert sorted(os.listdir(folder)) == names
    for kind in ("copper-top.gbr", "copper-bottom.gbr", "mask-top.gbr", "mask-bottom.gbr", "outline.gbr", "holes-plated.drl"):
        assert any(name.endswith("-" + kind) for name in names), (kind, names)
    view = bl.gerber(folder)
    assert not view.warnings, view.warnings
    hit = view.inspect((9.2, 10))
    assert any((h["part"], h["pin"], h["net"]) == ("R1", "1", "GND") for h in hit), hit
    refused(b.export_layers, folder + "/none")
    refused(b.export_layers, folder, names="mine")


def case_names_origin_and_vias():
    b = factory_board()
    b.set_rectangle(40, 30)
    b.via("GND", (5, 5))
    assert not b.open_vias
    openings = []
    for i, is_open in enumerate((False, True)):
        b.open_vias = is_open
        assert b.open_vias == is_open
        folder = FOLDER + "vias%d" % i
        os.mkdir(folder)
        paths = b.export_layers(folder, names="endings", origin=(5, 5))
        assert any(path.endswith(".gtl") for path in paths) and any(path.endswith("-pth.drl") for path in paths), paths
        view = bl.gerber([path for path in paths if path.endswith(".gts")])
        openings.append(len(view.inspect((0, 0))))  # the via is where they count from
    assert openings == [0, 1], openings
    b.undo()
    assert not b.open_vias


def case_are_these_the_files_of_this_board():
    b = factory_board()
    b.set_rectangle(40, 30)
    b.area("GND", [(1, 1), (39, 1), (39, 29), (1, 29)])
    folder = FOLDER + "checked"
    os.mkdir(folder)
    refused(b.check_files, folder)  # the area is not filled
    b.fill_copper()
    refused(b.check_files, folder)  # there is none
    b.export_layers(folder)
    assert sorted(os.listdir(folder)) == sorted(n for n in os.listdir(folder) if n.endswith((".gbr", ".drl")))
    assert b.check_files(folder) == []
    b.place("R1", at=(12, 10))
    b.fill_copper()
    found = b.check_files(folder)
    assert {"copper", "mask"} <= {f.kind for f in found}, found
    moved = next(f for f in found if f.kind == "mask" and "covers" in f.text)
    assert moved.part == "R1" and moved.weight == "error" and moved.layer == "top-mask", moved
    assert abs(moved.at[0] - 12) < 2 and abs(moved.at[1] - 10) < 1 and moved.width > 0.5, (moved.at, moved.width)
    b.place("R1", at=(10, 10))
    b.fill_copper()
    path = next(os.path.join(folder, n) for n in os.listdir(folder) if n.endswith("-copper-top.gbr"))
    assert b.check_files([os.path.join(folder, n) for n in os.listdir(folder)]) == []
    with open(path) as f:
        text = f.read()
    with open(path, "w") as f:
        f.write(text[:len(text) // 2])
    found = b.check_files(folder)
    assert [f.kind for f in found] == ["unreadable"] and found[0].file == os.path.basename(path), found
