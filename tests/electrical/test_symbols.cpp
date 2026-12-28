// Symbols: their files, how they are turned, and the ones that come with the program.

#include "drawing/Output.h"
#include "electrical/Symbol.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <set>

using namespace bl;
using namespace bl::electrical;
using drawing::Curve2;
using drawing::Item;
using Text = drawing::Label;
using drawing::P2;
using drawing::TextAlign;

namespace {

const Symbol& standard(const char* name) {
    const Symbol* symbol = standardSymbols().find(name);
    if (!symbol) {
        throw std::runtime_error(std::string("no symbol ") + name);
    }
    return *symbol;
}

std::vector<Item> drawn(const char* name, Pose pose = {}, SymbolStyle style = SymbolStyle::Iec, int unit = 1) {
    return itemsOf(standard(name), unit, style, pose, {{"reference", "R1"}, {"value", "10k"}});
}

const Text* textOf(const std::vector<Item>& items, const QString& text) {
    for (const Item& item : items) {
        if (const auto* l = std::get_if<Text>(&item.shape); l && l->text == text) {
            return l;
        }
    }
    return nullptr;
}

QByteArray approved(const QString& name, const QByteArray& made) {
    QFile golden(QStringLiteral(BL_GOLDEN "/") + name);
    if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
        EXPECT_TRUE(golden.open(QIODevice::WriteOnly));
        golden.write(made);
        return made;
    }
    EXPECT_TRUE(golden.open(QIODevice::ReadOnly)) << name.toStdString() << " is missing";
    return golden.readAll().replace("\r", "");
}

// Every unit of every symbol in a cell of its own, with its name.
drawing::Display sheetOf(SymbolStyle style) {
    drawing::Display sheet{420, 297, {}};
    double x = 8, y = 292, row = 0; // rows as high as their highest
    const auto text = [&](const QString& s, double height) {
        sheet.items.push_back({drawing::Layer::Format, {}, -1, Text{{x, y - 3}, s, height}});
    };
    for (const QString& name : standardSymbols().names()) {
        const Symbol& symbol = *standardSymbols().find(name);
        for (int unit = 1; unit <= symbol.units.size(); ++unit) {
            const QHash<QString, QString> texts{{"reference", symbol.prefix + "1"}, {"value", symbol.supply ? "+5V" : "10k"}};
            drawing::Box2 box;
            for (const Item& item : itemsOf(symbol, unit, style, {}, texts)) {
                box.add(item.box());
            }
            const double width = std::max({box.width() + 7, 24.0, drawing::textWidth(name, 1.8) + 5});
            if (x + width > 416) {
                x = 8, y -= row + 9, row = 0;
            }
            text(symbol.units.size() > 1 ? name + " " + unitLetters(unit) : name, 1.8);
            Pose pose;
            pose.at = {std::llround((x + 0.5 * (width - 7) - box.middle().x) / 2.54) * kGrid, std::llround((y - 6 - box.y1) / 2.54) * kGrid};
            for (Item& item : itemsOf(symbol, unit, style, pose, texts)) {
                sheet.items.push_back(std::move(item));
            }
            x += width, row = std::max(row, box.height());
        }
    }
    return sheet;
}

} // namespace

