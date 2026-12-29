def case_find_pins():
    p = bl.new_part()
    for i in range(6):
        p.box(0.8, 0.8, 5, at=(i * 3, 0), merge=False)
    refused(p.use_pin_group, 0, separate=True)
    assert not p.connections
    path = FOLDER + "connector.step"
    p.export(path)
    plug = bl.open(path)
    groups = plug.find_pins()
    assert not plug.connections
    g = next(g for g in groups if g["count"] == 6 and g["direction"][2] > 0.99)
    same(g["pitch"], 3)
    refused(plug.use_pin_group, g["index"], omit=[6])
    assert not plug.connections
    f = plug.use_pin_group(g["index"], omit=[1], reverse=True, numbering="rows", first_number=10, separate=True)
    plug.set_pins(f, [{"name": "Shield"}])
    assert len(plug.connections[0].pins) == 5
    plug.close()
    again = bl.open(path)
    pins = again.connections[0].pins
    assert pins[0].number == "10" and pins[0].name == "Shield"
    same(pins[1].position, g["positions"][2])
    again.clip_point((2, 0, 0), "Y", separate=True)
    again.close()
    assert len(bl.open(path).connections) == 2
