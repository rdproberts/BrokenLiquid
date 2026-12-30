def case_gerber_view():
    top = FOLDER + "card.gtl"
    bottom = FOLDER + "card.gbl"
    header = "%MOMM*%%FSLAX46Y46*%%ADD10R,2X2*%D10*%TO.N,GND*%%TO.P,J1,2*%"
    with open(top, "w") as out:
        out.write(header + "X0Y0D03*X6000000D03*M02*")
    with open(bottom, "w") as out:
        out.write(header + "X0Y0D03*M02*")
    view = bl.gerber([top, bottom])
    assert view.layers[0]["role"] == "Copper,Top"
    assert view.layers[0]["area"] == 8
    first, second = view.inspect((0, 0))
    assert (first["part"], first["pin"], first["net"]) == ("J1", "2", "GND")
    assert first["size"] == (2, 2)
    same(view.measure((0.9, 0), (5.1, 0)), 4)
    same(view.measure((0.9, 0), (5.1, 0), centres=True), 6)
    view.from_below = True
    assert view.inspect((0, 0))[0] == second
    view.layer(second["layer"], visible=False, opacity=0.5, colour="#123456", role="Legend,Bot")
    assert len(view.inspect((0, 0))) == 1
    view.highlight("GND")
    refused(view.highlight, "unknown")
    refused(view.layer, 0, opacity=2)
    refused(view.picture, top)
    view.picture(FOLDER+"card.svg")
    delta = bl.gerber(top).compare(bl.gerber(bottom))
    assert [(layer["role"], layer["area"]) for layer in delta.layers] == [("Removed", 4), ("Unchanged", 4)]
    delta.picture(FOLDER+"diff.png")
    assert not delta.warnings