TEST(ElectricalSymbols, TheSetIsWithoutFault) {
    const auto& set = standardSymbols();
    EXPECT_GE(set.names().size(), 90);
    for (const QString& name : set.names()) {
        const Symbol& symbol = *set.find(name);
        SCOPED_TRACE(name.toStdString());
        EXPECT_EQ(faultsOf(symbol).join("; ").toStdString(), "");
        EXPECT_FALSE(symbol.title.isEmpty() || symbol.words.isEmpty());
        EXPECT_EQ(symbol.prefix.isEmpty(), symbol.supply);
        for (int unit = 1; unit <= symbol.units.size(); ++unit) {
            const SymbolUnit& u = symbol.units[unit - 1];
            EXPECT_EQ(set.pins(name, unit).size(), size_t(u.pins.size()));
            for (const auto style : {SymbolStyle::Iec, SymbolStyle::Ansi}) {
                for (int k = 0; k < 8; ++k) {
                    const Pose pose{{3 * kGrid, -7 * kGrid}, k % 4, k > 3};
                    const auto items = itemsOf(symbol, unit, style, pose, {{"reference", "X10"}, {"value", "4k7"}});
                    EXPECT_GE(items.size(), u.pins.size() + 1u);
                    EXPECT_EQ(clashesOf(items).join("; ").toStdString(), "") << "turned " << k;
                    for (const Pin& pin : u.pins) { // a wire's end touches it
                        const Point at = pose.apply(pin.at);
                        const P2 tip{planar::toMm(at.x), planar::toMm(at.y)};
                        EXPECT_TRUE(pin.length == 0 || std::ranges::any_of(items, [&](const Item& item) {
                            const auto* c = std::get_if<Curve2>(&item.shape);
                            return c && c->type == Curve2::Type::Line && sketch::length(c->a - tip) < 1e-9;
                        }));
                    }
                    for (const Item& item : items) {
                        const auto* l = std::get_if<Text>(&item.shape);
                        EXPECT_TRUE(!l || l->angle == 0.0 || std::abs(l->angle - 1.5707963) < 1e-6);
                    }
                }
            }
        }
    }
    EXPECT_FALSE(set.find("nothing"));
    EXPECT_TRUE(set.pins("nothing", 1).empty() && set.pins("resistor", 0).empty() && set.pins("resistor", 2).empty());
}

TEST(ElectricalSymbols, TheSheetOfAllLooksAsApproved) {
    for (const auto& [style, name] : {std::pair(SymbolStyle::Iec, "symbols-iec.svg"), std::pair(SymbolStyle::Ansi, "symbols-ansi.svg")}) {
        const auto sheet = sheetOf(style);
        for (const Item& item : sheet.items) {
            ASSERT_GT(item.box().y0, 4.0) << "the sheet is too small";
        }
        const QByteArray made = drawing::svgOf(sheet, "Symbols");
        EXPECT_TRUE(approved(name, made) == made) << name << " has changed: look at it, then set BL_UPDATE_GOLDEN";
        if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
            if (!QCoreApplication::instance()) { // for the texts
                static int argc = 1;
                static char program[] = "bl_tests", *argv[] = {program, nullptr};
                new QGuiApplication(argc, argv);
            }
            drawing::imageOf(sheet, 200).save(QString(BL_GOLDEN "/../../build/") + QString(name).replace("svg", "png"));
        }
    }
}

TEST(ElectricalSymbols, FilesAreReadBackAndWrittenTheSame) {
    const QDir folder(":/electrical/symbols");
    for (const QString& file : folder.entryList()) {
        QFile resource(folder.filePath(file));
        ASSERT_TRUE(resource.open(QIODevice::ReadOnly));
        const Symbol symbol = loadSymbol(folder.filePath(file));
        EXPECT_EQ(symbol.name + ".json", file);
        const QByteArray made = fileOf(symbol);
        EXPECT_EQ(symbolFrom(nlohmann::json::parse(made.toStdString())).title, symbol.title);
        EXPECT_TRUE(fileOf(symbolFrom(nlohmann::json::parse(made.toStdString()))) == made) << file.toStdString();
        if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
            QFile source(QStringLiteral(BL_GOLDEN "/../../resources/electrical/symbols/") + file);
            ASSERT_TRUE(source.open(QIODevice::WriteOnly));
            source.write(made);
        } else {
            EXPECT_TRUE(resource.readAll().replace("\r", "") == made) << file.toStdString() << " is not as the program writes it";
        }
    }
}

