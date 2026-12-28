// Included by scenarios() so all runners use the same timing and checks.
add("assembly.bom-length", "Group 1,000 cuts of ten kinds of stock", [](Run& r) {
    std::vector<assembly::BomLength> cuts;
    for (int i = 0; i < 1000; ++i) {
        cuts.push_back({QString::number(i % 10), QStringLiteral("Tube"), 100.0 + i / 10});
    }
    assembly::AssemblyModel model;
    std::vector<assembly::BomItem> items;
    r.time([&] { items = assembly::billOfMaterials(model, assembly::BomKind::TopLevel, false, cuts); });
    r.check(items.size() == 10 && std::ranges::all_of(items, [](const auto& row) {
                return row.cuts.size() == 100 && row.length() == 14950.0;
            }), "Wrong stock quantities");
});

add("assembly.frame-mates", "Place 50 parts by their coordinate systems", [](Run& r) {
    assembly::AssemblyModel model;
    auto base = std::make_shared<doc::PartModel>();
    auto plug = std::make_shared<doc::PartModel>();
    const QUuid socket = QUuid::createUuid();
    plug->csystems.push_back({socket, gp_Ax3(gp_Pnt(2, 0, 0), gp::DZ(), gp::DX())});
    model.components.emplace_back().part = base;
    model.components.front().fixed = true;
    for (int i = 0; i < 50; ++i) {
        const QUuid id = QUuid::createUuid();
        base->csystems.push_back({id, gp_Ax3(gp_Pnt(10 * i, 0, 0), gp::DZ(), gp::DY())});
        auto& c = model.components.emplace_back();
        c.part = plug;
        c.placement.position = gp_XYZ(10 * i, 5, 1);
        auto& refs = model.mates.emplace_back().refs;
        refs[0].kind = refs[1].kind = assembly::MateRef::Kind::Datum;
        refs[0].component = model.components.front().id;
        refs[1].component = c.id;
        refs[0].datum = {id, "frame"};
        refs[1].datum = {socket, "frame"};
    }
    r.time([&] { assembly::solve(model); });
    for (int i = 0; i < 50; ++i) {
        const auto& c = model.components[i + 1];
        r.check(model.mates[i].state == assembly::MateState::Ok && c.freedom == 0 &&
                    gp_Pnt(c.placement.position).Distance(gp_Pnt(10 * i, -2, 0)) < 1e-5,
                "A coordinate system did not line up");
    }
});
