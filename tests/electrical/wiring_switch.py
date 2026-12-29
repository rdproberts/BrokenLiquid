"""Window smoke test with Offer electrical work off and no other open documents."""
import brokenliquid as bl

commands = {"file.new.electrical", "electrical.device", "electrical.link"}
assert commands.isdisjoint(bl.commands())
project = bl.new_electrical()
assert commands.issubset(bl.commands())
project.close()
assert commands.isdisjoint(bl.commands())
