// Values by their size, the parts list, and its table on the pages.

#include "bench/Fonts.h"
#include "bench/LibraryFixture.h"
#include "bench/PartsFixture.h"
#include "board/BoardDocument.h"
#include "board/Component.h"
#include "board/PartsTable.h"
#include "doc/Csv.h"

#include <QRegularExpression>
#include <gtest/gtest.h>

#include <set>

using namespace bl;
using namespace bl::board;
using electrical::kGrid;
using electrical::PartValue;
using electrical::valueOf;
namespace column = board::column;

namespace {

struct Bench {
    Design design = newDesign({}, drawing::DraftingStandard::Iso);
    QUuid put(const char* symbol, const char* reference, const char* value, const char* number = "", const char* footprint = "") {
        if (!design.symbols->find(QLatin1String(symbol))) {
            design.keep(*electrical::standardSymbols().find(QLatin1String(symbol)));
        }
        const QUuid id = QUuid::createUuid();
        design.circuit.components.append({.id = id, .reference = reference, .value = QString::fromUtf8(value), .partNumber = number,
                                          .symbol = QLatin1String(symbol), .footprint = footprint});
        const int n = static_cast<int>(design.circuit.components.size());
        design.circuit.pages.front().symbols.append({QUuid::createUuid(), id, 1, {{(8 + 6 * (n % 20)) * kGrid, (90 - 8 * (n / 20)) * kGrid}}});
        return id;
    }
    Component& part(const QUuid& id) { return *std::ranges::find(design.circuit.components, id, &Component::id); }
    QStringList list(const QString& key, bool notFitted = true) const {
        QStringList all;
        for (const PartsRow& row : partsOf(design, notFitted)) {
            all << cellOf(design, row, key);
        }
        return all;
    }
};

double size(const char* text, Quantity likely) { return valueOf(QString::fromUtf8(text), likely).amount.value_or(-1.0); }

} // namespace

TEST(ElectricalPartValue, AsPeopleWriteThem) {
    for (const char* text : {"4k7", "4.7k", "4,7k", "4700", "4.7 kΩ", "4K7", "4.7kohm", "4 700"}) {
        EXPECT_DOUBLE_EQ(size(text, Quantity::Resistance), 4700.0) << text;
    }
    EXPECT_DOUBLE_EQ(size("4R7", Quantity::Resistance), 4.7);
    EXPECT_DOUBLE_EQ(size("1M", Quantity::Resistance), 1e6);
    EXPECT_DOUBLE_EQ(size("1m", Quantity::Resistance), 1e-3);
    for (const char* text : {"0.1u", "100n", "100 nF", "0.1 \u00b5F", "0.1 \u03bcF", "0,1uF", "100nF"}) {
        EXPECT_DOUBLE_EQ(size(text, Quantity::Capacitance), 1e-7) << text;
        EXPECT_EQ(valueOf(QString::fromUtf8(text), Quantity::Capacitance).compare(valueOf("100n", Quantity::Capacitance)), 0) << text;
    }
    // More than the size is kept, and is never read into it.
    const PartValue rated = valueOf("100n 16V", Quantity::Capacitance);
    EXPECT_DOUBLE_EQ(*rated.amount, 1e-7);
    EXPECT_EQ(rated.rest, "16V");
    EXPECT_EQ(rated.compare(valueOf("0.1 µF / 16 V", Quantity::Capacitance)), 0);
    EXPECT_NE(rated.compare(valueOf("100n", Quantity::Capacitance)), 0);
    EXPECT_EQ(valueOf("4.7 kΩ 1%", Quantity::Resistance).compare(valueOf("4k7, 1%", Quantity::Resistance)), 0);
    EXPECT_DOUBLE_EQ(size("10k 5", Quantity::Resistance), 1e4); // not 10k5
    // Only texts.
    for (const char* text : {"DNP", "BC847", "LDO33", "red", "", "N/A", "1N4148"}) {
        EXPECT_FALSE(valueOf(text, Quantity::Resistance).amount) << text;
        EXPECT_EQ(valueOf(text, Quantity::Resistance).rest, text);
    }
    // Without knowing what it is, the unit has to be there.
    EXPECT_FALSE(valueOf("100").amount);
    EXPECT_EQ(valueOf("16 MHz").quantity, Quantity::Frequency);
    EXPECT_EQ(valueOf("3.3V").quantity, Quantity::Voltage);
    EXPECT_EQ(valueOf("47 µH").quantity, Quantity::Inductance);
    // A resistor of "10 V" is one of 10 volts, whatever that is, and none of 10 Ω.
    EXPECT_NE(valueOf("10 V", Quantity::Resistance).quantity, Quantity::Resistance);
}

