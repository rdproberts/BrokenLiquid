"""The live wires report of a project with two harnesses."""
import brokenliquid as bl

project = bl.new_electrical()
for i in range(1, 10):
    project.connect(f"J1.{i}", f"J2.{i}", wire=f"W{i}", type="UL 1007 24 AWG",
                    colour=("GN", "BU", "RD")[i % 3], harness="Front" if i < 5 else "Rear")
project.save_report("Colour groups", "wires", columns=["Harness", "Colour", "Count"],
                    group_by=["Harness", "Colour"], sums=["Count"], order=["Harness", "Colour"])
bl.run_command("electrical.reports")
assert len(project.report("wires")) == 10
project.connect("J1.10", "J2.10", wire="W10", type="UL 1007 24 AWG", harness="Rear", colour="GN")
assert len(project.report("wires")) == 11
assert len(project.report("Colour groups")) == 7
