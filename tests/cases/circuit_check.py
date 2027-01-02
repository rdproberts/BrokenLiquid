"""The electrical check of a circuit from Python: what it finds, ignoring it, and the rules."""


def divider():
    """A plug, two resistors and an amplifier that only follows the voltage between them."""
    b = bl.new_board()
    page = b.page(1)
    page.place("connector-02", at=(60, 200), value="5 V")                 # J1
    page.place("resistor", at=(120, 200), value="10k")                    # R1
    page.place("resistor", at=(160, 200), value="10k")                    # R2
    page.place("opamp", at=(200, 120), value="TLV9001")                   # U1
    page.place("connector-02", at=(280, 120), value="Out")                # J2
    for pin in ("J1.1", "R1.1", "U1.5"):
        page.supply("+5V", at=pin)
    for pin in ("J1.2", "R2.2", "U1.2", "J2.2"):
        page.supply("GND", at=pin)
    page.label("HALF", at="R1.2"), page.label("HALF", at="R2.1"), page.label("HALF", at="U1.3")
    page.label("OUT", at="U1.1"), page.label("OUT", at="U1.4"), page.label("OUT", at="J2.1")
    b.set_check_weight("no-footprint", "off")
    return b, page


def kinds(b, **how):
    return sorted(f.kind for f in b.check_circuit(**how))


def case_finds_and_helps():
    b, page = divider()
    assert b.check_circuit() == [], b.check_circuit()
    page.place("resistor", at=(60, 100), value="")                        # R3, open at both ends
    page.label("OUt", at="R3.1")
    assert kinds(b) == ["names-alike", "no-value", "one-pin", "pin-open"]
    alike = [f for f in b.check_circuit() if f.kind == "names-alike"][0]
    assert alike.net == "OUt" and alike.weight == "warning" and "capital" in alike.text and alike.help and alike.page.name == page.name
    open_pin = [f for f in b.check_circuit() if f.kind == "pin-open"][0]
    assert open_pin.pins == [("R3", "2")] and open_pin.net is None
    open_pin.mark_open()
    assert "pin-open" not in kinds(b)
    assert "open pin" in refused(alike.mark_open)


def case_ignored_with_a_reason():
    b, page = divider()
    b.set_pin_rule("passive", "output", "warning")                        # the plug on the output
    (clash,) = b.check_circuit()
    assert "reason" in refused(clash.ignore, " ")
    clash.ignore("Only for the trial")
    assert b.check_circuit() == [] and [f.ignored for f in b.check_circuit(ignored=True)] == ["Only for the trial"]
    b.save(FOLDER + "ignored.blpcb")
    again = bl.open(FOLDER + "ignored.blpcb")
    assert again.check_circuit() == []                                    # the rule and the reason are in the file
    again.check_circuit(ignored=True)[0].count_again()
    assert len(again.check_circuit()) == 1
    again.undo()
    assert again.check_circuit() == []


def case_rules():
    b, page = divider()
    assert b.pin_rule("output", "output") == "error" and b.pin_rule("output", "input") == "off"
    b.set_pin_rule("passive", "output", "warning")
    assert b.pin_rule("output", "passive") == "warning" and kinds(b) == ["pins-clash"]
    b.set_check_weight("pins-clash", "off")
    assert b.check_circuit() == [] and b.check_weights["pins-clash"] == "off" and len(b.check_weights) == 15
    assert "pins-clash" in refused(b.set_check_weight, "clash", "off")
    assert "warning" in refused(b.set_check_weight, "one-pin", "much")
    assert "power-input" in refused(b.pin_rule, "power", "output")
