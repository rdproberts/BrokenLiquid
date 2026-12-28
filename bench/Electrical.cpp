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

add("drawing.canvas-hit", "Pick a stroke on a page of 5,000 items", [](Run& r) {
    bench::CanvasFixture owner;
    ui::CanvasPage page(owner);
    page.reload();
    ui::SheetHit hit;
    r.time([&] { hit = page.hit({151, 76}, 0.5); });
    r.check(hit.annotation == owner.display.items[owner.middle].owner, "Picked the wrong item");
});

add("drawing.canvas-patch", "Move and repaint one of 5,000 items", [](Run& r) {
    bench::CanvasFixture owner;
    ui::CanvasPage page(owner);
    page.reload();
    auto image = owner.full(page);
    size_t count = 0;
    r.time([&] { count = owner.repair(page, image); });
    r.check(count > 0 && count < 100 && image == owner.full(page), "Partial repaint differs from full page");
});
