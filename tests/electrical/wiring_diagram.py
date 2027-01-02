"""A control panel with two cables and a common return."""
import brokenliquid as bl

p = bl.new_electrical()
for i, colour in enumerate(["RD", "BUWH", "WH", "GNYE", "OG", "BK"], 1):
    p.connect(f"Control.{i}", f"J1.{i}", wire=f"W{i}", colour=colour, size="0.75 mm²",
              cable="C1", core=str(i), harness="Panel")
for i, colour in enumerate(["RDWH", "BU", "GY"], 1):
    p.connect(f"Control.{i + 6}", f"Motor.{i}", wire=f"W{i + 6}", colour=colour, size="1.5 mm²",
              cable="C2", core=str(i), harness="Drive")
p.connect("Control.10", "@S1", wire="W10", colour="BK")
p.connect("@S1", "Motor.4", wire="W11", colour="BK")
bl.run_command("electrical.diagram")
drawing = p.wiring_diagram()
assert drawing["pages"] == 1
assert len([part for part in drawing["items"] if part["kind"] == "wire"]) == 11
p.connect("@S1", "J1.7", wire="W12", colour="BK")
assert any(part["new"] for part in p.wiring_diagram()["items"])
