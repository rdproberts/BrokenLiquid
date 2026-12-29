"""Board snapshot, component references and a bottom placement."""
import brokenliquid as bl

p = bl.new_part()
p.board([(1, 0, 0), (2, 60, 0), (5, 60, 35), (3, 55, 40), (4, 0, 40)], 1.6,
        holes=[("H3", 5, 5, 3, True), ("H4", 50, 35, 4)],
        placements=[dict(reference="J1", value="Socket", at=(32, 30), box=((-4, -2), (4, 2)), height=6),
                    dict(reference="R1", value="100", at=(10, 20), box=((-2, -1), (2, 1)), height=1),
                    dict(reference="R2", value="100", at=(20, 20), box=((-2, -1), (2, 1)), height=1,
                         bottom=True, angle=90)])
assert len(p.bodies) == 4
bl.run_command("view.fit")
