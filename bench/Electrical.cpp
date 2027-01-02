// Included by scenarios() so all runners use the same timing and checks.
add("assembly.clearance", "Check clearance along a row of 100 components", [](Run& r) {
    const auto model = bench::clearanceRow();
    assembly::InterferenceResult result;
    r.time([&] { result = assembly::findInterferences(model, {}, {}, true, {.clearance = 0.5}); });
    r.check(bench::gapsCorrect(result), "The gaps or their closest points changed");
});

add("board.outline-case", "Widen a case by 5 mm with a board, connector opening and boss linked both ways", [](Run& r) {
    bench::SharedOutline pair;
    r.time([&] { pair.widen(); });
    r.check(pair.followed(), "The plate, opening or mounting boss did not follow");
});
add("assembly.context.return", "Raise the first of ten plates linked out and back", [](Run& r) {
    QTemporaryDir dir;
    auto stack = bench::returningPlates(dir.path(), 10);
    assembly::PartCache cache;
    assembly::rebuild(stack.model, cache, dir.path());
    bool ok = false;
    r.time([&] { ok = bench::raiseStack(stack.model, cache); });
    r.check(stack.problems.empty() && ok, "The last layer did not move with the first");
});
add("planar.fill", "Fill four copper layers around 500 parts", [](Run& r) {
    bench::FillBoard board;
    bench::FillBoard::Layers result;
    r.time([&] {
        board.prepare();
        result = board.calculate();
    });
    r.check(board.correct(result, false), "Copper is missing or covers a via");
}, 1000.0);
add("planar.refill", "Move one via and refill four copper layers", [](Run& r) {
    bench::FillBoard board;
    board.prepare();
    auto result = board.calculate();
    r.time([&] {
        board.moveVia();
        result = board.calculate();
    });
    r.check(board.correct(result, true), "The clearance did not follow the via");
});
// The frame trial needs a graphics context. Measure its preparation here on every machine.
add("board.view-data", "Prepare 100,000 tracks and pads for the board view", [](Run& r) {
    std::optional<board::Scene> scene;
    r.time([&] {
        scene.emplace();
        view_trial::fill(*scene);
    });
    r.check(view_trial::valid(*scene), "Wrong instance count or unnecessary upload");
});
add("board.view-pick", "Find what lies at 1,000 places of a board view with 100,000 shapes", [](Run& r) {
    board::Scene scene;
    view_trial::fill(scene);
    const auto order = view_trial::look().frontToBack();
    size_t found = 0;
    r.time([&] {
        found = 0;
        for (int i = 0; i < 1000; ++i) {
            found += !scene.at(view_trial::padAt(i * 49), 50'000, order).empty();
        }
    });
    r.check(found == 1000, "A pad was not found under the pointer");
});
add("board.view-change", "Change one of 100,000 shapes, light up another net, and list what the card is sent", [](Run& r) {
    board::Scene scene;
    view_trial::fill(scene);
    view_trial::Follower card;
    card.follow(scene);
    size_t sent = 0;
    int step = 0;
    r.time([&] {
        view_trial::change(scene, ++step);
        sent = card.follow(scene);
    });
    r.check(sent > 0 && sent < 10'000, "More was sent than what changed"); // of 5.2 million bytes
});
for (const auto scene : shove::scenes) {
    add(std::string("board.shove.") + shove::name(scene), "Advance and retract a track in 121 steps", [scene](Run& r) {
        const auto base = shove::fixture(scene);
        const shove::Stroke stroke(base);
        const auto tips = shove::motion();
        std::vector<shove::Frame> frames;
        r.time([&] { frames = shove::sweep(stroke, tips); });
        r.check(shove::checked(scene, base, tips, frames), "Wrong motion, clearance or connection");
    });
}
add("board.list-symbols", "List 5,000 symbols in a library", [](Run& r) {
    const auto text = bench::symbolLibraryText();
    QStringList names;
    r.time([&] { names = board::read::symbolNames(text); });
    r.check(bench::allSymbolsListed(names), "Missing library symbols");
});
add("board.read-text", "Read a board with 500 parts and 1,000 pads", [](Run& r) {
    const auto text = bench::boardText(500);
    board::read::BoardFile file;
    r.time([&] { file = board::read::readBoard(text); });
    r.check(bench::allPartsRead(file), "Missing parts or pads in the board file");
});
add("board.outline", "Write a layered board DXF with 500 drills", [](Run& r) {
    const auto card = bench::exchangeOutline();
    QByteArray data;
    r.time([&] { data = board::outlineDxf(card); });
    r.check(bench::outlineWritten(data), "Board outline layers, holes or arcs are missing");
});
add("board.idf", "Write and read an IDF pair with 500 placements", [](Run& r) {
    const auto original = bench::idfModel(109, 500);
    board::idf::Design result;
    r.time([&] { result = board::idf::read(board::idf::write(original)); });
    r.check(result == original, "IDF records changed during exchange");
});
add("fabrication.drills", "Write 10,000 plated and unplated holes", [](Run& r) {
    const auto hits = bench::drillGrid();
    fabrication::DrillFiles files;
    r.time([&] { files = fabrication::writeDrills(hits, 4); });
    r.check(bench::allHoles(files), "Incomplete drill files");
});
add("board.gerber-view", "Prepare 2,000 attributed flashes on the board canvas", [](Run& r) {
    board::GerberView view;
    bench::viewerSample(view);
    r.time([&] { view.build(); });
    r.check(bench::viewerReady(view), "A flash or its net was lost");
});
add("board.factory-files", "Make the files of a board with 500 parts and four layers", [](Run& r) {
    const auto design = bench::factoryBoard();
    std::vector<board::FactoryFile> files;
    r.time([&] { files = board::factoryFiles(design); });
    std::string names;
    for (const auto& file : files) names += " " + file.name.toStdString();
    r.check(files.size() == 12, "There are" + names); // all 13 but that of the unplated holes: it has none
    r.check(r.seconds < 10, "It takes more than 10 s");
});
add("board.factory-check", "Write, read back and compare the files of a board with 500 parts and four layers", [](Run& r) {
    board::BoardDocument document("Board", bench::factoryBoard());
    document.copper().fill();
    QTemporaryDir folder;
    QStringList files;
    r.time([&] { files = board::writeFactoryFiles(document, folder.path()); }); // it throws when something is different
    r.check(files.size() == 12, "Files are missing");
}, 10'000);
add("fabrication.gerber", "Write a layer of 50,000 strokes", [](Run& r) {
    const auto layer = bench::strokeLayer();
    std::string text;
    r.time([&] { text = fabrication::gerber::write(layer); });
    r.check(bench::allStrokes(text), "Missing Gerber strokes or extra apertures");
});
add("fabrication.read-layer", "Read 50,000 flashed shapes", [](Run& r) {
    const auto file = bench::layerSample();
    fabrication::read::Plot plot;
    r.time([&] { plot = fabrication::read::gerber(file); });
    r.check(bench::completeLayer(plot), "Incomplete layer");
});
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

add("board.rules", "Look up clearances for 100,000 pairs on two layers", [](Run& r) {
    const bench::RuleFixture board;
    planar::Length sum = 0;
    r.time([&] { sum = board.pairs(); });
    r.check(sum == 30'000'000'000LL, "Wrong clearance for a pair of classes");
});

add("board.hand-routing", "One track across 500 parts with 500 pointer moves", [](Run& r) {
    bench::CheckBoard model;
    board::Check rules;
    rules.follow(model.design);
    std::pair<int, int> result;
    r.time([&] { result = bench::handStroke(model, rules); });
    r.check(result.first == 500 && result.second > 0, "The pointer must move and some paths must stop");
}, 500 * 1000.0 / 60);

add("board.hand-drag", "Drag a piece among 500 parts and 21,000 tracks, 100 places of the pointer", [](Run& r) {
    bench::CheckBoard model;
    const board::BoardDocument board(QStringLiteral("Board"), model.design);
    const QUuid piece = board.design().layout.tracks.begin()->id;
    board.check();
    board.continuity();
    int looked = 0;
    r.time([&] { looked = bench::handDrag(board, piece); });
    r.check(looked == 100, "Each place has to be looked at");
}, 100 * 1000.0 / 60);

add("board.check", "Draw a track across 500 parts and 20,000 tracks with the rules checked, 200 frames", [](Run& r) {
    const bench::CheckBoard board;
    board::Check check;
    check.follow(board.design);
    bench::CheckBoard::Result result;
    r.time([&] { result = board.draw(check); });
    r.check(board.right(result), "The tracks do not stop where they have to");
});
add("board.check-follow", "The rule check of that board after one more track", [](Run& r) {
    bench::CheckBoard board;
    board::Check check;
    check.follow(board.design);
    board::Track track = *board.design.layout.tracks.begin();
    track.id = QUuid::createUuid();
    track.net = {}; // on another one, so it is in the way
    board.design.layout.tracks.put(track);
    r.time([&] { check.follow(board.design); });
    r.check(!check.at(track.id).empty(), "The new track is not known");
});
add("board.nets", "Nets of a circuit with 2,000 parts after one edit", [](Run& r) {
    const bench::Symbols symbols;
    auto circuit = bench::circuitOf(2000);
    circuit.nets = board::connect(circuit, symbols).nets;
    circuit.pages[0].lines.removeFirst();
    board::Connections result;
    r.time([&] { result = board::connect(circuit, symbols); });
    r.check(result.findings.isEmpty() && result.nets.size() > 1000 && result.nets.size() <= circuit.nets.size() + 1,
            "The nets are not what they were");
});

add("board.circuit-check", "The electrical check of a circuit with 2,000 parts after one edit", [](Run& r) {
    board::Design design = bench::CheckedCircuit(1000).design;
    board::CircuitCheck check;
    board::Drawn drawn = board::settle(design);
    const bool right = check.follow(design, drawn).isEmpty();
    design.circuit.pages[2].lines.removeFirst();
    drawn = board::settle(design);
    qsizetype found = 0;
    r.time([&] { found = check.follow(design, drawn).size(); });
    r.check(design.circuit.components.size() > 2000 && right && found > 0 && found < 4 && check.looked() < 4, "It found something else, or looked at all nets again");
});

add("board.chosen-net", "A net of 500 pins picked on its page, and what the page, the layout and the board in 3D show of it", [](Run& r) {
    board::BoardDocument document("Board", bench::sharedNet());
    bench::SchematicFixture canvas(document);
    board::LayoutScene scene;
    scene.follow(document.design());
    const QUuid line = document.circuit().pages.front().lines.back().id;
    board::Chosen chosen;
    board::LayoutShows layout;
    board::SolidShows solid;
    r.time([&] {
        chosen = board::chosenOnPage(document.design(), document.drawn(), document.circuit().pages.front().id, {line});
        canvas.owner.follow(chosen);
        layout = board::shownOn(scene, chosen);
        scene.scene().mark(board::Lit, layout.lit);
        solid = board::shownOnSolid(scene, chosen);
    });
    r.check(chosen.nets.size() == 1 && canvas.owner.shows().ends.size() == 500 && layout.lit.size() == 1 && !solid.copper.empty(), "Something of the net is missing");
}, 50);

add("board.find", "What is called R10 among 2,000 parts", [](Run& r) {
    const board::Design design = bench::boardOf(2000);
    std::size_t found = 0;
    r.time([&] { found = board::find(design, QStringLiteral("R10")).size(); });
    r.check(found > 10, "Not all are found");
}, 50);

add("board.rename-net", "Another name for a signal of a circuit with 2,000 parts, its places and what it joins", [](Run& r) {
    const bench::RenameTrial trial(2000);
    board::Design next = trial.before;
    board::Renaming done;
    r.time([&] { done = trial.run(next); });
    r.check(trial.right(done, next), "The nets are not what they were, or a place kept the old name");
});

add("board.layout-edit", "One track added to a board with 50,000, and what is still open", [](Run& r) {
    board::Design start = bench::boardOf(2000);
    bench::route(start, 50'000);
    const QUuid net = start.layout.tracks.begin()->net;
    board::BoardDocument document(QStringLiteral("Board"), std::move(start));
    const std::size_t before = document.continuity().open().size();
    std::size_t open = 1;
    r.time([&] {
        document.transact(QStringLiteral("Track"), [&](board::Design& d) {
            d.layout.tracks.put({.id = QUuid::createUuid(), .net = net, .from = {0, 0}, .to = {5'000'000, 5'000'000}});
            return true;
        });
        open = document.continuity().open().size();
    });
    r.check(before == 0 && open == 0 && document.design().layout.tracks.size() > 40'000, "Something is open that was joined");
});

add("board.layout-open", "What is joined on a board with 2,000 parts and 50,000 tracks, from nothing", [](Run& r) {
    board::Design design = bench::boardOf(2000);
    bench::route(design, 50'000);
    std::size_t open = 1;
    r.time([&] {
        board::Continuity continuity;
        continuity.follow(design);
        open = continuity.open().size();
    });
    r.check(open == 0, "Something is open that was joined");
});

add("board.arrange-labels", "The names and values of 2,000 parts on a board with 50,000 tracks, put in order", [](Run& r) {
    board::Design design = bench::boardOf(2000);
    board::ArrangedLabels done;
    r.time([&] { done = board::arrangeLabels(design, {.height = 800'000, .width = 120'000}); });
    r.check(done.placed + 2 * done.without.size() >= 2 * design.layout.placements.size(), "A part lost its reference or its value");
});

add("board.layout-view", "The layout of a board with 50,000 tracks, shown for the first time", [](Run& r) {
    bench::needFonts();
    board::Design design = bench::boardOf(2000);
    bench::route(design, 50'000);
    bench::dress(design);
    board::BoardDocument document(QStringLiteral("Board"), std::move(design));
    std::size_t shapes = 0;
    r.time([&] {
        ui::LayoutPage page(&document);
        shapes = page.follow();
    });
    r.check(shapes > 100'000, "Something of the board is not shown");
});

add("board.layout-look", "What a view of 50,000 tracks asks for in five steps: what is under the pointer, where it snaps to, and the names", [](Run& r) {
    bench::needFonts();
    board::Design design = bench::boardOf(2000);
    bench::route(design, 50'000);
    bench::dress(design);
    board::BoardDocument document(QStringLiteral("Board"), std::move(design));
    ui::LayoutPage page(&document);
    page.follow();
    const board::LayoutScene& layout = page.layout();
    const planar::Bounds all = layout.scene().bounds();
    const planar::Point middle{(all.low.x + all.high.x) / 2, (all.low.y + all.high.y) / 2};
    std::size_t names = 0, under = 0;
    r.time([&] { // from the whole board in 2,000 pixels to a few parts
        names = under = 0;
        for (const double part : {1.0, 0.5, 0.2, 0.05, 0.02}) {
            const planar::Point half{std::llround(part * static_cast<double>(all.high.x - middle.x)), std::llround(part * static_cast<double>(all.high.y - middle.y))};
            const double scale = 1000.0 / planar::toMm(half.x);
            names += layout.names({middle - half, middle + half}, page.look(), scale).size();
            under += layout.scene().at(middle, planar::fromMm(6.0 / scale), page.look().frontToBack()).size();
            layout.snap(middle, planar::fromMm(6.0 / scale), page.look(), page.snapping);
        }
    });
    r.check(names > 20 && under > 0, "Nothing is written on the copper");
});

add("board.layout-compare", "What the circuit and the layout of a board with 2,000 parts and 50,000 tracks say differently", [](Run& r) {
    const bench::UpdateBoard board;
    std::size_t found = 0;
    r.time([&] { found = board::compareWithCircuit(board.design).list.size(); });
    r.check(found > 20, "Nothing is different");
});
add("board.layout-update", "That layout brought up to date with its circuit", [](Run& r) {
    const bench::UpdateBoard board;
    board::Design updated;
    r.time([&] { updated = board::LayoutUpdate(board.design).apply({}).design; });
    r.check(bench::UpdateBoard::wrong(updated).isEmpty(), "The layout does not have what the circuit has");
});

add("board.layout-file", "Write and read a board with 50,000 tracks", [](Run& r) {
    board::Design design = bench::boardOf(2000);
    bench::route(design, 50'000);
    QTemporaryDir folder;
    const QString path = folder.filePath(QStringLiteral("board.blpcb"));
    board::LoadedDesign back;
    r.time([&] {
        board::saveDesign(design, path);
        back = board::loadDesign(path);
    });
    r.check(back.ok && back.design.layout == design.layout, "The file does not hold the same board");
});
add("board.copper-fill", "Fill the five copper areas of a four-layer board with 500 parts, from nothing", [](Run& r) {
    bench::CopperBoard board;
    r.time([&] { board::fillAll(board.design); });
    r.check(bench::CopperBoard::wrong(board.design).isEmpty(), "An area is empty, or covers what is not of its net");
}, 1000.0);
add("board.copper-refill", "The same areas after one via has moved", [](Run& r) {
    bench::CopperBoard board;
    board::Filler filler;
    filler.follow(board.design);
    filler.fill(board.design.fillings);
    r.time([&] {
        board.moveVia();
        filler.follow(board.design);
        filler.fill(board.design.fillings);
    });
    r.check(bench::CopperBoard::wrong(board.design).isEmpty() && board.isJoined(), "The copper did not follow the via");
});

add("board.outline-edge", "A dimension moves the edge of a board with 2,000 parts and 50,000 tracks, and what is outside now", [](Run& r) {
    bench::OutlineBoard board(2000, 50'000);
    const bool before = board.right() && board.document.outside().isEmpty();
    bool moved = false;
    r.time([&] { moved = board.moveEdge(-40.0); });
    r.check(before && moved && board.document.outside().size() > 100 && board.right(), "What is marked as outside is not");
});

add("board.package-bodies", "3D bodies of 30 kinds of packages, on 500 places", [](Run& r) {
    const auto packages = bench::thirtyPackages();
    std::vector<TopoDS_Shape> placed;
    r.time([&] {
        std::vector<kernel::PackageBody> kinds;
        for (const board::Package& p : packages) {
            kinds.push_back(kernel::packageBody(board::formOf(p)));
            kernel::triangulate(kinds.back().shape.shape, 0.05, 0.5);
        }
        placed.clear();
        for (std::size_t i = 0; i < 500; ++i) {
            gp_Trsf at;
            at.SetTranslation(gp_Vec(20.0 * static_cast<double>(i % 25), 20.0 * static_cast<double>(i / 25), 0.0));
            placed.push_back(kinds[i % kinds.size()].shape.shape.Moved(TopLoc_Location(at)));
        }
    });
    r.check(placed.size() == 500 && placed[0].IsPartner(placed[30]), "The bodies are not shared");
});
add("board.step-finished", "STEP of a finished board with 500 parts", [](Run& r) {
    QTemporaryDir dir;
    const auto path = dir.filePath("board.step").toStdWString();
    const auto design = bench::stepBoard500();
    kernel::ExportResult result;
    r.time([&] { result = board::exportBoard(design, path, kernel::ExportFormat::Step); });
    r.check(result.ok && result.bodies == 501 && result.shapes < 501, "The plate or its repeated parts are missing");
});

add("board.step-copper", "STEP of a board with 50 parts and the copper of 2,000 tracks", [](Run& r) {
    QTemporaryDir dir;
    const auto path = dir.filePath("board.step").toStdWString();
    const auto design = bench::solidBoard(50, 2'000);
    kernel::ExportResult result;
    r.time([&] { result = board::exportBoard(design, path, kernel::ExportFormat::Step, {.copper = true}); });
    r.check(result.ok && result.bodies > 100, "The copper of the nets is missing");
    const auto size = QFileInfo(QString::fromStdWString(path)).size() / 1'000'000;
    r.check(size < 60, "The file has " + std::to_string(size) + " MB");
});

add("board.solid-open", "The 3D board of a file with 500 parts and 20,000 tracks, with its copper and print", [](Run& r) {
    QTemporaryDir dir;
    const auto path = dir.filePath("board.blpcb");
    const auto design = bench::solidBoard(500, 20'000);
    const bool saved = board::saveDesign(design, path);
    board::LoadedSolid loaded;
    std::size_t triangles = 0;
    r.time([&] {
        loaded = board::loadSolid(path);
        triangles = loaded.part ? bench::trianglesOf(*loaded.part) : 0;
    });
    r.check(saved && loaded.part && loaded.part->bodies.size() == design.layout.placements.size() + 1 && triangles > 100'000, "Parts or copper are missing");
});
add("board.solid-move", "One of 500 parts moved, and the 3D board follows", [](Run& r) {
    bench::SolidMove board(500, 0);
    r.time([&] { board.moveOne(); });
    r.check(board.onlyOneMoved(), "More than the moved part was made again, or that was not");
});
add("board.solid-print", "One more of 20,000 tracks, and the copper and print of the 3D board follow", [](Run& r) {
    bench::SolidMove board(500, 20'000);
    const auto before = bench::trianglesOf(*board.solid.part());
    std::size_t after = 0;
    r.time([&] {
        board.addTrack();
        after = bench::trianglesOf(*board.solid.part());
    });
    r.check(after > before && board.solid.part()->bodies.size() == board.before->bodies.size(), "The track is not there");
});

add("board.connectors", "A board with 40 connectors of 20 pins is read for a wiring project, and compared with what that knew", [](Run& r) {
    QTemporaryDir dir;
    const auto path = dir.filePath("plugs.blpcb");
    bench::ConnectorBoard made(40, 20);
    electrical::Project project;
    const auto device = project.devices.emplaceBack().id;
    project = electrical::updateBoard(project, device, board::connectorPins(made.design));
    made.swap(3, 1, 2);
    const bool saved = board::saveDesign(made.design, path);
    QString error;
    QList<electrical::BoardChange> changes;
    r.time([&] { changes = electrical::boardChanges(project, device, board::connectorPins(path, error)); });
    r.check(saved && project.devices.front().pins.size() == 800 && changes.size() == 2, "The swap was not found");
});

add("route.along", "Route 200 wires on 300 prepared stretches", [](Run& r) {
    auto model = bench::loomPaths();
    route::Allocation result;
    r.time([&] { result = route::along(model.paths, model.wires); });
    r.check(bench::allAlong(result), "A wire missed the straight run or exceeded capacity");
});
add("route.shape", "Refit 200 smooth wires through ten clips after a clip moves", [](Run& r) {
    auto paths = trial::harness(false);
    const double before = paths.front().length;
    r.time([&] { paths = trial::harness(true); });
    r.check(trial::movedCleanly(paths, before), "A wire missed the moved clip or bent too tightly");
});
add("route.harness-arrange", "Lay out forty connectors and place the dimensions of all runs", [](Run& r) {
    drawing::HarnessDiagram graph{trial::loom(4)};
    drawing::DrawingModel model;
    drawing::Sheet& sheet = model.sheets.emplace_back();
    drawing::View& view = sheet.views.emplace_back();
    view.kind = drawing::ViewKind::Harness;
    view.harness.single = true;
    view.part = std::make_shared<doc::PartModel>();
    drawing::layHarness(view, model, sheet, graph);
    r.time([&] {
        drawing::arrangeHarness(view, {drawing::HarnessAction::Again, {}});
        drawing::layHarness(view, model, sheet, graph);
        sheet.annotations = drawing::harnessDimensions(view, {}, {}, 2, true);
        drawing::resolveAnnotations(model, sheet);
        drawing::arrange(model, sheet, drawing::lengthsOf(sheet, view.id));
    });
    r.check(sheet.annotations.size() == graph.graph.segments.size() + 1, "A run or the overall length is missing");
});
add("route.harnessView", "Make a full-size harness view of forty connectors", [](Run& r) {
    drawing::HarnessDiagram graph{trial::loom(4)};
    drawing::View view;
    view.kind = drawing::ViewKind::Harness;
    view.harness.single = true;
    drawing::Sheet sheet;
    r.time([&] {
        view.picture.reset();
        drawing::layHarness(view, {}, sheet, graph);
    });
    r.check(view.picture->angles.size() == graph.graph.segments.size() && !view.projection->box.isEmpty(),
            "The drawing lost part of the harness");
});
add("route.flatten", "Lay out a harness with 200 connectors and their tables", [](Run& r) {
    const auto harness = trial::row(99);
    route::flat::Layout layout;
    r.time([&] { layout = route::flat::flatten(harness); });
    r.check(trial::fullRow(layout), "The flattened harness lost a connector or changed a length");
});
add("electrical.harness-highlight", "Highlight each of 200 wires in a harness", [](Run& r) {
    bench::HarnessFixture fixture;
    fixture.make("Loom", 1, 200);
    const auto scene = fixture.view();
    size_t hits = 0;
    r.time([&] { hits = fixture.highlight(scene); });
    r.check(hits == 200 && scene.unrouted.isEmpty() && scene.lines.size() == 1, "A wire lost its bundle");
});
add("electrical.read-harness", "Read the text of 5,000 connections", [](Run& r) {
    const auto text = QString::fromUtf8(electrical::exchange::harnessText(bench::wiringProject()));
    electrical::exchange::Changes change;
    r.time([&] { change = electrical::exchange::preview({}, electrical::exchange::textInput(text)); });
    r.check(change.table.added.size() == 5000 && electrical::signalsOf(change.table.project).groups.size() == 100,
            "The harness has lost connections");
});

add("electrical.diagram", "Lay out and draw 200 wires with their connector boxes", [](Run& r) {
    const auto project = bench::wiringRack();
    electrical::WiringDiagram diagram;
    r.time([&] { diagram = electrical::wiringDiagram(project); });
    r.check(bench::rackComplete(diagram), "Lost a pin or wire in the wiring diagram");
});
add("electrical.wiring-check", "Check a wiring project with 5,000 wires", [](Run& r) {
    electrical::WiringDocument document("Plant", bench::rightProject(360));
    const auto edit = [&](const QString& number) {
        document.transact("Number", [&](electrical::Project& p) {
            p.wires[7].number = number;
            return true;
        });
    };
    edit("X7");
    QList<electrical::WiringFinding> found;
    r.time([&] { found = electrical::wiringFindings(document); });
    r.check(document.project().wires.size() == 5'040 && found.isEmpty(), "It finds something in a right project");
}, 100);
add("electrical.reports", "Build all reports for 5,000 wires", [](Run& r) {
    const auto project = bench::wiringProject();
    size_t lines = 0;
    r.time([&] {
        for (const auto& name : electrical::presets())
            lines += electrical::reportRows(project, reportSpec(project, name), {}).size();
    });
    r.check(lines == 15409, "Expected every device, wire and terminal, the stock rows and seven headings");
});

add("electrical.import-connections", "Import a table of 5,000 wires", [](Run& r) {
    const auto csv = electrical::table::csvOf(bench::wiringProject());
    electrical::table::Preview result;
    r.time([&] { result = electrical::table::preview({}, electrical::table::read(csv).mapped()); });
    r.check(result.issues.isEmpty() && result.added.size() == 5000 &&
                electrical::signalsOf(result.project).groups.size() == 100, "The imported wiring has lost connections");
});

add("electrical.edit-connection", "Change one cell in a table of 5,000 wires", [](Run& r) {
    electrical::WiringDocument document("Panel", bench::wiringProject());
    electrical::table::Row row;
    row.id = document.project().wires.last().id;
    row.cells[electrical::table::Colour] = "GY";
    QList<electrical::table::Cells> shown;
    r.time([&] {
        auto change = electrical::table::preview(document.project(), {row});
        document.transact("Edit connections", [&](electrical::Project& p) {
            p = std::move(change.project);
            return true;
        });
        shown = electrical::table::rowsOf(document.project());
    });
    r.check(shown.size() == 5000 && shown.last()[electrical::table::Colour] == "GY", "The edit was lost");
});

add("electrical.open", "Open a wiring project with 5,000 wires", [](Run& r) {
    QTemporaryDir dir;
    const auto path = dir.filePath("panel.blelec");
    const auto kind = electrical::wiringKind();
    electrical::WiringDocument source("Panel", bench::wiringProject());
    QString error;
    if (!kind.write(source, path, &error)) {
        r.check(false, error.toStdString());
        return;
    }
    assembly::PartCache cache;
    doc::DocumentKind::Owned loaded;
    r.time([&] { loaded = kind.read({path, "Panel", path}, cache, &error); });
    const auto* d = qobject_cast<const electrical::WiringDocument*>(loaded.get());
    r.check(d && d->project().wires.size() == 5000 && d->connections().groups.size() == 100,
            "The wiring project lost wires or signals");
});
add("electrical.symbol", "Arrange and check a 100-pin symbol", [](Run& r) {
    bool ok = false;
    r.time([&] {
        auto table = electrical::pinTable("Number,Name,Kind\n1-50,D,in\n51-100,Q,out");
        auto symbol = electrical::fromPins("Register", table);
        ok = symbol.units.size() == 1 && symbol.units[0].pins.size() == 100 && electrical::faultsOf(symbol).isEmpty();
    });
    r.check(ok, "The pin table lost a pin or failed the symbol check");
});

add("electrical.signals", "Move one end and find signals for 5,000 wires", [](Run& r) {
    const auto project = bench::wiringProject();
    electrical::Connections result;
    r.time([&] { result = bench::joinRuns(project); });
    r.check(bench::runsJoined(project, result), "The two runs did not join or the spare pin stayed connected");
});

add("route.branches-drag", "Move the clip of a 40-wire harness for 30 frames", [](Run& r) {
    const auto a = bench::branchedHarness();
    bool ok = false;
    r.time([&] { ok = bench::dragHarness(a); });
    r.check(ok, "A branch vanished while dragging");
}, 1000.0);
add("route.branches-build", "Refit a 40-wire harness on releasing a clip", [](Run& r) {
    auto a = bench::branchedHarness();
    bool ok = false;
    r.time([&] { ok = bench::rebuildHarness(a); });
    r.check(ok, "The harness did not follow the clip");
});
add("route.moving-cables", "Ten moving cables over 500 steps", [](Run& r) {
    const auto assembly = bench::wiredLid(10);
    const auto motion = bench::slideCables(assembly, 500);
    std::vector<bl::assembly::MovingCable> cables;
    r.time([&] { cables = bl::assembly::checkCables(assembly, motion); });
    r.check(bench::checkedCables(cables), "The wires did not follow the full travel");
});

add("route.lid", "Refit 200 wires after a terminal strip moves", [](Run& r) {
    auto a = bench::wiredLid();
    r.time([&] { bench::openLid(a); });
    r.check(bench::lidFollowed(a), "The 200 wires did not all reach the lid");
});

add("route.cut-list", "Group 50 routed wire cuts into the assembly parts list", [](Run& r) {
    const auto harness = bench::cutHarness();
    std::vector<assembly::BomItem> rows;
    r.time([&] { rows = assembly::billOfMaterials(harness); });
    r.check(rows.size() == 1 && rows.front().cuts.size() == 50 && rows.front().length() == 15300,
            "Expected 50 cuts of 306 mm");
});

add("route.cable-drag", "Move a guide and fit 30 previews of a 40-wire bundle", [](Run& r) {
    auto draft = bench::cableDraft();
    bool followed = false;
    r.time([&] { followed = bench::moveCablePoint(draft); });
    r.check(followed, "The draft did not follow the point");
}, 1000.0);

add("route.leads", "Move one clip among 50 routes with five clips each", [](Run& r) {
    auto m = bench::leads();
    r.time([&] { bench::shiftClip(m); });
    r.check(bench::leadsFollowed(m), "The routes lost a solid or missed a clip");
});

add("route.bundles", "Size 100 different bundles of up to 12 wires", [](Run& r) {
    const auto bundles = bench::bundles();
    double sum = 0;
    r.time([&] {
        for (const auto& wires : bundles) {
            sum += route::bundleDiameter(wires);
        }
    });
    r.check(sum > 100 * 2.0 && sum < 100 * 30.0, "The bundles are not what they were");
});

add("acceptance.controller", "Fit a controller, reload the board and read the revised DXF", [](Run& r) {
    QTemporaryDir dir;
    bool correct = false;
    r.time([&] { correct = dir.isValid() && bench::fitController(dir.filePath("Controller.board_pcb")); });
    r.check(correct, "The connector, support posts or exported outline did not follow the board");
});

add("board.housing", "Move a board with a linked opening and two mounting bosses", [](Run& r) {
    bench::BoardHousing model(bench::housingBoard());
    model.build();
    r.time([&] { model.move(); });
    r.check(model.followed(), "The opening and fixing bosses must follow the board");
});

add("board.step", "Read and build a STEP board with 300 parts", [](Run& r) {
    QTemporaryDir dir;
    const auto file = dir.filePath("panel.step");
    bench::writeStepBoard(file);
    doc::Document part(doc::DocumentType::Part, "Card");
    r.time([&] { board::applyBoard(part, board::fromFile(file)); });
    r.check(bench::stepBoardCorrect(part.model()), "The STEP plate or its 300 placements were lost");
});

add("board.reload", "Read, compare and reload a linked board with 500 parts", [](Run& r) {
    QTemporaryDir dir;
    bench::LinkedBoard board(dir.filePath("parts.board_pcb"));
    r.time([&] { board.reload(); });
    r.check(board.correct(), "The board did not report progress or move the last part");
}, 5000.0);

add("rebuild.board-500", "Build a board with 500 parts and move one part", [](Run& r) {
    auto model = bench::boardArray();
    r.time([&] { bench::buildAndMove(model); });
    r.check(bench::boardMoved(model), "The last board part did not move or the parts lost their shared shape");
});

add("electrical.header", "Make a two-row header with twenty pins per row", [](Run& r) {
    const auto& header = doc::fittingFamily(QStringLiteral("header"))->choices.back();
    std::optional<doc::PartModel> model;
    r.time([&] { model = doc::fittingPart(header, nullptr); });
    r.check(model && model->bodies.size() == 1 && model->connections.size() == 1 &&
                model->connections[0].pins.size() == 40, "The header lost pins or its body");
});

add("electrical.plug", "Fit and solve a twenty-pin connector pair", [](Run& r) {
    auto model = bench::connectorPair();
    r.time([&] { bench::joinPair(model); });
    r.check(bench::joinedPair(model), "The socket must hold the plug and connect twenty pins");
});

add("electrical.find-pins", "Find pins among 5,000 faces", [](Run& r) {
    doc::BuildState state;
    state.bodies.emplace_back().shape.shape = bench::largeHeader();
    std::vector<doc::PinGroup> groups;
    r.time([&] { groups = doc::findPins(state); });
    r.check(!groups.empty() && groups.front().ends.size() == 832 && groups.front().columns == 32 &&
                groups.front().rows == 26, "The grid of pin ends was lost");
});

add("rebuild.connector-200", "Rebuild a connector of 200 pins after its numbering changed", [](Run& r) {
    bench::Header header;
    header.perRow = 100;
    doc::PartModel model;
    doc::addImport(model, header.shape(), QStringLiteral("Header"), {}, {});
    model.features.push_back(header.connection());
    doc::rebuild(model);
    const doc::PartModel before = model;
    model.features.back().connection.order = doc::PinOrder::Zigzag;
    r.time([&] { doc::rebuild(model, &before); });
    r.check(model.connections.size() == 1 && model.connections[0].pins.size() == 200 &&
                model.connections[0].pins.back().at.Distance(header.end(1, 99)) < 1e-6, "The pins are not where they were");
});
add("board.wire-drag", "Drag 50 wired symbols on a page of 200, 60 steps", [](Run& r) {
    bench::needFonts();
    board::BoardDocument document("Wires", bench::wiredPage());
    bench::SchematicFixture canvas(document);
    canvas.takeFifty(document.circuit().pages.front());
    r.time([&] { canvas.dragFifty(); });
    canvas.drop();
    r.check(document.circuit().nets.size() == 100 && document.circuit().pages.front().symbols[98].pose.at.y == 59 * electrical::kGrid &&
                document.circuit().pages.front().lines.size() == 150, "A wire did not follow the group");
}, 1000);

add("board.page-drag", "Drag one symbol over a page with 200, 100 steps", [](Run& r) {
    bench::needFonts();
    board::BoardDocument document("Page", bench::schematicOf(200));
    bench::SchematicFixture canvas(document);
    const planar::Point at = document.circuit().pages.front().symbols.at(77).pose.at;
    const drawing::P2 from{planar::toMm(at.x), planar::toMm(at.y)};
    canvas.press(from);
    r.time([&] {
        for (int i = 1; i <= 100; ++i) {
            canvas.dragTo({from.x + 2.54 * (i % 40), from.y - 2.54 * (i % 23)});
        }
    });
    const QImage dragged = canvas.image;
    canvas.drop();
    r.check(dragged == canvas.full(), "What is seen while dragging is not what comes out");
}, 400);

add("board.pages-pdf", "Write a circuit of 100 pages as a PDF with links and bookmarks", [](Run& r) {
    bench::needFonts();
    const board::Design design = bench::pagesDesign(100);
    QTemporaryDir folder;
    const QString path = folder.filePath(QStringLiteral("pages.pdf"));
    QStringList files;
    QString error;
    r.time([&] { files = board::exportPages(design, QStringLiteral("Pages"), path, {}, &error); });
    r.check(files.size() == 1 && error.isEmpty() && QFileInfo(path).size() > 100'000, "The PDF was not written");
}, 4000);

add("board.parts-list", "Number 2,000 parts again, group them and lay out their list as tables", [](Run& r) {
    bench::needFonts();
    const board::Design before = bench::partsDesign(2000, 1);
    board::Design design;
    std::vector<board::PartsRow> rows;
    std::vector<board::LaidTable> tables;
    r.time([&] {
        design = before;
        board::renumber(design.circuit, board::renumbered(design, board::Renumber::All));
        rows = board::partsOf(design);
        board::addTablePages(design);
        tables = board::partsTables(design);
    });
    std::size_t parts = 0;
    for (const board::PartsRow& row : rows) parts += row.uses.size();
    int shown = 0;
    for (const board::LaidTable& table : tables) shown += table.rows;
    r.check(parts == board::usesOf(before.circuit).size() && shown == static_cast<int>(rows.size()) && design.layout == before.layout,
            "The list does not have every part once");
}, 400);

add("board.library-search", "Search 10,000 components, a letter at a time (10 letters)", [](Run& r) {
    const auto library = board::Library::of(QStringLiteral("Many"), bench::manyParts(10'000));
    const QString text = QStringLiteral("10k 0603 r");
    std::vector<board::FoundPart> found;
    r.time([&] {
        for (int i = 1; i <= text.size(); ++i) {
            found = board::PartSearch::in({library}, text.first(i));
        }
    });
    r.check(!found.empty() && found.front().value == u"10k" && found.front().part->name.contains(u"0603"), "The resistor is not found");
}, 300.0);
add("board.starter-load", "Open all starter components, symbols, footprints and bodies", [](Run& r) {
    int complete = 0;
    r.time([&] { complete = bench::readStarter(); });
    r.check(complete >= 100, "Missing starter components");
});
add("board.make-component", "Make a dual amplifier from eight pins and a starter package", [](Run& r) {
    board::WholePart made;
    r.time([&] { made = bench::dualAmplifier(); });
    r.check(board::faultsOf(made).empty() && made.footprints.contains("SOIC-8"), "Incomplete amplifier");
});
add("board.library-read", "Read a library with 10,000 components", [](Run& r) {
    QTemporaryDir dir;
    bench::writeParts(dir.path(), bench::manyParts(10'000));
    std::shared_ptr<const board::Library> library;
    r.time([&] { library = board::Library::read(dir.path()); });
    r.check(library->parts().size() == 10'001 && library->faults().isEmpty(), "Components are missing");
});

add("board.library-review", "Check a library and preview a pad correction under 100 tracks", [](Run& r) {
    bench::ReviewFixture fixture;
    std::optional<board::LibraryReview> review;
    board::LibraryIssues issues;
    r.time([&] {
        issues = board::checkLibrary(*fixture.libraries.entry(fixture.library)->library);
        review.emplace(fixture.design, fixture.libraries);
    });
    r.check(issues.empty() && fixture.matches(*review), "The pad correction lost a track end");
});

add("board.model-footprint", "Measure and seat a header with 40 square pins", [](Run& r) {
    const auto shape = bench::Header{20, 2}.shape();
    board::FootprintWork work;
    r.time([&] { work = bench::headerLands(shape); });
    r.check(bench::headerFits(work), "The pins do not fit the holes");
});

add("board.footprint-grid", "Place, dimension and undo on a 400-pad grid", [](Run& r) {
    board::FootprintEdit edit("Grid");
    r.time([&] { edit = bench::footprintGrid(); });
    r.check(bench::gridFits(edit), "The grid lost a pad or a number");
});
