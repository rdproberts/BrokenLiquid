#include "bench/LibraryFixture.h"
#include "board/BoardDocument.h"
#include "board/DesignFile.h"
#include "board/Taken.h"
#include "core/Settings.h"

#include <gtest/gtest.h>

#include <QEventLoop>
#include <QGuiApplication>
#include <QThread>
#include <QTemporaryDir>
#include <QTimer>

#include <chrono>

namespace bl::board {
namespace {

// Windows holds a folder for a moment after the last one who watched it is gone.
bool moved(const QString& from, const QString& to) {
    for (int wait = 0; wait < 40; ++wait) {
        if (QDir().rename(from, to)) return true;
        QThread::msleep(50);
    }
    return false;
}


using bench::partOf;
using bench::resistorFamily;
using electrical::amountOf;
using electrical::sameAmount;

TEST(ElectricalQuantity, ValuesAsPeopleWriteThem) {
    using enum Quantity;
    const auto is = [](const char* text, Quantity quantity, double expected) {
        const auto amount = amountOf(QString::fromUtf8(text), quantity);
        EXPECT_TRUE(amount && sameAmount(*amount, expected)) << text << " " << amount.value_or(-1);
    };
    for (const char* text : {"4k7", "4.7k", "4,7 k", "4700", "4.7 k\xCE\xA9", "4.7k\xE2\x84\xA6", "4k7\xCE\xA9", "4.7 kOhm", "4K7", "4700R", "4.70k"}) {
        is(text, Resistance, 4700);
    }
    is("1R5", Resistance, 1.5), is("0R", Resistance, 0), is("10m", Resistance, 0.01), is("10M", Resistance, 1e7), is(".5", Resistance, 0.5);
    for (const char* text : {"100n", "0.1u", "0.1 \xC2\xB5"
                                             "F", "0.1\xCE\xBC", "100nF", "0u1", "100000 pF"}) {
        is(text, Capacitance, 1e-7);
    }
    is("4u7", Inductance, 4.7e-6), is("10 mH", Inductance, 0.01), is("16M", Frequency, 16e6), is("32.768 kHz", Frequency, 32768);
    is("3V3", Voltage, 3.3), is("50 V", Voltage, 50), is("500mA", Current, 0.5), is("250 mW", Power, 0.25);

    for (const char* text : {"", "k", "4k7k", "4k7.1", "ten", "10x", "1.2.3", "0603 1%", "-5", "4.7k7"}) {
        EXPECT_FALSE(amountOf(QString::fromUtf8(text), Resistance)) << text;
    }
    EXPECT_FALSE(amountOf(u"100", Capacitance)); // nobody means farads
    EXPECT_FALSE(amountOf(u"10M", Capacitance));
    EXPECT_FALSE(amountOf(u"10m", Voltage));
    EXPECT_FALSE(amountOf(u"10k", None));
    for (int i = 0; i < electrical::kQuantities; ++i) {
        const auto quantity = static_cast<Quantity>(i);
        EXPECT_EQ(electrical::quantityFrom(keyOf(quantity)), quantity);
    }
}

// A chip in two packages whose pins are not numbered alike, and that has a tab.
WholePart regulator() {
    WholePart whole = partOf("LDO 3.3 V", "regulator", bench::sot223());
    LibraryPart& part = whole.part;
    part.value = "LDO33";
    part.numbers = {{"Contoso", "CT1117-33"}, {"Fabrikam", "FK33"}};
    part.dataSheet = "https://example.com/ldo33.pdf";
    part.words = {"linear", "low drop"};
    return whole;
}

struct Folder {
    QTemporaryDir dir;
    QString operator/(const char* name) const { return dir.filePath(QLatin1String(name)); }
};

std::string joined(const QStringList& lines) { return lines.join(u'\n').toStdString(); }

TEST(BoardLibrary, AComponentThereAndBack) {
    WholePart whole = regulator();
    LibraryPart& part = whole.part;
    part.description = "It keeps \"3.3 V\" \xC2\xB1 1%";
    part.family = Quantity::Voltage;
    part.fields = {{"Tolerance", "1%"}, {"Current", "1 A"}};
    part.footprints[0].pins = {{"1", {"1", "4"}}, {"2", {}}};
    part.footprints[0].alone = {"MP"};
    part.footprints.append({.footprint = "Own", .model = "body.step"});
    part.built = "Rev B, May 2027";
    EXPECT_EQ(partFrom(toJson(part)), part);
    EXPECT_EQ(partFrom(nlohmann::json::parse(fileOf(part).toStdString())), part);
    part.library = QUuid::createUuid();
    part.original = "LDO";
    EXPECT_EQ(partFrom(toJson(part)), part);

    for (const Package& package : bench::manyPackages()) {
        EXPECT_EQ(packageFrom(toJson(package)), package) << package.name.toStdString();
    }

    const auto refused = [](const char* text, const char* reason) {
        try {
            partFrom(nlohmann::json::parse(text));
            ADD_FAILURE() << text;
        } catch (const std::runtime_error& e) {
            EXPECT_NE(std::string(e.what()).find(reason), std::string::npos) << e.what();
        }
    };
    refused(R"({"schema": 9, "name": "x"})", "newer");
    refused(R"({"name": "x"})", "no component");
    refused(R"({"schema": 1, "name": " "})", "name");
    refused(R"({"schema": 1, "name": "x", "family": "taste"})", "taste");
    refused(R"({"schema": 1, "name": "x", "words": [1]})", "words");
    refused(R"({"schema": 1, "name": "x", "footprints": [{"name": "a"}, {"name": "a"}]})", "twice");
    refused(R"({"schema": 1, "name": "x", "footprints": [{"name": "a", "pins": [{"pin": "1", "pads": ["1"]}, {"pin": "2", "pads": ["1"]}]}]})", "two pins");
    refused(R"({"schema": 1, "name": "x", "footprints": [{"name": "a", "package": {"kind": "cube"}}]})", "cube");
    refused(R"({"schema": 1, "name": "x", "footprints": [{"name": "a", "package": {"kind": "chip", "span": [2, 1]}}]})", "span");
}

TEST(BoardLibrary, WhichPinIsWhichPad) {
    FootprintChoice c;
    EXPECT_EQ(c.pinOf("3"), "3");
    EXPECT_EQ(c.padsOf("3"), QStringList{"3"});
    EXPECT_EQ(c.pinOf(""), "");
    c.pins = {{"1", {"2"}}, {"2", {"1", "4"}}, {"5", {}}};
    c.alone = {"6"};
    EXPECT_EQ(c.pinOf("1"), "2");
    EXPECT_EQ(c.pinOf("2"), "1");
    EXPECT_EQ(c.pinOf("4"), "2");
    EXPECT_EQ(c.pinOf("3"), "3");
    EXPECT_EQ(c.pinOf("5"), ""); // the pin of that number has none
    EXPECT_EQ(c.pinOf("6"), "");
    EXPECT_EQ(c.padsOf("2"), (QStringList{"1", "4"}));
    EXPECT_EQ(c.padsOf("4"), QStringList()); // the pad of that number is another's
    EXPECT_EQ(c.padsOf("6"), QStringList());
}

TEST(BoardLibrary, SaysWhatIsMissing) {
    EXPECT_EQ(joined(faultsOf(resistorFamily())), "");
    // SOT-223 has a fourth lead, the tab; the symbol has three pins.
    WholePart whole = regulator();
    EXPECT_EQ(joined(faultsOf(whole)), "On SOT-223 these pads belong to no pin: 4.");
    whole.part.footprints[0].pins = {{"2", {"2", "4"}}};
    EXPECT_EQ(joined(faultsOf(whole)), "");
    whole.part.footprints[0].pins = {};
    whole.part.footprints[0].alone = {"4"};
    EXPECT_EQ(joined(faultsOf(whole)), "");
    whole.part.footprints[0].pins = {{"3", {"7"}}, {"9", {"4"}}};
    whole.part.footprints[0].alone = {};
    EXPECT_EQ(joined(faultsOf(whole)), "On SOT-223 these pins have no pad: 3.\n"
                                       "On SOT-223 these pads belong to no pin: 3, 4.\n"
                                       "The table for SOT-223 names pins the symbol does not have: 9.\n"
                                       "The table for SOT-223 names pads the footprint does not have: 7.");
    whole = partOf("Bare", "resistor", bench::lqfp48());
    EXPECT_EQ(joined(faultsOf(whole)), "On LQFP-48 these pads belong to no pin: 3, 4, 5, 6, 7, 8, 9, 10 and 38 more.");

    whole = resistorFamily();
    whole.part.footprints[0].package.reset();
    EXPECT_EQ(joined(faultsOf(whole)), "0603 has no 3D body.");
    whole.part.footprints[0].model = "a.step";
    EXPECT_EQ(joined(faultsOf(whole)), "The 3D body of 0603 is not there: a.step.");
    whole.models["a.step"] = "x";
    EXPECT_EQ(joined(faultsOf(whole)), "");
    whole.footprints.clear();
    whole.symbol.reset();
    EXPECT_EQ(joined(faultsOf(whole)), "Its symbol resistor is not there.\nIts footprint 0603 is not there.");
    EXPECT_EQ(joined(faultsOf(WholePart{})), "It has no symbol.\nIt has no footprint: it can be drawn, but not put on a board.");
}

TEST(BoardLibrary, SavedFoundPlacedAndCopied) {
    Folder folder;
    Settings settings;
    Libraries libraries(settings, folder / "own");
    libraries.wait();
    ASSERT_EQ(libraries.entries().size(), 2);
    EXPECT_FALSE(QFileInfo::exists(folder / "own")); // not before there is something in it
    EXPECT_FALSE(libraries.find("Resistor 0603 1%"));
    const QUuid own = libraries.save(resistorFamily());
    libraries.save(regulator());
    EXPECT_EQ(libraries.entry(own)->folder, folder / "own");
    EXPECT_EQ(libraries.entry(own)->library->parts().size(), 2);
    // Our own symbols are not written again: they always come with the program.
    EXPECT_FALSE(QFileInfo::exists(folder / "own/symbols/resistor.json"));
    EXPECT_TRUE(QFileInfo::exists(folder / "own/footprints/0603.json"));

    const auto found = libraries.search("10k 0603");
    const auto match = std::ranges::find_if(found, [&](const FoundPart& f) { return f.library->id() == own; });
    ASSERT_NE(match, found.end());
    EXPECT_EQ(match->part->name, "Resistor 0603 1%");
    EXPECT_EQ(match->value, "10k");
    const WholePart whole = match->library->whole(*match->part);
    EXPECT_EQ(joined(faultsOf(whole)), "");
    EXPECT_EQ(whole.part.library, own);

    BoardDocument document("Test", [] {
        Design d;
        d.circuit.pages.append(Page{.id = QUuid::createUuid(), .name = "1"});
        return d;
    }());
    QUuid r1, r2, u1;
    ASSERT_TRUE(document.transact("Place", [&](Design& d) {
        r1 = take(d, whole, "10k").id;
        r2 = take(d, whole, "4k7").id;
        const auto ldo = libraries.find("LDO 3.3 V");
        WholePart regulator = ldo->library->whole(*ldo->part);
        regulator.part.footprints[0].pins = {{"2", {"2", "4"}}};
        u1 = take(d, regulator).id;
        for (const QUuid& id : {r1, r2, u1}) d.circuit.pages[0].symbols.append({QUuid::createUuid(), id, 1, {{20 * electrical::kGrid * d.circuit.pages[0].symbols.size(), 0}}});
        for (const QUuid& id : {r1, u1}) d.layout.placements.put({.id = id, .component = id});
        return true;
    }));
    const Design& d = document.design();
    const Component& r = *component(d.circuit, r2);
    EXPECT_EQ(r.reference, "R2");
    EXPECT_EQ(r.value, "4k7");
    EXPECT_EQ(r.footprint, "0603");
    EXPECT_EQ(r.partNumber, "");
    EXPECT_EQ(r.fields, (QList<Field>{{"Tolerance", "1%"}, {"Power", "0.1 W"}}));
    const Component& u = *component(d.circuit, u1);
    EXPECT_EQ(u.value, "LDO33");
    EXPECT_EQ(u.partNumber, "CT1117-33");
    EXPECT_EQ(u.fields, (QList<Field>{{"Maker", "Contoso"}}));
    EXPECT_EQ(d.parts.keys(), (QStringList{"LDO 3.3 V", "Resistor 0603 1%"}));
    EXPECT_EQ(d.footprints.size(), 2);
    // The tab goes with pin 2: a label on it puts both pads on one net.
    document.transact("Label", [&](Design& next) {
        auto& page = next.circuit.pages[0];
        const auto pin = std::ranges::find(next.symbols->pins("regulator", 1), QString("2"), &Pin::number);
        page.labels.append({.id = QUuid::createUuid(), .at = page.symbols[2].pose.apply(pin->at), .text = "GND"});
        settle(next);
        takeAll(next); // and the board follows at once
        return true;
    });
    const Parts parts(document.design());
    std::map<QString, QUuid> nets;
    for (const PlacedPad& pad : parts.pads(*document.design().layout.placements.find(u1))) nets[pad.pad.number] = pad.net;
    EXPECT_FALSE(nets["2"].isNull());
    EXPECT_EQ(nets["4"], nets["2"]);
    EXPECT_TRUE(nets["1"].isNull());

    // There and back in both kinds of file.
    for (const bool text : {false, true}) {
        ASSERT_TRUE(saveDesign(document.design(), folder / "a.blpcb", nullptr, {}, text));
        const LoadedDesign loaded = loadDesign(folder / "a.blpcb");
        ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
        EXPECT_TRUE(sameInput(loaded.design, document.design()));
        EXPECT_EQ(*loaded.design.parts["LDO 3.3 V"], *document.design().parts["LDO 3.3 V"]);
    }

    // The library's changes: the copy stays. A new one of the same name is something else, and gets another name.
    WholePart changed = resistorFamily();
    changed.part.description = "Thin film";
    Footprint wider = *changed.footprints["0603"];
    wider.pads[0].size.x += 100'000;
    changed.footprints["0603"] = std::make_shared<const Footprint>(wider);
    libraries.save(changed);
    const auto again = libraries.find("Resistor 0603 1%");
    EXPECT_EQ(again->part->description, "Thin film");
    EXPECT_EQ(document.design().parts["Resistor 0603 1%"]->description, "Thick film");
    Design next = document.design();
    const Component third = take(next, again->library->whole(*again->part), "1k");
    EXPECT_EQ(third.part, "Resistor 0603 1% (2)");
    EXPECT_EQ(third.footprint, "0603 (2)");
    EXPECT_EQ(third.symbol, "resistor");
    EXPECT_EQ(next.footprints["0603"]->pads[0].size.x + 100'000, next.footprints["0603 (2)"]->pads[0].size.x);
    EXPECT_EQ(take(next, again->library->whole(*again->part), "2k").part, "Resistor 0603 1% (2)"); // and only one
    const WholePart back = wholePart(next, *next.parts["Resistor 0603 1% (2)"]);
    EXPECT_EQ(joined(faultsOf(back)), "");
    EXPECT_EQ(back.part.original, "Resistor 0603 1%");
}

TEST(BoardLibrary, ModelsGoAlong) {
    Folder folder;
    Settings settings;
    Libraries libraries(settings, folder / "own");
    WholePart whole = resistorFamily();
    whole.part.footprints[0].package.reset();
    whole.part.footprints[0].model = "body.step";
    whole.models["body.step"] = QByteArray("solid\0\r\n", 8);
    libraries.save(whole);
    const auto found = libraries.find("Resistor 0603 1%");
    Design d;
    d.circuit.pages.append(Page{.id = QUuid::createUuid()});
    take(d, found->library->whole(*found->part));
    EXPECT_EQ(d.models["body.step"], whole.models["body.step"]);
    whole.models["body.step"] = "another";
    EXPECT_EQ(d.parts[take(d, whole).part]->footprints[0].model, "body (2).step");
    for (const bool text : {false, true}) {
        ASSERT_TRUE(saveDesign(d, folder / "a.blpcb", nullptr, {}, text));
        EXPECT_EQ(loadDesign(folder / "a.blpcb").design.models, d.models);
    }
    // A library somebody sent cannot take files from elsewhere.
    LibraryPart bad = found->library->whole(*found->part).part;
    for (const char* name : {"../library.json", "..", "C:\\Windows\\win.ini", "/etc/passwd"}) {
        bad.footprints[0].model = name;
        EXPECT_TRUE(found->library->whole(bad).models.isEmpty()) << name;
    }
}

TEST(BoardLibrary, SharedPiecesStayAsOthersNeedThem) {
    Folder folder;
    const QString library = folder / "team";
    savePart(library, resistorFamily());
    WholePart other = resistorFamily();
    other.part.name = "Shunt 0603";
    savePart(library, other); // the same footprint: one file
    EXPECT_EQ(joined(QDir(library + "/footprints").entryList(QDir::Files)), "0603.json");
    Footprint wider = *other.footprints["0603"];
    wider.pads[0].size.x += 100'000;
    other.footprints["0603"] = std::make_shared<const Footprint>(wider);
    electrical::Symbol symbol = *other.symbol;
    symbol.title = "Shunt";
    other.symbol = std::make_shared<const electrical::Symbol>(symbol);
    savePart(library, other);
    const auto read = Library::read(library);
    EXPECT_EQ(read->find("Shunt 0603")->footprints[0].footprint, "0603 (2)");
    EXPECT_EQ(read->find("Shunt 0603")->symbol, "resistor (2)");
    EXPECT_EQ(read->find("Resistor 0603 1%")->footprints[0].footprint, "0603");
    EXPECT_EQ(joined(faultsOf(read->whole(*read->find("Resistor 0603 1%")))), "");
    EXPECT_EQ(joined(faultsOf(read->whole(*read->find("Shunt 0603")))), "");
    // Alone with it, a component changes its own.
    WholePart mine = read->whole(*read->find("Shunt 0603"));
    symbol = *mine.symbol;
    symbol.title = "Current shunt";
    mine.symbol = std::make_shared<const electrical::Symbol>(symbol);
    savePart(library, mine);
    EXPECT_EQ(joined(QDir(library + "/symbols").entryList(QDir::Files)), "resistor (2).json");
    EXPECT_EQ(Library::read(library)->whole(*Library::read(library)->find("Shunt 0603")).symbol->title, "Current shunt");

    // Names that are no file names, and names Windows cannot tell apart.
    for (const char* name : {"LM358/N", "con", "a:b*c?", ".hidden", "50% \"off\"", "../../up"}) {
        WholePart odd = resistorFamily();
        odd.part.name = name;
        savePart(library, odd);
        EXPECT_TRUE(Library::read(library)->find(name)) << name;
    }
    EXPECT_FALSE(QFileInfo::exists(folder / "up.json"));
    WholePart small = resistorFamily();
    small.part.name = "resistor 0603 1%";
    EXPECT_THROW(savePart(library, small), std::runtime_error);
    small.part.name = " ";
    EXPECT_THROW(savePart(library, small), std::runtime_error);
    EXPECT_THROW(savePart(":/electrical/library", resistorFamily()), std::runtime_error);
}

// As the symbol editor saves them.
TEST(BoardLibrary, SymbolsOnTheirOwn) {
    Folder folder;
    Settings settings;
    Libraries libraries(settings, folder / "own");
    libraries.wait();
    electrical::Symbol symbol = *electrical::standardSymbols().find("resistor");
    symbol.name = "port";
    symbol.title = "Port";
    const QUuid own = libraries.save(symbol);
    const auto found = libraries.find("Port");
    ASSERT_TRUE(found);
    EXPECT_EQ(found->part->library, QUuid()); // it is the library's own
    EXPECT_EQ(electrical::fileOf(*found->library->whole(*found->part).symbol), electrical::fileOf(symbol));

    // Saved again, those that use it have the new one, with all else they are made of. No other component is made.
    WholePart whole = resistorFamily();
    whole.part.name = "Port with a footprint";
    whole.symbol = std::make_shared<const electrical::Symbol>(symbol);
    libraries.save(whole);
    symbol.words = {"harbour"};
    EXPECT_EQ(libraries.save(symbol, own), own);
    const auto library = libraries.entry(own)->library;
    EXPECT_EQ(library->parts().size(), 2);
    for (const char* name : {"Port", "Port with a footprint"}) {
        EXPECT_EQ(library->whole(*library->find(name)).symbol->words, symbol.words) << name;
    }
    EXPECT_EQ(library->find("Port with a footprint")->footprints.size(), 1);

    // Another symbol with this title gets a component of its own; one for a supply needs none.
    symbol.name = "port-2";
    libraries.save(symbol);
    EXPECT_EQ(libraries.find("Port (2)")->part->symbol, "port-2");
    symbol.name = "rail";
    symbol.supply = true;
    libraries.save(symbol);
    EXPECT_EQ(libraries.entry(own)->library->parts().size(), 3);
    EXPECT_TRUE(QFileInfo::exists(symbolFile(folder / "own", "rail")));

    symbol.name = "PORT"; // Windows cannot tell the two files apart
    if (QFileInfo::exists(symbolFile(folder / "own", "PORT"))) {
        EXPECT_THROW(libraries.save(symbol), std::runtime_error);
    }
    symbol.name = "../../up";
    libraries.save(symbol);
    EXPECT_FALSE(QFileInfo::exists(folder / "up.json"));
    symbol.name.clear();
    EXPECT_THROW(libraries.save(symbol), std::runtime_error);
    EXPECT_THROW(saveSymbol(":/electrical/library", *electrical::standardSymbols().find("resistor")), std::runtime_error);
}

TEST(BoardLibrary, SeveralLibrariesAndFoldersThatMove) {
    Folder folder;
    Settings settings;
    settings.load((folder / "settings.json").toStdWString());
    WholePart theirs = resistorFamily();
    theirs.part.description = "The team's";
    savePart(folder / "server/parts/team", theirs);
    QUuid team;
    {
        Libraries libraries(settings, folder / "own");
        team = libraries.add(folder / "server/parts/team");
        EXPECT_EQ(libraries.add(folder / "server/parts/team"), team); // once
        const QUuid own = libraries.save(resistorFamily());
        // The same name in both: each is found, and one's own comes first by name.
        const auto found = libraries.search("Resistor 0603");
        EXPECT_EQ(std::ranges::count(found, QString("Resistor 0603 1%"), [](const FoundPart& f) { return f.part->name; }), 2);
        EXPECT_EQ(libraries.find("Resistor 0603 1%")->library->id(), own);
        EXPECT_EQ(libraries.find(PartKey{team, "Resistor 0603 1%"})->part->description, "The team's");
        Design d;
        d.circuit.pages.append(Page{.id = QUuid::createUuid()});
        for (const FoundPart& f : found) {
            if (f.part->name == "Resistor 0603 1%") take(d, f.library->whole(*f.part));
        }
        EXPECT_EQ(d.parts.keys(), (QStringList{"Resistor 0603 1%", "Resistor 0603 1% (2)"}));
        EXPECT_EQ(d.footprints.size(), 1); // which are the same
        libraries.used({team, "Resistor 0603 1%"});
        libraries.setFavourite({own, "Resistor 0603 1%"}, true);
    }
    // Moved while nobody looked: found again by its id, and remembered.
    ASSERT_TRUE(QDir().mkpath(folder / "server/archive/2027"));
    ASSERT_TRUE(moved(folder / "server/parts/team", folder / "server/archive/2027/team parts"));
    {
        Libraries libraries(settings, folder / "own");
        libraries.wait();
        ASSERT_TRUE(libraries.entry(team));
        EXPECT_EQ(libraries.entry(team)->folder, folder / "server/archive/2027/team parts");
        EXPECT_TRUE(libraries.find(PartKey{team, "Resistor 0603 1%"}));
        EXPECT_EQ(libraries.recent(), (QList<PartKey>{{team, "Resistor 0603 1%"}}));
        EXPECT_FALSE(libraries.isFavourite({team, "Resistor 0603 1%"}));
        EXPECT_THROW(libraries.moveTo(team, folder / "own"), std::runtime_error);
    }
    // Gone: said, and the rest goes on. It stays in the list until it is there again.
    ASSERT_TRUE(moved(folder / "server", folder / "elsewhere"));
    Libraries libraries(settings, folder / "own");
    libraries.wait();
    ASSERT_TRUE(libraries.entry(team));
    if (libraries.entry(team)->library->problem().isEmpty()) { // nearby is a matter of how deep one looks
        EXPECT_TRUE(libraries.find(PartKey{team, "Resistor 0603 1%"}));
    }
    ASSERT_TRUE(QDir(folder / "elsewhere").removeRecursively());
    libraries.refresh();
    libraries.wait();
    EXPECT_NE(libraries.entry(team)->library->problem(), "");
    EXPECT_TRUE(libraries.find("Resistor 0603 1%"));
    libraries.remove(team);
    EXPECT_FALSE(libraries.entry(team));
    EXPECT_EQ(Libraries(settings, folder / "own").entries().size(), 2);
}

TEST(BoardLibrary, ReadOnceAndWatched) {
    if (!QCoreApplication::instance()) { // watching needs one
        static int argc = 1;
        static char name[] = "bl_tests";
        static char* argv[] = {name, nullptr};
        new QGuiApplication(argc, argv);
    }
    Folder folder;
    Settings settings;
    savePart(folder / "team", resistorFamily());
    Libraries libraries(settings, folder / "own");
    const QUuid team = libraries.add(folder / "team");
    const auto before = libraries.entry(team)->library;
    libraries.refresh();
    libraries.wait();
    EXPECT_EQ(libraries.entry(team)->library, before); // nothing changed, nothing was read
    // Somebody else saves into it.
    WholePart shunt = resistorFamily();
    shunt.part.name = "Shunt 0603";
    savePart(folder / "team", shunt);
    QEventLoop loop;
    QObject::connect(&libraries, &Libraries::changed, &loop, &QEventLoop::quit);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    EXPECT_TRUE(libraries.find("Shunt 0603"));
    EXPECT_EQ(libraries.entry(team)->library->find("Resistor 0603 1%"), before->find("Resistor 0603 1%")); // not read again
    // A file that cannot be read is said, and the others are there.
    QFile broken(folder / "team/components/broken.json");
    ASSERT_TRUE(broken.open(QIODevice::WriteOnly));
    broken.write("{ no");
    broken.close();
    QFile twin(folder / "team/components/twin.json");
    ASSERT_TRUE(twin.open(QIODevice::WriteOnly));
    twin.write(fileOf(shunt.part));
    twin.close();
    libraries.refresh();
    libraries.wait();
    EXPECT_EQ(joined(libraries.entry(team)->library->faults()), "broken.json: it is not JSON\n"
                                                                "twin.json: another file has a component called Shunt 0603 as well.");
    EXPECT_EQ(libraries.entry(team)->library->parts().size(), 2);
    libraries.remove(PartKey{team, "Shunt 0603"});
    EXPECT_TRUE(libraries.find(PartKey{team, "Shunt 0603"})); // the twin has the name now
    EXPECT_THROW(libraries.remove(PartKey{Library::program()->id(), "Resistor"}), std::runtime_error);
}

TEST(BoardLibrary, TheProgramsOwn) {
    const auto& library = *Library::program();
    EXPECT_EQ(joined(library.faults()), "");
    EXPECT_GE(library.parts().size(), 90);
    for (const auto& part : library.parts()) {
        const WholePart whole = library.whole(*part);
        EXPECT_TRUE(whole.symbol) << part->name.toStdString();
    }
    const auto found = PartSearch::in({Library::program()}, "resistor");
    ASSERT_FALSE(found.empty());
    EXPECT_EQ(found[0].part->symbol, "resistor");
}

TEST(BoardLibrary, TenThousandComponents) {
    const auto library = Library::of("Many", bench::manyParts(10'000));
    EXPECT_EQ(library->parts().size(), 10'000);
    EXPECT_TRUE(library->faults().isEmpty());
    const auto search = [&](const char* text) { return PartSearch::in({library}, QString::fromUtf8(text)); };
    EXPECT_EQ(search("").size(), 10'000);
    const auto all = [&](const char* text, auto test) {
        const auto found = search(text);
        EXPECT_FALSE(found.empty()) << text;
        for (const FoundPart& f : found) EXPECT_TRUE(test(f)) << text << ": " << f.part->name.toStdString();
        return found.size();
    };
    const auto resistor = [](const FoundPart& f) { return f.part->family == Quantity::Resistance && f.part->name.contains("0603") && f.value == "10k"; };
    const auto count = all("10k 0603", resistor);
    EXPECT_EQ(all("0603 10k", resistor), count);
    EXPECT_EQ(all("10k 0603 res", resistor), count);
    EXPECT_EQ(search("10 k 0603").size(), count);
    all("100n 0402 50V cap", [](const FoundPart& f) { return f.part->family == Quantity::Capacitance && f.value == "100n" && f.part->fields[1].value == "50 V"; });
    all("4u7", [](const FoundPart& f) { return f.part->family == Quantity::Capacitance || f.part->family == Quantity::Inductance; });
    all("contoso led", [](const FoundPart& f) { return f.part->name.startsWith("LED") && f.part->numbers[0].maker == "Contoso"; });
    const auto exact = search("NW1028-E");
    ASSERT_EQ(exact.size(), 1);
    EXPECT_EQ(search("nw1028e")[0].part, exact[0].part);
    EXPECT_EQ(search("NW1028")[0].part, exact[0].part);
    EXPECT_TRUE(search("no such thing").empty());
    EXPECT_TRUE(search("10k 4k7 0603").empty()); // one part has one value
    // As fast as one types: 30 ms from key to key at the very most, on a slow computer.
    const auto start = std::chrono::steady_clock::now();
    for (const char* text : {"1", "10", "10k", "10k ", "10k 0", "10k 06", "10k 060", "10k 0603", "opamp", "amplifier 20 MHz"}) search(text);
    EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 0.3);
}

} // namespace
} // namespace bl::board
