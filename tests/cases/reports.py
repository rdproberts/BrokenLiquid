def case_reports():
    e = bl.new_electrical()
    e.connect("J1.1", "J2.1", wire="W1", harness="Bench", note='Tag, "one"')
    e.save_report("Labels", "wires", columns=["Wire", "Note"], order=["-Wire"], page_rows=1)
    e.save_report("Groups", "wires", columns=["Harness", "Count"], group_by=["Harness"], sums=["Count"])
    assert "Labels" in e.report_names
    assert e.report("Groups") == [["Harness", "Count"], ["Bench", "1"]]
    refused(e.save_report, "Bad", "wires", sums=["Wire"])
    refused(e.save_report, "Bad", "wires", page_rows=0)
    refused(e.save_report, "wires", "devices")
    refused(e.report, "Bad")
    refused(e.delete_report, "wires")
    e.connect("J2.1", "J3.1", wire="W2", harness="Bench")
    assert e.report("Groups")[-1] == ["Bench", "2"]
    e.undo()
    assert e.report("Groups")[-1] == ["Bench", "1"]
    e.redo()
    e.connect("J2.2", "J3.2", wire="W3", harness="Back")
    e.save(FOLDER + "reports.blelec")
    e.close()
    e = bl.open(FOLDER + "reports.blelec")
    rows = e.report("Labels", csv=FOLDER + "wires.csv", pdf=FOLDER + "labels.pdf")
    assert rows == [["Wire", "Note"], ["W3", ""], ["W2", ""], ["W1", 'Tag, "one"']]
    with open(FOLDER + "wires.csv", "rb") as csv:
        assert csv.read() == b'Wire,Note\r\nW3,\r\nW2,\r\nW1,"Tag, ""one"""\r\n'
    with open(FOLDER + "labels.pdf", "rb") as pdf:
        assert pdf.read(4) == b"%PDF"
    e.delete_report("Labels")
    assert "Labels" not in e.report_names
    e.undo()
    assert e.report("Labels") == rows
