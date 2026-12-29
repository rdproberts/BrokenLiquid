w = "UL 1007 24 AWG"


def case_route_edit():
    p = bl.new_part()
    a = p.connection_point((0, 0, 0), "X", last=(0, 0, -2), per_row=2)
    b = p.connection_point((100, 0, -2), "-X")
    c = p.clip_point((50, 10, -2), "X")
    lead = p.route((a, 2), b, w, colour="GNYE")
    assert lead.name == "Route1" and lead.type == "route"
    same(lead.route_length, 100)
    same(p.volume, 49 * math.pi)
    assert lead.route_wires == [w] and not lead.route_stale
    p.route((a, "2"), b, w, through=[c], replace=lead)
    assert lead.route_length > 100
    p.undo()
    same(lead.route_length, 100)
    refused(p.route, (a, 7), b, w)
    refused(p.route, (a, 2), b, "No such wire")
    refused(p.route, (a, 2), b, w, bend_radius=-1, replace=lead)
    refused(p.route, (a, 2), b, w, through=[a])
    assert len(p.bodies) == 1 and len(p.features) == 4
    same(lead.route_length, 100)


def case_bundled():
    p = bl.new_part()
    a, b = (0, 0, 0), (100, 0, 0)
    pair = p.route(a, b, [w, w])
    same(p.volume, 196 * math.pi)
    p.route(a, b, [w, w], individual=True, replace=pair)
    assert len(p.bodies) == 2
    same(p.volume, 98 * math.pi)
    p.route(a, b, "YSLY-OZ 2 x 0.5 mm²", replace=pair)
    same(p.volume, 576 * math.pi)
    p.route(a, b, w, through=[(50, 10, 0)], smooth=False, bend_radius="5 mm", replace=pair)
    assert pair.route_length > 100


def case_route_in_context():
    import tempfile
    from pathlib import Path
    folder = Path(tempfile.mkdtemp(dir=FOLDER))
    p = bl.new_part()
    p.box(2, 2, 2)
    p.connection_point((0, 0, 0), 'X', name="A")
    p.connection_point((0, 0, 0), '-X', name="B")
    p.clip_point((0, 0, 0), 'X', name="C")
    p.save(str(folder/'connector.blpart'))
    h = bl.new_part()
    h.save(str(folder/'wire.blpart'))
    a = bl.new_assembly()
    start = a.insert(p, at=(10, 0, 0), fixed=True)
    end = a.insert(p, at=(110, 0, 0), fixed=False)
    middle = a.insert(p, at=(60, 0, 0), fixed=True)
    own = a.insert(h, at=(5, 0, 0), fixed=True)
    editor = a.edit_part(own)
    lead = editor.part.route((start, "A", 1), (end, "B"), wire=w, through=[(middle, "C")])
    same(lead.route_length, 100)
    assert len(h.external_references) == 3
    editor.finish()
    end.position = (130, 0, 0)
    a.rebuild()
    same(lead.route_length, 120)
    h.save()
    a.close()
    h.close()
    h = bl.open(str(folder/'wire.blpart'))
    same(h.features[-1].route_length, 120)
    same(h.bodies[-1].bounds[0][0], 5)
    assert len(h.external_references) == 3
