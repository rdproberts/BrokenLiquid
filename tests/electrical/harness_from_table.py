"""Two harnesses, with one wire left to route."""
import tempfile
import brokenliquid as bl

folder = tempfile.mkdtemp() + "/"
a = bl.new_assembly()
for tag, direction, x in (("J1", "X", 0), ("J2", "-X", 110)):
    plug = bl.new_part()
    plug.box(8, 48, 10)
    side = 4 if x == 0 else -4
    plug.connection_point((side, -18, 5), direction, last=(side, 18, 5),
                          per_row=10, name="Contacts", pins=[f"P{i+1}" for i in range(10)])
    plug.save(folder + tag + ".blpart")
    a.insert(plug, at=(x, 0, 0), fixed=True)
    plug.close()
a.save(folder + "Bench.blasm")
e = bl.new_electrical(a)
for i in range(1, 11):
    e.connect(f"J1.{i}", f"J2.{i}", wire=f"W{i}", type="UL 1007 24 AWG",
              colour=("RD", "GN", "BU")[i % 3], cable="C1" if i < 3 else "",
              harness="Left" if i <= 5 else "Right" if i <= 9 else "")
for tag in ("J1", "J2"):
    e.bind_device(tag)
e.harness("Left")
e.harness("Right")
assert e.unrouted == ["W10"]
e.save(folder + "Harness.blelec")
a.save()
a.activate()
bl.run_command("view.fit")
e.activate()
bl.run_command("electrical.harness")
