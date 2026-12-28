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

add("planar.copper", "Fill a 100 mm square around 2,000 pads of all shapes", [](Run& r) {
    const copper::Pour trial(true);
    planar::Area result;
    r.time([&] { result = trial.fill(); });
    r.check(result.area() > 0.5 * trial.board.area() && result.rings().size() > 100, "The copper is not what it was");
});

add("planar.tracks", "Join 10,000 track outlines into 100 rows", [](Run& r) {
    const auto tracks = copper::tracks();
    planar::Area result;
    r.time([&] { result = planar::Area::join(tracks); });
    r.check(copper::correctTracks(result), "Expected 100 continuous tracks");
});