TEST(ElectricalPartValue, SortedBySize) {
    QStringList values{"DNP", "1M", "4k7", "10k", "4R7", "100", "1m", "0R", "BC1", "10k 5%", "10k 1%", "220k"};
    std::ranges::sort(values, [](const QString& a, const QString& b) {
        return valueOf(a, Quantity::Resistance).compare(valueOf(b, Quantity::Resistance)) < 0;
    });
    EXPECT_EQ(values, (QStringList{"0R", "1m", "4R7", "100", "4k7", "10k", "10k 1%", "10k 5%", "220k", "1M", "BC1", "DNP"}));
}

TEST(BoardPartsList, SamePartsInOneRow) {
    Bench b;
    b.put("capacitor", "C2", "0.1u"), b.put("capacitor", "C10", "100n"), b.put("capacitor", "C1", "100n");
    b.put("resistor", "R2", "10k"), b.put("resistor", "R1", "4k7");
    const QUuid off = b.put("resistor", "R3", "10k");
    b.part(off).doNotFit = true;
    EXPECT_EQ(b.list(column::kReferences), (QStringList{"C1, C2, C10", "R1", "R2", "R3"})); // not fitted: at the end, by itself
    EXPECT_EQ(b.list(column::kQuantity), (QStringList{"3", "1", "1", "1"}));
    EXPECT_EQ(b.list(column::kValue), (QStringList{"100n", "4k7", "10k", "10k"})); // as most of them have it
    EXPECT_EQ(b.list(column::kReferences, false), (QStringList{"C1, C2, C10", "R1", "R2"}));
    // Another footprint, number, maker or field is another thing to buy.
    const QUuid c1 = b.design.circuit.components.at(2).id;
    for (const auto& change : std::initializer_list<std::function<void(Component&)>>{
             [](Component& c) { c.footprint = "0402"; }, [](Component& c) { c.partNumber = "CT-1"; }, [](Component& c) { c.fields.append(Field{"Maker", "Contoso"}); },
             [](Component& c) { c.fields.append(Field{"Voltage", "50 V"}); }, [](Component& c) { c.alternatives = QList<MakerNumber>{{"Fabrikam", "FK-1"}}; },
             [](Component& c) { c.value = "100n 16V"; }}) {
        const Component was = b.part(c1);
        change(b.part(c1));
        EXPECT_EQ(b.list(column::kReferences).size(), 5);
        b.part(c1) = was;
    }
    b.part(c1).fields.append(Field{"Voltage", " "}); // nothing is the same as no field
    EXPECT_EQ(b.list(column::kReferences).size(), 4);
}

