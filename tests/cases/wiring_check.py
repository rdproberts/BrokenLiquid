"""The check of a wiring project from Python: what it finds, ignoring it, and the rules."""


def two_boards():
    """Two devices that talk to each other over a cable of four wires."""
    d = bl.new_electrical()
    a, b = d.add_device("A1"), d.add_device("A2")
    names = ("5V", "GND", "TX", "RX")
    one = [d.add_pin(a, str(i + 1), n) for i, n in enumerate(names)]
    other = [d.add_pin(b, str(i + 1), n) for i, n in enumerate(("5V", "GND", "RX", "TX"))]
    return d, one, other


def kinds(d, **how):
    return sorted(f.kind for f in d.check_wiring(**how))


def case_finds_and_helps():
    d, one, other = two_boards()
    assert d.check_wiring() == []
    for i in range(4):
        d.add_wire(one[i], other[i])
    assert d.check_wiring() == [], d.check_wiring()
    d.undo(), d.undo()
    d.add_wire(one[2], other[3]), d.add_wire(one[3], other[2])             # TX to TX
    assert kinds(d) == ["same-direction", "same-direction"], d.check_wiring()
    d.undo(), d.undo(), d.undo(), d.undo()
    wire = d.add_wire(one[0], other[1], "W7")
    found = [f for f in d.check_wiring() if f.kind == "supply-to-ground"]
    assert len(found) == 1 and found[0].weight == "error" and found[0].wires == ["W7"] and found[0].pins == ["A1.1", "A2.2"]
    assert found[0].text == "Wire W7 joins 5V (A1.1) to GND (A2.2)." and found[0].help and "supply-to-ground" in repr(found[0])


def case_ignored_with_a_reason():
    d, one, other = two_boards()
    for i, k in enumerate((0, 1, 3, 2)):
        d.add_wire(one[i], other[k])
    first = d.check_wiring()[0]
    assert "reason" in refused(first.ignore, " ")
    first.ignore("Named from the cable")
    assert len(d.check_wiring()) == 1 and [f.ignored for f in d.check_wiring(ignored=True)].count("Named from the cable") == 1
    d.save(FOLDER + "ignored.blelec")
    again = bl.open(FOLDER + "ignored.blelec")
    assert len(again.check_wiring()) == 1                                 # the reason is in the file
    [f for f in again.check_wiring(ignored=True) if f.ignored][0].count_again()
    assert len(again.check_wiring()) == 2
    again.undo()
    assert len(again.check_wiring()) == 1


def case_rules():
    d, one, other = two_boards()
    for i, k in enumerate((0, 1, 3, 2)):
        d.add_wire(one[i], other[k])
    assert d.check_weights["same-direction"] == "warning" and d.check_weights["supply-to-ground"] == "error"
    d.set_check_weight("same-direction", "off")
    assert d.check_wiring() == []
    d.undo()
    d.set_signal_word("tx", "nothing")
    assert d.signal_words["TX"] == "nothing" and kinds(d) == ["same-direction"], d.check_wiring()
    d.set_signal_word("TX", None)
    assert "TX" not in d.signal_words
    assert d.pin_rule("output", "output") == "error" and d.pin_rule("output", "input") == "off"
    d.set_pin_rule("passive", "passive", "warning")
    assert d.pin_rule("passive", "passive") == "warning"
    assert "knows" in refused(d.set_check_weight, "smoke", "error")
    assert "off" in refused(d.set_check_weight, "pin-open", "heavy")
    assert "kind" in refused(d.pin_rule, "output", "magic")
    assert "word" in refused(d.set_signal_word, "X", "magic")