TEST(ElectricalSymbols, BrokenFilesSayWhy) {
    QTemporaryDir dir;
    const QString path = dir.filePath("mine.json");
    const auto why = [&](const QByteArray& content) -> std::string {
        QFile file(path);
        EXPECT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(content);
        file.close();
        try {
            loadSymbol(path);
        } catch (const std::runtime_error& e) {
            return e.what();
        }
        return "read";
    };
    const auto changed = [&](const std::function<void(nlohmann::json&)>& edit) {
        auto j = toJson(standard("resistor"));
        edit(j);
        return why(QByteArray::fromStdString(j.dump()));
    };
    EXPECT_EQ(changed([](auto&) {}), "read");
    EXPECT_EQ(why("{"), "mine.json: it is not JSON");
    EXPECT_EQ(why("[1, 2]"), "mine.json: it is no symbol: its \"schema\" cannot be read");
    EXPECT_EQ(changed([](auto& j) { j["schema"] = 9; }), "mine.json: it was made by a newer BrokenLiquid");
    EXPECT_EQ(changed([](auto& j) { j.erase("name"); }), "mine.json: it has no \"name\"");
    EXPECT_EQ(changed([](auto& j) { j["units"].clear(); }), "mine.json: it has no \"units\"");
    EXPECT_EQ(changed([](auto& j) { j["units"][0]["pins"][0]["kind"] = "magic"; }), "mine.json: \"magic\" is no kind of pin");
    EXPECT_EQ(changed([](auto& j) { j["units"][0]["pins"][0]["side"] = "under"; }), "mine.json: \"under\" is no side");
    EXPECT_EQ(changed([](auto& j) { j["units"][0]["pins"][0].erase("at"); }), "mine.json: \"at\" is missing");
    EXPECT_EQ(changed([](auto& j) { j["units"][0]["pins"][0]["at"] = {1e9, 0}; }), "mine.json: a length is not a number, or too large");
    EXPECT_EQ(changed([](auto& j) { j["units"][0]["iec"][0] = {{"blob", 1}}; }),
              "mine.json: something is drawn that is no line, arc, circle, fill or text");
    EXPECT_EQ(changed([](auto& j) { j["units"][0]["iec"][0] = {{"circle", {0, 0}}, {"radius", -1}}; }), "mine.json: an arc has no size");
    EXPECT_EQ(changed([](auto& j) { j["units"][0]["iec"] = "none"; }), "mine.json: \"iec\" is not a list");
    EXPECT_THROW(loadSymbol(dir.filePath("gone.json")), std::runtime_error);
}

TEST(ElectricalSymbols, TextsStayReadable) {
    const double r = 5.08;
    for (int k = 0; k < 8; ++k) {
        const auto items = drawn("resistor", {{}, k % 4, k > 3});
        const Text* reference = textOf(items, "R1");
        ASSERT_TRUE(reference);
        EXPECT_EQ(reference->angle, 0.0) << k;
        const auto box = reference->box();
        if (k % 2) { // upright: beside the body, going away from it
            EXPECT_TRUE(box.x1 < -1.0 || box.x0 > 1.0) << k;
        } else {
            EXPECT_TRUE(box.y1 < -1.0 || box.y0 > 1.0) << k;
            EXPECT_NEAR(box.middle().x, 0.0, 1e-9);
        }
    }
    // Numbers stand above their pin, or on its left when it is upright; names go on inside.
    const auto level = drawn("regulator"), upright = drawn("regulator", {{}, 1}), mirrored = drawn("regulator", {{}, 0, true});
    EXPECT_GT(textOf(level, "1")->at.y, 0.0);
    EXPECT_NEAR(textOf(level, "1")->at.x, -1.75 * r, 1e-9);
    EXPECT_EQ(textOf(level, "IN")->align, TextAlign::Left);
    EXPECT_EQ(textOf(level, "OUT")->align, TextAlign::Right);
    EXPECT_LT(textOf(upright, "1")->at.x, 0.0);
    EXPECT_NEAR(textOf(upright, "1")->at.y, -1.75 * r, 1e-9);
    EXPECT_EQ(textOf(upright, "IN")->align, TextAlign::Left); // now from below
    EXPECT_EQ(textOf(mirrored, "IN")->align, TextAlign::Right);
    // A gate's letter keeps its middle.
    const auto middle = [&](int turns, bool mirror) {
        const Text* l = textOf(drawn("gate-and", {{}, turns, mirror}), "&");
        return l ? std::hypot(l->at.x - 0.0, l->at.y - 0.0) : -1.0;
    };
    EXPECT_GT(middle(0, false), 0.0);
    EXPECT_NEAR(middle(0, false), middle(0, true), 1e-9);
}