// The rows are those one gets by comparing every part with every other one.
TEST(BoardPartsList, AsComparedOneByOne) {
    for (unsigned seed = 1; seed <= 20; ++seed) {
        SCOPED_TRACE(seed);
        const Design design = bench::partsDesign(150, seed);
        const auto uses = usesOf(design.circuit);
        const auto same = [&](const Component& a, const Component& b) {
            const auto sizeOf = [&](const Component& c) { return valueOf(c.value, electrical::quantityOf(design.symbols->find(c.symbol)->prefix)); };
            const auto field = [](const Component& c) { return c.fields.isEmpty() ? QString() : c.fields.front().value; };
            const bool numbers = a.partNumber == b.partNumber && (!a.partNumber.isEmpty() || (a.symbol == b.symbol && [&] {
                const auto letters = [](QString r) { return r.startsWith(QLatin1String("SHUNT")) ? r : r.remove(u'?').remove(QRegularExpression("\\d+$")); };
                return letters(a.reference) == letters(b.reference);
            }()));
            return numbers && a.doNotFit == b.doNotFit && sizeOf(a).compare(sizeOf(b)) == 0 && field(a) == field(b) &&
                   alternativesOf(design, a) == alternativesOf(design, b) && a.footprint == b.footprint;
        };
        const auto rows = partsOf(design);
        std::size_t count = 0;
        QHash<const Component*, std::size_t> rowOf;
        for (std::size_t r = 0; r < rows.size(); ++r) {
            count += rows[r].uses.size();
            EXPECT_EQ(rows[r].uses.size(), static_cast<std::size_t>(rows[r].references.size()));
            EXPECT_TRUE(r == 0 || rows[r - 1].fitted || !rows[r].fitted);
            for (const PartUse& use : rows[r].uses) {
                rowOf.insert(use.component, r);
            }
        }
        ASSERT_EQ(count, uses.size()); // nothing is lost
        for (std::size_t i = 0; i < uses.size(); ++i) {
            for (std::size_t k = i + 1; k < uses.size(); ++k) {
                const Component &a = *uses[i].component, &c = *uses[k].component;
                ASSERT_EQ(rowOf.value(&a) == rowOf.value(&c), same(a, c)) << a.reference.toStdString() << " " << a.value.toStdString() << " and " << c.reference.toStdString()
                                                                          << " " << c.value.toStdString();
            }
        }
        for (std::size_t r = 1; r < rows.size(); ++r) { // by size within one kind
            if (rows[r].fitted == rows[r - 1].fitted && rows[r].first().reference.front() == rows[r - 1].first().reference.front() &&
                !rows[r].first().reference.startsWith(u'S') && !rows[r - 1].first().reference.startsWith(u'S')) {
                EXPECT_LE(rows[r - 1].value.compare(rows[r].value), 0);
            }
        }
    }
}

TEST(BoardPartsList, AlternativesOfTheLibraryAndOnesOwn) {
    Design design = newDesign({}, drawing::DraftingStandard::Iso);
    WholePart whole = bench::partOf("Amplifier A1", "opamp-dual", bench::resistor0603());
    whole.part.numbers = {{"Contoso", "CT-358"}, {"Fabrikam", "FK-358"}, {"Northwind", "NW-358"}};
    const QUuid a = take(design, whole).id, b = take(design, whole).id;
    const auto part = [&](const QUuid& id) { return *component(design.circuit, id); };
    EXPECT_EQ(textOf(alternativesOf(design, part(a))), "FK-358 (Fabrikam); NW-358 (Northwind)");
    EXPECT_EQ(cellOf(design, partsOf(design).front(), column::kMaker), "Contoso");
    // Typed the same again, it stays the library's.
    ASSERT_EQ(setCell(design, {a}, column::kAlternatives, "FK-358 (Fabrikam); NW-358 (Northwind)"), QString());
    EXPECT_FALSE(part(a).alternatives);
    ASSERT_EQ(setCell(design, {a}, column::kAlternatives, "TS-1; FK (2) (Fabrikam)"), QString());
    EXPECT_EQ(alternativesOf(design, part(a)), (QList<MakerNumber>{{"", "TS-1"}, {"Fabrikam", "FK (2)"}}));
    EXPECT_EQ(partsOf(design).size(), 2u);
    ASSERT_EQ(setCell(design, {a, b}, column::kAlternatives, ""), QString());
    EXPECT_TRUE(alternativesOf(design, part(a)).isEmpty()); // on purpose
    EXPECT_EQ(partsOf(design).size(), 1u);
}

