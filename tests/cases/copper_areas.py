"""Copper areas of a board: drawn, along the edge, filled, out of date, and in files."""
import json
import uuid

FOOTPRINTS = [
    {"name": "0603", "pads": [
        {"number": "1", "shape": "rectangle", "at": [-0.8, 0], "size": [0.8, 0.9]},
        {"number": "2", "shape": "rectangle", "at": [0.8, 0], "size": [0.8, 0.9]}]},
    {"name": "pins", "pads": [
        {"number": "1", "shape": "circle", "at": [-1.27, 0], "size": 1.7, "hole": 1.0},
        {"number": "2", "shape": "circle", "at": [1.27, 0], "size": 1.7, "hole": 1.0}]}]


def copper_board(edge=True):
    """Three resistors on GND and a net A, the third with pins through the board; 40 x 30 mm."""
    b = bl.new_board()
    page = b.page(1)
    for name in FOOTPRINTS:
        b.add_footprint(name)
    for i in range(3):
        r = page.place("resistor", at=(50, 80 + 30 * i), footprint="pins" if i == 2 else "0603")
        page.label("GND", at=r.pins["1"])
        page.label("A", at=r.pins["2"])
    if edge:
        path = FOLDER + "edge.blpcb"
        b.save(path, text=True)
        b.close()
        with open(path, encoding="utf-8") as file:
            data = json.load(file)
        corners = [(0, 0), (40, 0), (40, 30), (0, 30)]
        data["layout"]["drawings"] = [
            {"id": str(uuid.uuid4()), "layer": "outline", "line": [p, q], "width": 0.1}
            for p, q in zip(corners, corners[1:] + corners[:1])]
        with open(path, "w", encoding="utf-8") as file:
            json.dump(data, file)
        b = bl.open(path)
    b.place("R1", at=(10, 10))
    b.place("R2", at=(30, 10))
    b.place("R3", at=(20, 20))
    return b


def case_areas_close_nets():
    b = copper_board()
    assert sorted(line.net for line in b.open_connections) == ["A", "A", "GND", "GND"]
    top = b.area("GND", from_edge=0.5)
    assert top.net == "GND" and top.layer == "top-copper" and top.from_edge == 0.5 and top.outline is None
    assert not top.filled and len(b.open_connections) == 4      # it joins nothing yet
    for ask in (lambda: top.copper_size, lambda: top.covers((1, 1)), lambda: top.weak_pads):
        assert "fill_copper" in refused(ask)
    b.fill_copper()
    assert top.filled and sorted(line.net for line in b.open_connections) == ["A", "A"]
    assert top.weak_pads == []
    assert 39 * 29 * 0.9 < top.copper_size < 39 * 29
    assert top.covers((5, 5)) and not top.covers((0.2, 5)) and not top.covers((10.8, 10)) and top.covers((9.2, 10))
    # The other net on the other side reaches the pins only.
    bottom = b.area("A", [(2, 2), (38, 2), (38, 28), (2, 28)], layer="bottom-copper", distance=1.0)
    assert not bottom.filled and top.filled
    b.fill_copper()
    assert sorted(line.net for line in b.open_connections) == ["A", "A"]
    # Pads of R1 and R2 on the top get a via each, and that closes the net.
    for x in 10.8, 30.8:
        b.via("A", (x, 12))
        b.track("A", [(x, 10), (x, 12)])
    assert not top.filled and not bottom.filled
    assert len(b.open_connections) > 2                          # what is out of date joins nothing
    b.fill_copper()
    assert b.open_connections == []


