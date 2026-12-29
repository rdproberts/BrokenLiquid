def case_electrical_standard_parts():
    assembly = bl.new_assembly()
    assembly.save(FOLDER + "fittings.blasm")
    families = bl.electrical_parts()
    assert len(families) == 13
    for i, family in enumerate(families):
        assert family["choices"][0]["source"]
        component = assembly.insert_electrical(family["kind"], at=(i * 45, 0, 0))
        part = bl.open(component.path)
        assert len(part.bodies) == len(part.connections) == 1
        assert part.features[0].type == "fitting"
        assert part.properties["Description"].startswith(family["name"])
        if part.connections[0].kind == "clip":
            same(part.connections[0].largest, part.values["Fitting.Diameter"])
        else:
            assert "mm²" in part.properties["Wire size"]
    rows = assembly.bom()
    assert len(rows) == len(families)
    for family in families:
        assert any(row["description"].startswith(family["name"]) and row["mass"] > 0 for row in rows)
    refused(assembly.insert_electrical, "tie", sizes={"Diameter": 0})
    refused(assembly.insert_electrical, "grommet", sizes={"Flange": 1})
    refused(assembly.insert_electrical, "socket", sizes={"Pitch": 0.1})
    refused(assembly.insert_electrical, "header", count=0)
    assert len(assembly.components) == len(families)


def case_angled_header():
    a = bl.new_assembly()
    a.save(FOLDER + "header.blasm")
    c = a.insert_electrical("header", rows=2, count=5, sizes={"Pitch": 3}, angled=True)
    p = bl.open(c.path)
    same(p.values["Fitting.Pitch"], 3)
    assert len(p.connections[0].pins) == 10
    p.set_value("Fitting.Count", 3)
    assert "2 x 3" in p.properties["Description"]
    same(p.connections[0].pins[-1].position[:2], (6, 3))
    p.undo()
    assert len(p.connections[0].pins) == 10
    same(p.connections[0].pins[-1].position[:2], (12, 3))
    p.properties = dict(p.properties, Description="Controller header")
    p.set_value("Fitting.Pitch", 4)
    assert p.properties["Description"] == "Controller header"
    p.properties = {k: v for k, v in p.properties.items() if k != "Dimensions from"}
    p.set_value("Fitting.Count", 4)
    assert "Dimensions from" not in p.properties # deleted, so it stays away
    assert p.properties["Wire size"] == "0.079 to 0.38 mm²"