TEST(BoardPartsList, EditingSeveralAtOnce) {
    Bench b;
    b.put("capacitor", "C1", "100n"), b.put("capacitor", "C2", "0.1 µF"), b.put("capacitor", "C3", "100nF"), b.put("capacitor", "C4", "10u");
    const QUuid r = b.put("resistor", "R1", "1k");
    BoardDocument document("Parts", b.design);
    const auto rows = partsOf(document.design());
    const auto row = std::ranges::find_if(rows, [](const PartsRow& x) { return x.uses.size() == 3; });
    ASSERT_NE(row, rows.end());
    const QList<QUuid> hundred = row->components();
    ASSERT_TRUE(document.transact("Edit Parts", [&](Design& d) {
        return setCell(d, hundred, column::kPartNumber, "CT-100N").isEmpty() && setCell(d, hundred, column::kMaker, "Contoso").isEmpty() &&
               setCell(d, hundred, "Voltage", " 16 V ").isEmpty() && setCell(d, {r}, column::kDoNotFit, "x").isEmpty();
    }));
    for (const Component& c : document.circuit().components) {
        EXPECT_EQ(c.partNumber, hundred.contains(c.id) ? "CT-100N" : "");
        EXPECT_EQ(c.fields, hundred.contains(c.id) ? (QList<Field>{{"Maker", "Contoso"}, {"Voltage", "16 V"}}) : QList<Field>());
        EXPECT_EQ(c.doNotFit, c.id == r);
    }
    EXPECT_EQ(document.circuit().components.at(1).value, "0.1 µF"); // as it was typed
    document.undo();
    EXPECT_TRUE(sameInput(document.design(), b.design));
    // What cannot be, with the reason; and then nothing is changed.
    Design d = b.design;
    for (const auto& [key, text] : {std::pair(column::kQuantity, "3"), std::pair(column::kDescription, "x"), std::pair(column::kFootprint, "0603"),
                                    std::pair(column::kDoNotFit, "perhaps"), std::pair(column::kReferences, "C9")}) {
        EXPECT_NE(setCell(d, hundred, key, text), QString()) << text;
        EXPECT_TRUE(sameInput(d, b.design));
    }
    EXPECT_NE(setCell(d, {r}, column::kReferences, " "), QString());
    EXPECT_EQ(setCell(d, {r}, column::kReferences, "RX"), QString());
    EXPECT_EQ(component(d.circuit, r)->reference, "RX");
}

TEST(BoardPartsList, SaysWhatLooksWrong) {
    Bench b;
    b.put("capacitor", "C1", "100n", "CT-1"), b.put("capacitor", "C2", "1u", "CT-1"), b.put("resistor", "R1", "1k"), b.put("resistor", "R2", "1k", "CT-2");
    const QStringList all = remarksOn(b.design, partsOf(b.design), {column::kReferences, column::kValue, column::kPartNumber});
    ASSERT_EQ(all.size(), 1);
    EXPECT_TRUE(all.front().contains("CT-1") && all.front().contains("C1") && all.front().contains("C2") && all.front().contains("value")) << all.front().toStdString();
    // Without that column the two resistors are two rows that say the same.
    const QStringList hidden = remarksOn(b.design, partsOf(b.design), {column::kReferences, column::kValue});
    ASSERT_EQ(hidden.size(), 2);
    EXPECT_TRUE(hidden.back().contains("part number")) << hidden.back().toStdString();
}

TEST(BoardPartsList, FilesForSpreadsheets) {
    Bench b;
    b.put("capacitor", "C1", "0.1 µF, \"X7R\"", "=HYPERLINK(\"x\")"), b.put("resistor", "R1", "10k\nor 12k", "+1-2"), b.put("resistor", "R2", "-5", "@sum");
    const QUuid off = b.put("resistor", "R3", "-5", "\t=1");
    b.part(off).doNotFit = true;
    b.part(off).fields.append(Field{"=Note", "－1+2"});
    b.design.list.columns = {column::kReferences, column::kValue, column::kPartNumber, "=Note"};
    const QByteArray bytes = partsCsv(b.design, b.design.list);
    EXPECT_TRUE(bytes.startsWith("\xEF\xBB\xBF"));
    EXPECT_TRUE(bytes.contains("0.1 \xC2\xB5"
                               "F"));
    const auto table = doc::csv::read(bytes);
    ASSERT_TRUE(table);
    ASSERT_EQ(table->rows.size(), 5);
    EXPECT_EQ(table->rows[0], (QStringList{"References", "Value", "Part number", "'=Note", "Do not fit"})); // which nobody asked for, but has to know
    EXPECT_EQ(table->rows[1], (QStringList{"C1", "0.1 µF, \"X7R\"", "'=HYPERLINK(\"x\")", "", ""}));
    EXPECT_EQ(table->rows[2], (QStringList{"R1", "10k\nor 12k", "'+1-2", "", ""}));
    EXPECT_EQ(table->rows[3], (QStringList{"R2", "-5", "'@sum", "", ""})); // no resistance, and so after them. A number stays one
    EXPECT_EQ(table->rows[4], (QStringList{"R3", "-5", "'=1", "'－1+2", "Do not fit"}));
    EXPECT_FALSE(partsCsv(b.design, {.columns = b.design.list.columns, .notFitted = false}).contains("R3"));
}

