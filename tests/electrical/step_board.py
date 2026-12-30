"""Insert a STEP assembly as one board with an exact round socket."""
import tempfile
import brokenliquid as bl

folder = tempfile.mkdtemp() + "/"
plate = bl.new_part()
plate.box(60, 40, 1.6)
plate.save(folder + "plate.blpart")
plug = bl.new_part()
plug.cylinder(6, 8)
plug.save(folder + "socket.blpart")
source = bl.new_assembly()
source.insert(plate)
source.insert(plug, at=(12, 8, 1.6)).name = "J1"
path = folder + "sample.step"
source.export(path)
a = bl.new_assembly()
c = a.insert_board(path)
row, = c.board_parts
assert row["model"] and not row["guessed"] and row["reference"] == "J1", row
assert row["at"] == (12, 8), row
bl.run_command("view.fit")
