"""A cable with a tight moving bend and a two-wire run with different cuts."""
import brokenliquid as bl

part = bl.new_part()
pin = part.connection_point((0, 0, 0), "X", allowance=7)
pair = part.route(pin, (160, 0, 0), ["UL 1007 24 AWG"] * 2, colour="GN")
pair.set_cut(1, end=5, slack=5, step=5)
assert pair.cuts[0]["cut_length"] == 171 and pair.cuts[1]["cut_length"] == 185
cable = part.route((0, 30, 0), (90, 30, 0), "YSLY-OZ 2 x 0.5 mm²",
                   through=[(45, 75, 0)], smooth=False)
cable.set_cut(moving=True)
assert cable.tightest < 72 and cable.cuts[0]["required"] == 72
bl.run_command("view.fit")