// Tables take the rows one after another: each stands once, inside the border, and the last one says what is missing.
TEST(BoardPartsList, TablesOnPages) {
    bench::needFonts();
    Design design = bench::partsDesign(260, 3);
    design.list.columns = {column::kReferences, column::kQuantity, column::kValue, column::kPartNumber, column::kAlternatives, "Tolerance", column::kFootprint};
    const std::size_t count = partsOf(design).size();
    ASSERT_GT(count, 60u);
    const auto pages = design.circuit.pages.size();
    addTablePages(design);
    ASSERT_GT(design.circuit.pages.size(), pages);
    const auto tables = partsTables(design);
    int next = 0;
    std::set<QString> references;
    for (const LaidTable& table : tables) {
        EXPECT_EQ(table.first, next);
        EXPECT_GT(table.rows, 0);
        next += table.rows;
        EXPECT_GT(table.box.x0, 0.0);
        EXPECT_GT(table.box.y0, 0.0);
        EXPECT_LT(table.box.x1, 420.0);
        for (const drawing::Item& item : table.items) {
            EXPECT_EQ(item.owner, table.id);
            if (const auto* label = std::get_if<drawing::Label>(&item.shape)) {
                EXPECT_FALSE(label->text == "FOOTPRINT"); // nobody filled it in
                for (const QString& name : label->text.split(u',')) {
                    references.insert(name.trimmed());
                }
                const drawing::Box2 box = item.box();
                EXPECT_TRUE(box.x0 >= table.box.x0 - 0.1 && box.x1 <= table.box.x1 + 0.1 && box.y0 >= table.box.y0 - 0.1 && box.y1 <= table.box.y1 + 0.1)
                    << label->text.toStdString();
            }
        }
    }
    EXPECT_EQ(next, static_cast<int>(count));
    EXPECT_EQ(tables.back().left, 0);
    for (const PartUse& use : usesOf(design.circuit)) {
        const QString name = referenceOf(design.circuit, *use.component, use.path);
        EXPECT_TRUE(references.contains(name) || name.size() > 20) << name.toStdString();
    }
    // One table low on a page has one row at least, and says how many are left.
    Design low = design;
    for (Page& page : low.circuit.pages) {
        page.tables.clear();
    }
    low.circuit.pages.front().tables.append({QUuid::createUuid(), {10 * kGrid, 12 * kGrid}});
    const auto one = partsTables(low);
    ASSERT_EQ(one.size(), 1u);
    EXPECT_GE(one.front().rows, 1);
    EXPECT_EQ(one.front().rows + one.front().left, static_cast<int>(count));
    const auto* said = std::get_if<drawing::Label>(&one.front().items.back().shape);
    ASSERT_TRUE(said);
    EXPECT_TRUE(said->text.contains(QString::number(one.front().left))) << said->text.toStdString();
    // It is moved, copied and deleted as anything else on a page, and drawn where it is.
    const QUuid id = low.circuit.pages.front().tables.front().id, page = low.circuit.pages.front().id;
    ASSERT_TRUE(transform(low, page, {id}, {{5 * kGrid, 40 * kGrid}}));
    EXPECT_EQ(low.circuit.pages.front().tables.front().at, (Point{15 * kGrid, 52 * kGrid}));
    const auto items = itemsOf(low, low.circuit.pages.front(), electrical::SymbolStyle::Iec);
    EXPECT_TRUE(std::ranges::any_of(items, [&](const drawing::Item& i) { return i.owner == id; }));
    ASSERT_TRUE(erase(low, page, {id}));
    EXPECT_TRUE(partsTables(low).empty());
}
