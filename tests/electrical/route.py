"""Two leads and a cable for checking the tube walls, stripes and straight exits."""
import brokenliquid as bl

part = bl.new_part()
wire = "UL 1007 24 AWG"
a = part.connection_point((0, 0, 0), "X", straight=12)
b = part.connection_point((120, 0, 0), "-X", straight=12)
clip = part.clip_point((60, 16, 0), "X")
lead = part.route(a, b, wire, through=[clip], colour="GNYE")
assert lead.route_length > 120
part.route((0, -10, 0), (120, -10, 0), wire, through=[(60, -22, 0)],
           bend_radius=12, smooth=False, colour="RD")
part.route((0, -34, 0), (120, -34, 0), "YSLY-OZ 2 x 0.5 mm²")
assert len(part.bodies) == 3
bl.run_command("view.fit")