def case_settings_are_kept():
    b = copper_board()
    a = b.area("GND", [((5, 5), (20, 1)), (35, 5), (35, 25), (5, 25)], pads="solid", holes="none", vias="spokes", spokes=3,
               spoke_width=0.4, spoke_gap=0.25, spoke_angle=45, fewest_spokes=1, islands=2.5, order=4, narrowest=0.3, distance=0.35,
               cuts=[[(8, 15), (12, 15), (12, 20)]])

    def settings(x):
        return (x.outline, x.cuts, x.pads, x.holes, x.vias, x.spokes, x.spoke_width, x.spoke_gap, x.spoke_angle, x.fewest_spokes, x.islands,
                x.order, x.narrowest, x.distance, x.net, x.locked)
    was = settings(a)
    assert was == ([((5, 5), (20, 1)), (35, 5), (35, 25), (5, 25)], [[(8, 15), (12, 15), (12, 20)]], "solid", "none", "spokes", 3,
                   0.4, 0.25, 45, 1, 2.5, 4, 0.3, 0.35, "GND", False)
    b.fill_copper()
    size = a.copper_size
    assert a.covers((20, 2)) and not a.covers((11, 16))
    copy = a.copy_to("bottom-copper")
    assert settings(copy) == was and copy.layer == "bottom-copper" and copy != a
    assert "already" in refused(a.copy_to, "bottom-copper")
    a.pads = "spokes"
    a.spokes = 4
    a.fewest_spokes = 4
    a.islands = "keep"
    a.order = 0
    a.net = "A"
    a.layer = "bottom-copper"
    a.outline = [(1, 1), (9, 1), (9, 9)]
    assert (a.pads, a.spokes, a.islands, a.order, a.net, a.layer, len(a.outline)) == ("spokes", 4, "keep", 0, "A", "bottom-copper", 3)
    a.from_edge = 1
    assert a.outline is None and a.from_edge == 1
    a.remove_cut(0)
    a.cut([(20, 10), (25, 10), (25, 14)])
    assert len(a.cuts) == 1
    for wrong in ({"spokes": 0}, {"spokes": 17}, {"fewest_spokes": 9}, {"pads": "glue"}, {"islands": "some"}, {"islands": -1}, {"narrowest": NAN},
                  {"net": "none"}, {"layer": "inner-1"}, {"outline": [(0, 0), (1, 1)]}, {"from_edge": -1}, {"spoke_width": 0}):
        for name, value in wrong.items():
            now = settings(a)
            refused(setattr, a, name, value)
            assert settings(a) == now
    refused(a.remove_cut, 1)
    refused(b.area, "GND")
    refused(b.area, "GND", [(0, 0), (9, 0), (9, 9)], from_edge=1)
    a.net = None
    assert a.net == "" and a.from_edge == 1
    for _ in range(30):
        if len(b.areas) == 1:
            break
        b.undo()
    left, = b.areas
    assert settings(left) == was
    b.fill_copper()
    same(left.copper_size, size)


def case_out_of_date_and_files():
    b = copper_board()
    a = b.area("GND", from_edge=0)
    b.fill_copper()
    size = a.copper_size
    zipped, text = FOLDER + "filled.blpcb", FOLDER + "text.blpcb"

    def reopened(number):                                       # a copy, beside the board that stays open
        b.save(zipped, text=False)                              # it came from a text file
        return bl.open(shutil.copy(zipped, FOLDER + f"copy{number}.blpcb"))
    again = reopened(1)
    assert again.areas[0].filled                                # as it was, without filling it again
    same(again.areas[0].copper_size, size)
    again.close()
    b.track("A", [(10.8, 10), (15, 15), (30.8, 15), (30.8, 10)])
    assert not a.filled
    again = reopened(2)                                         # copper that is out of date does not go into a file
    assert not again.areas[0].filled
    again.fill_copper()
    assert again.areas[0].copper_size < size
    other = again.areas[0].copper_size
    again.save(text, text=True)
    again.close()
    again = bl.open(text)
    assert not again.areas[0].filled
    again.fill_copper()
    same(again.areas[0].copper_size, other)
    again.close()
    b.undo()
    assert a.filled                                             # the copper of before fits again
    a.remove()
    assert b.areas == []
    refused(lambda: a.filled)


def case_weak_pads_are_told():
    b = copper_board()
    a = b.area("GND", from_edge=0.5)
    # Tracks of the other net close round the first pad of R1, on three sides.
    b.track("A", [(8.2, 9), (8.2, 11), (9.6, 11)])
    b.track("A", [(8.2, 9), (9.6, 9)])
    b.fill_copper()
    weak = a.weak_pads
    assert [(w.reference, w.number) for w in weak] == [("R1", "1")] and weak[0].spokes < 2
    same(weak[0].at, (9.2, 10))
    a.fewest_spokes = 0
    b.fill_copper()
    assert a.weak_pads == []


def case_higher_areas_go_first():
    b = copper_board()
    low = b.area("GND", from_edge=0.5)
    high = b.area("A", [(25, 5), (35, 5), (35, 15), (25, 15)], order=1)
    b.fill_copper()
    assert high.covers((27, 7)) and not low.covers((27, 7)) and low.covers((20, 5))
    low.order = 2                                               # now it takes all of the other one
    b.fill_copper()
    assert low.covers((27, 7)) and high.copper_size == 0


def case_no_edge():
    b = copper_board(edge=False)
    assert "edge" in refused(b.area, "GND", from_edge=1)
    a = b.area("GND", [(0, 0), (40, 0), (40, 30), (0, 30)])
    b.fill_copper()
    assert a.covers((5, 5)) and b.open_connections[0].net == "A"