TEST(ElectricalSymbols, UnitsAndStyles) {
    const auto quad = itemsOf(standard("gate-nand-quad"), 3, SymbolStyle::Ansi, {}, {{"reference", "U7"}});
    EXPECT_TRUE(textOf(quad, "U7C") && textOf(quad, "9") && textOf(quad, "10") && textOf(quad, "8") && !textOf(quad, "&"));
    EXPECT_TRUE(textOf(drawn("gate-nand-quad", {}, SymbolStyle::Iec, 3), "&"));
    EXPECT_TRUE(itemsOf(standard("resistor"), 2, SymbolStyle::Iec, {}, {}).empty());
    // One drawing serves for both styles.
    EXPECT_EQ(drawn("inductor").size(), drawn("inductor", {}, SymbolStyle::Ansi).size());
    EXPECT_FALSE(standard("inductor").units[0].iec.empty());
    EXPECT_TRUE(standard("inductor").units[0].ansi.empty());
    EXPECT_EQ((unitLetters(1) + unitLetters(26) + unitLetters(27) + unitLetters(703)).toStdString(), "AZAAAAA");
}

TEST(ElectricalSymbols, TheCheckerFindsMistakes) {
    const auto faults = [](const std::function<void(Symbol&)>& edit) {
        Symbol s = standard("opamp");
        edit(s);
        return faultsOf(s).join("; ").toStdString();
    };
    EXPECT_EQ(faults([](Symbol&) {}), "");
    EXPECT_EQ(faults([](Symbol& s) { s.units[0].pins[1].number = "3"; }), "The number 3 is on two pins");
    EXPECT_NE(faults([](Symbol& s) { s.units[0].pins[1].at.y += 1; }).find("Pin 4 is not on the grid of 2.54 mm"), std::string::npos);
    EXPECT_NE(faults([](Symbol& s) { s.units[0].pins[1].at = s.units[0].pins[0].at; }).find("The pins 3 and 4 are at the same place"), std::string::npos);
    EXPECT_NE(faults([](Symbol& s) { s.units[0].pins[2].length /= 2; }).find("Pin 1 does not reach the drawing"), std::string::npos);
    EXPECT_NE(faults([](Symbol& s) { s.units[0].fields[0].at = {0, 0}; }).find("is across a line"), std::string::npos);
    EXPECT_NE(faults([](Symbol& s) { s.units[0].fields[0] = {"value", s.units[0].fields[1].at}; }).find("touch"), std::string::npos);
    EXPECT_NE(faults([](Symbol& s) { s.units[0].iec.push_back({Curve2::line({0, 0}, {-20, 0})}); }).find("goes past the end of pin 3"), std::string::npos);
    EXPECT_NE(faults([](Symbol& s) { s.units[0].iec.clear(), s.units[0].ansi.clear(); }).find("Nothing is drawn"), std::string::npos);
}

TEST(ElectricalSymbols, ExportsHaveLayersOfTheirOwn) {
    drawing::Display sheet{100, 100, drawn("relay")};
    EXPECT_TRUE(drawing::dxfOf(sheet).contains("\nSymbol"));
    EXPECT_TRUE(drawing::svgOf(sheet).contains("class=\"Symbol\""));
    drawing::Display other{100, 100, {{drawing::Layer::Visible, {}, -1, Curve2::line({0, 0}, {1, 1})}}};
    EXPECT_FALSE(drawing::dxfOf(other).contains("\nSymbol")); // drawings of parts are written as before
}
