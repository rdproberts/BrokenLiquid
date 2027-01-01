"""A small board: GND runs from R1 over a via to R2 on the other side. Drive is still open from R1 to R3, with GND in the way."""
import brokenliquid as bl

board = bl.new_board()
page = board.page(1)
one, two, three = [page.place("resistor", at=(x, 70), footprint="Pair") for x in (50, 100, 150)]
for part, pin, net in ((one, "1", "Drive"), (one, "2", "GND"), (two, "1", "GND"), (three, "1", "Drive")):
    page.label(net, at=part.pins[pin])
board.add_footprint({"name": "Pair", "pads": [
    {"number": str(i + 1), "shape": "rectangle", "at": [x, 0], "size": [1.6, 2.2]}
    for i, x in enumerate((-2, 2))]})
board.set_rectangle(50, 30)
board.rules.set({"clearance": 0.3, "track_width": 0.5, "via_diameter": 1.0, "via_hole": 0.5})
a = board.place("R1", at=(8, 8))
b = board.place("R2", at=(40, 22), side="bottom")
board.place("R3", at=(34, 6))
board.track("GND", [a.pads[1].at, (24, 20)], style="rounded")
board.via("GND", (24, 20))
board.track("GND", [(24, 20), b.pads[0].at], layer="bottom-copper", style="45")
assert [line.net for line in board.open_connections] == ["Drive"], board.open_connections
bl.run_command("board.layout")
bl.run_command("view.fit")
