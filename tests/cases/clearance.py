def case_interference_clearance():
    p = bl.new_part()
    p.box(10, 10, 10)
    saved(p, "housing.blpart")
    a = bl.new_assembly()
    root = a.insert(p, fixed=True)
    middle = a.insert(p, at=(10.25, 0, 0))
    last = a.insert(p, at=(20.25, 0, 0))
    assert not a.interferences() and not a.interference()
    rows = a.interference(clearance=0.5)
    assert len(rows) == 2
    same([r["distance"] for r in rows], [0, 0.25])
    gap, = a.interference(clearance="0.5 mm", components=root)
    same(math.dist(*gap["points"]), 0.25)
    assert gap["volume"] == 0 and not gap["reason"]
    touching, = a.interference(clearance=0.5, components=[root, middle])
    same(touching["distance"], 0)
    refused(a.interference, clearance=-1)
    refused(a.interference, components=[])
    refused(a.ignore_interference, root, middle, "")
    a.ignore_interference(*gap["components"], "Spacer", paths=gap["paths"])
    assert not a.interference(clearance=0.5, components=root)
    ignored, = a.interference(clearance=0.5, components=root, show_ignored=True)
    assert ignored["reason"] == "Spacer"
    middle.position = (9, 0, 0)
    hit, = a.interference(clearance=0.5, components=root)
    assert hit["volume"] > 0 and not hit["reason"]
    a.ignore_interference(root, middle, "Press fit", overlap=True)
    assert not a.interference(components=root)
    middle.position = (10.25, 0, 0)
    a.ignore_interference(middle, root, None)
    assert len(a.interference(clearance=0.5)) == 2
