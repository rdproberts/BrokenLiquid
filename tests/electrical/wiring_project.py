"""A sensor, its supply and a branch to a second plug in one wiring project."""
import brokenliquid as bl

project = bl.new_electrical()
plug = project.add_device("J1", "Supply plug")
sensor = project.add_device("B1", "Sensor")
second = project.add_device("J2", "Service plug")
branch = project.add_splice("S1")
feed = project.add_pin(plug, "1", "Supply", "power-output")
wires = [
    project.add_wire(feed, branch, "W1"),
    project.add_wire(branch, project.add_pin(sensor, "1", "Supply", "power-input"), "W2"),
    project.add_wire(branch, project.add_pin(second, "1", "Supply", "passive"), "W3"),
]
project.name_signal(feed, "Supply")
project.add_cable("C1", wires[1:])
project.add_harness("Sensor loom", wires)
assert len(project.signals) == 1 and len(project.wires) == 3
