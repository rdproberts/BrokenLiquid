"""A split harness drawn with its true lengths on a compact sheet."""
import brokenliquid as bl
import tempfile
import os

part = bl.new_part()
a = part.connection_point((0, 0, 0), "X", name="J1")
b = part.connection_point((380, 0, 0), "-X", name="J2")
lead = part.route(a, b, ["UL 1007 24 AWG"] * 3, bend_radius=8, smooth=False)
lead.route_branch(0, .35, 0, (210, 85, 0))
lead.route_splice(1, .55, "Crimp", 14)
part.save(os.path.join(tempfile.mkdtemp(), "Loom.blpart"))
sheet = bl.new_drawing()
view = sheet.harness_view(part, style="compact", at=(210, 166))
assert len(view.harness_lines) >= 16
bl.run_command("view.fit")
