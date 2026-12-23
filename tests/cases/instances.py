def in_place(name):
    """A body and a gasket made in place on it: assembly, body part, gasket part."""
    gasket = FOLDER + name + " gasket.blpart"
    if os.path.exists(gasket):
        os.remove(gasket)
    body, _ = block(40, 30, 5)
    saved(body, name + " body.blpart")
    a = bl.new_assembly()
    k = a.insert(body, fixed=True)
    top = k.faces(normal="+Z")[0]
    edit = a.new_part(gasket, on=top)
    outline = edit.part.sketches[0]
    edit.project(outline, top.edges())
    edit.part.extrude(outline, 1)
    edit.part.save()
    edit.finish()
    return a, body, edit.part


def case_a_variant_saved_under_another_name_is_another_part():
    part, _ = block(20, 20, 20)
    saved(part, "bracket.blpart")
    part.set_value("Box1.Width", 60)
    saved(part, "bracket-wide.blpart")
    part.close()
    a = bl.new_assembly()
    a.insert(FOLDER + "bracket.blpart")
    saved(a, "brackets.blasm")
    a.close()
    os.makedirs(FOLDER + "parts", exist_ok=True)
    shutil.move(FOLDER + "bracket.blpart", FOLDER + "parts/bracket.blpart")
    a = bl.open(FOLDER + "brackets.blasm")
    same(a.mass_properties()["volume"], 8000, 1e-3)
    assert "wide" not in a.components[0].path


def case_assemblies_see_the_file_after_its_part_was_closed():
    a, body, gasket = in_place("closed")
    gasket.close()
    a.close()
    body.close()
    other, _ = block(80, 30, 5)
    saved(other, "closed body.blpart")
    other.close()
    a = bl.new_assembly()
    a.insert(FOLDER + "closed body.blpart")
    same(a.mass_properties()["volume"], 12000, 1e-3)


def case_configurations_have_a_row_each():
    part, _ = block(10, 10, 10)
    part.material = ("Test", 1.0)
    part.add_configuration("Small", {"Box1.Height": 10, "property:PartNumber": "BOX-SMALL"})
    part.add_configuration("Big", {"Box1.Height": 100, "property:PartNumber": "BOX-BIG"})
    path = saved(part, "box.blpart")
    a = bl.new_assembly()
    for x, name in ((0, "Small"), (50, "Big"), (100, "Big")):
        a.insert(path, at=(x, 0, 0)).configuration = name
    rows = {r["part_number"]: (r["quantity"], r["configuration"], round(r["mass"], 6)) for r in a.bom()}
    assert rows == {"BOX-SMALL": (1, "Small", 1), "BOX-BIG": (2, "Big", 10)}, rows


def case_a_part_made_in_place_stays_where_it_was_made():
    a, body, gasket = in_place("held")
    k = a.components[1]
    k.fixed = False
    assert "body" in refused(setattr, k, "position", (0, 0, 60))
    refused(k.rotate, (0, 0, 1), 30)
    refused(k.drag, (0, 0, 5), (0, 0, 50))
    refused(a.mate, "distance", a.components[0].faces(normal="+Z")[0], k.faces(normal="-Z")[0], 10)
    body.set_value("Box1.Width", 60)
    same(gasket.volume, 1800, 1e-3)
    for link in gasket.external_references:
        gasket.freeze_reference(link["id"])
    k.position = (0, 0, 60)
    same(a.components[1].position, (0, 0, 60))
    same(gasket.bounds[0][2], 5)


def case_links_say_when_their_component_is_gone():
    a, body, gasket = in_place("lost")
    a.insert(gasket, at=(0, 0, 40))
    a.components[1].delete()
    assert all("gone" in r["state"] for r in gasket.external_references), gasket.external_references
    a.undo()
    assert all(r["state"] == "Up to date" for r in gasket.external_references), gasket.external_references


def case_an_exploded_view_loses_only_what_is_gone():
    part, _ = block(10, 10, 10)
    path = saved(part, "cube.blpart")
    a = bl.new_assembly()
    base, reference, other = (a.insert(path, at=(50 * i, 0, 0)) for i in range(3))
    view = a.exploded_view([(base, reference.faces(normal="+X")[0], 40)])
    reference.delete()
    view.add_step(other, "Top", 50)
    assert len(view.steps) == 2
    refused(view.add_step, other, other, 5)
    row = a.linear_pattern(base, base.faces(normal="+X")[0], 4, 400)
    view.add_step([base] + row.copies, "Top", 30)
    row.count = 2
    assert len([c.name for c in view.steps[-1][0]]) == 2


def case_a_simulator_gets_the_mass_of_every_part():
    import re
    heavy, _ = block(10, 10, 10)
    heavy.material = ("Heavy", 8.0)
    light, _ = block(10, 10, 10, at=(0, 0))
    light.material = ("Light", 2.0)
    inner = bl.new_assembly()
    inner.insert(saved(heavy, "heavy.blpart"))
    k = inner.insert(saved(light, "light.blpart"), at=(40, 0, 0))
    k.rotate((1, 0, 0), 90, about=(40, 0, 5))
    a = bl.new_assembly()
    a.insert(saved(inner, "inner.blasm"), fixed=True)
    a.export(FOLDER + "arm.urdf")
    text = open(FOLDER + "arm.urdf", encoding="utf-8").read()
    masses = [float(m) for m in re.findall(r'<mass value="([^"]+)"', text)]
    same(sum(masses), 0.010, 1e-9)
    inertia = dict(re.findall(r'(i[xyz]{2})="([^"]+)"', re.search(r"<inertia [^>]*>", text).group(0)))
    own = 0.010 * (0.01 ** 2 + 0.01 ** 2) / 12
    same(float(inertia["ixx"]), own, 1e-11)
    same(float(inertia["iyy"]), own + 0.008 * 0.008 ** 2 + 0.002 * 0.032 ** 2, 1e-11)


def case_hidden_bodies_do_not_weigh():
    part, _ = block(10, 10, 10)
    part.box(10, 10, 10, at=(30, 0), merge=False)
    part.material = ("m", 1.0)
    part.bodies[1].visible = False
    a = bl.new_assembly()
    a.insert(saved(part, "hidden.blpart"))
    same((part.mass_properties()["mass"], a.mass_properties()["mass"], a.bom()[0]["mass"]), (1, 1, 1))


def case_one_copy_is_hidden():
    a, base, other = bl.new_assembly(), None, None
    part, _ = block(10, 10, 10)
    seed = a.insert(saved(part, "seed.blpart"))
    row = a.linear_pattern(seed, seed.faces(normal="+X")[0], 4, 20)
    shown = lambda: [not c.hidden for c in a.components]
    a.components[2].hidden = True
    assert shown() == [True, True, False, True]
    assert "hidden" in refused(setattr, a.components[1], "suppressed", True)
    a.save(FOLDER + "hides.blasm")
    a.close()
    a = bl.open(FOLDER + "hides.blasm")
    assert shown() == [True, True, False, True]
    a.components[0].hidden = True
    assert shown() == [False] * 4
    a.components[0].hidden = False
    assert shown() == [True, True, False, True]
    a.components[2].hidden = False
    assert shown() == [True] * 4
    a.undo()
    assert shown() == [True, True, False, True]
