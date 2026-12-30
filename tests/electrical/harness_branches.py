"""Three drops and a crimp on a shared trunk."""
import brokenliquid as bl

part = bl.new_part()
run = part.route((0, 0, 0), (400, 0, 0), ["UL 1007 24 AWG"] * 4,
                 bend_radius=10, smooth=False, colour="RD")
for i, (segment, fraction) in enumerate(((0, .25), (1, 1 / 3), (3, .5))):
    run.route_branch(segment, fraction, i, (150 + 100 * i, -80 if i == 1 else 80, 0))
run.route_splice(0, .5, "Crimp", 14)
assert len(run.route_segments) == 8 and len(run.wire_paths) == 8
assert len(part.bodies) == 1
low, high = part.bodies[0].bounds
assert high[0] > 399 and low[1] < -80 and high[1] > 80  # with all its branches
bl.run_command("view.fit")
