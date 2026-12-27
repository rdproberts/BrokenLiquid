// Equations and global variables (PLAN.md 6.4): the expression language, and equations that
// drive sketch dimensions and feature values through the rebuild.

#include "core/Expression.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <numbers>

using namespace bl;
using expr::Quantity;

namespace {

constexpr double kDeg = std::numbers::pi / 180.0;

struct Eval {
    std::optional<Quantity> value;
    std::string error;
};

Eval run(const std::string& text, const std::map<std::string, Quantity>& names = {}, double lengthUnit = 1.0) {
    Eval out;
    const expr::Expression e = expr::Expression::parse(text, &out.error);
    if (!e.valid()) {
        return out;
    }
    auto lookup = [&names](const std::string& name, std::string*) -> std::optional<Quantity> {
        const auto it = names.find(name);
        return it == names.end() ? std::nullopt : std::optional<Quantity>(it->second);
    };
    out.value = e.evaluate(lookup, lengthUnit, &out.error);
    return out;
}

double length(const std::string& text, const std::map<std::string, Quantity>& names = {}, double lengthUnit = 1.0) {
    const Eval r = run(text, names, lengthUnit);
    EXPECT_TRUE(r.value) << text << ": " << r.error;
    if (!r.value) {
        return NAN;
    }
    const std::optional<double> mm = expr::asLength(*r.value, lengthUnit);
    EXPECT_TRUE(mm) << text << " is " << expr::describe(*r.value);
    return mm.value_or(NAN);
}

std::string errorOf(const std::string& text, const std::map<std::string, Quantity>& names = {}) {
    const Eval r = run(text, names);
    EXPECT_FALSE(r.value) << text;
    return r.error;
}

// A part: a 40 x 20 rectangle on the Front plane with its width (D1) and height (D2)
// dimensioned, extruded 10.
struct Block {
    doc::PartModel m;
    QUuid sketch;
    QUuid extrude;

    Block() {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch1");
        s.plane = doc::standardPlane(0);
        const auto lines = sketch::addRectangle(s.sketch, {0, 0}, {40, 20});
        s.sketch.addRelation(sketch::ConstraintType::Coincident, {s.sketch.curve(lines[0])->p1, s.sketch.origin()});
        s.sketch.addDimension(sketch::ConstraintType::Distance, {lines[0]}, 40.0); // D1
        s.sketch.addDimension(sketch::ConstraintType::Distance, {lines[1]}, 20.0); // D2
        sketch = s.id;
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        doc::Feature f;
        f.type = doc::FeatureType::Extrude;
        f.name = QStringLiteral("Extrude1");
        f.body = QUuid::createUuid();
        f.extrude.sketch = sketch;
        f.extrude.depth = 10.0;
        extrude = f.id;
        m.features.push_back(f);
        doc::rebuild(m);
    }

    void set(std::vector<std::pair<QString, QString>> equations) {
        m.equations.clear();
        for (const auto& [target, expression] : equations) {
            doc::Equation eq;
            eq.target = target;
            eq.expression = expression;
            m.equations.push_back(eq);
        }
        doc::rebuild(m);
    }
    double volume() const { return m.bodies.empty() ? 0.0 : kernel::computeStats(m.bodies.front().shape).volume; }
    const doc::Equation& eq(size_t i) const { return m.equations.at(i); }
};

} // namespace

TEST(Expression, NumbersUnitsAndPrecedence) {
    EXPECT_DOUBLE_EQ(length("40mm"), 40.0);
    EXPECT_DOUBLE_EQ(length("2.5 cm"), 25.0);
    EXPECT_DOUBLE_EQ(length("1in + 1\""), 50.8);
    EXPECT_DOUBLE_EQ(length("0.5m - 1ft"), 500.0 - 304.8);
    EXPECT_DOUBLE_EQ(length("2 + 3 * 4"), 14.0);
    EXPECT_DOUBLE_EQ(length("(2 + 3) * 4"), 20.0);
    EXPECT_DOUBLE_EQ(length("-2^2"), -4.0);
    EXPECT_DOUBLE_EQ(length("2^3^2"), 512.0);
    EXPECT_DOUBLE_EQ(length("1e1mm / 4"), 2.5);
    EXPECT_DOUBLE_EQ(length(".5"), 0.5);
    // Plain numbers count in the document unit where they meet a length; factors stay factors.
    EXPECT_DOUBLE_EQ(length("2", {}, 25.4), 50.8);
    EXPECT_DOUBLE_EQ(length("1in + 1", {}, 25.4), 50.8);
    EXPECT_DOUBLE_EQ(length("10mm * 2", {}, 25.4), 20.0);
    // Angles: degrees, radians, plain numbers as degrees in trigonometry.
    const Eval angle = run("30deg + 0.5rad + 15°");
    ASSERT_TRUE(angle.value);
    EXPECT_NEAR(*expr::asAngle(*angle.value), 45 * kDeg + 0.5, 1e-12);
    EXPECT_NEAR(*expr::asAngle(*run("90").value), 90 * kDeg, 1e-12);
    EXPECT_NEAR(run("sin(30)").value->value, 0.5, 1e-12);
    EXPECT_NEAR(run("cos(pi * 1rad)").value->value, -1.0, 1e-12);
    EXPECT_NEAR(*expr::asAngle(*run("atan2(10mm, 10mm)").value), 45 * kDeg, 1e-12);
    EXPECT_NEAR(*expr::asAngle(*run("asin(0.5)").value), 30 * kDeg, 1e-12);
}

TEST(Expression, FunctionsNamesAndDimensions) {
    const std::map<std::string, Quantity> names = {
        {"Width", {40.0, 1, 0}}, {"Sketch1.D1", {25.0, 1, 0}}, {"Sketch 2.D1", {7.0, 1, 0}}, {"n", {3.0, 0, 0}}};
    EXPECT_DOUBLE_EQ(length("Width / 2", names), 20.0);
    EXPECT_DOUBLE_EQ(length("Width - Sketch1.D1", names), 15.0);
    EXPECT_DOUBLE_EQ(length("\"Sketch 2\".D1 * n", names), 21.0);
    EXPECT_DOUBLE_EQ(length("sqrt(Width * Width)", names), 40.0);
    EXPECT_DOUBLE_EQ(length("min(Width, 30mm, Sketch1.D1)", names), 25.0);
    EXPECT_DOUBLE_EQ(length("max(Width, 5)", names), 40.0);
    EXPECT_DOUBLE_EQ(length("abs(-Width)", names), 40.0);
    // Rounding works in the document unit.
    EXPECT_DOUBLE_EQ(length("round(33mm)", {}, 25.4), 25.4);
    EXPECT_DOUBLE_EQ(length("floor(10.7)"), 10.0);
    EXPECT_DOUBLE_EQ(length("ceil(10.2mm)"), 11.0);
    // An area and a volume come out as such.
    const Eval area = run("Width * Sketch1.D1", names);
    ASSERT_TRUE(area.value);
    EXPECT_EQ(area.value->length, 2);
    EXPECT_EQ(expr::describe(*area.value), "an area");
    std::string why;
    EXPECT_FALSE(expr::asLength(*area.value, 1.0, &why));
    EXPECT_EQ(why, "This needs a length, not an area");
    EXPECT_FALSE(expr::asNumber(*run("Width", names).value));
    // References, each once.
    const expr::Expression e = expr::Expression::parse("Width + Width / \"Sketch 2\".D1 + pi * n");
    EXPECT_EQ(e.references(), (std::vector<std::string>{"Width", "Sketch 2.D1", "n"}));
}

TEST(Expression, Errors) {
    EXPECT_EQ(errorOf(""), "Enter a value or an expression");
    EXPECT_EQ(errorOf("2 +"), "The expression ends too soon");
    EXPECT_EQ(errorOf("(2 + 3"), "A ')' is missing");
    EXPECT_EQ(errorOf("2 3"), "Unexpected '3'");
    EXPECT_EQ(errorOf("2x"), "Unexpected 'x'");
    EXPECT_EQ(errorOf("2 $ 3"), "Unexpected '$'");
    EXPECT_EQ(errorOf("foo(2)"), "Unknown function 'foo'");
    EXPECT_EQ(errorOf("atan2(1)"), "atan2 takes 2 values");
    EXPECT_EQ(errorOf("Height"), "Unknown name 'Height'");
    EXPECT_EQ(errorOf("1 / 0"), "Division by zero");
    EXPECT_EQ(errorOf("10mm + 2mm * 3mm"), "Cannot add an area to a length");
    EXPECT_EQ(errorOf("sin(10mm)"), "sin needs an angle, not a length");
    EXPECT_EQ(errorOf("sqrt(-4)"), "sqrt of a negative number");
    EXPECT_EQ(errorOf("2mm ^ 0.5"), "a length can only be raised to a whole power");
    EXPECT_EQ(errorOf("\"Sketch 2.D1"), "A quoted name is missing its closing \"");
    EXPECT_EQ(errorOf("asin(2)"), "asin needs a value from -1 to 1");
    EXPECT_EQ(errorOf("1.2.3"), "Not a number: '1.2.3'");
}

TEST(Expression, DeepNestingFailsCleanly) {
    // Text from a damaged or hand-edited file can nest without end; it fails with a reason instead
    // of running out of stack in the parser, the evaluation or the tree's destruction.
    const std::string tooComplex = "The expression is too complex";
    const int n = 100000;
    EXPECT_EQ(errorOf(std::string(n, '(') + "1" + std::string(n, ')')), tooComplex);
    EXPECT_EQ(errorOf(std::string(n, '-') + "1"), tooComplex);
    std::string sum = "1";
    std::string power = "1";
    std::string calls = "1";
    for (int i = 0; i < n; ++i) {
        sum += "+1";
        power += "^1";
    }
    for (int i = 0; i < n / 10; ++i) {
        calls = "abs(" + calls + ")";
    }
    EXPECT_EQ(errorOf(sum), tooComplex);
    EXPECT_EQ(errorOf(power), tooComplex);
    EXPECT_EQ(errorOf(calls), tooComplex);
    // Nesting people write still works.
    EXPECT_DOUBLE_EQ(run(std::string(50, '(') + "2" + std::string(50, ')')).value->value, 2.0);
    std::string fifty = "0";
    for (int i = 0; i < 50; ++i) {
        fifty += " + 1";
    }
    EXPECT_DOUBLE_EQ(run(fifty).value->value, 50.0);
}

TEST(Expression, NamesAndRenaming) {
    EXPECT_TRUE(expr::isVariableName("Width"));
    EXPECT_TRUE(expr::isVariableName("wall_2"));
    EXPECT_FALSE(expr::isVariableName("2wall"));
    EXPECT_FALSE(expr::isVariableName("my width"));
    EXPECT_FALSE(expr::isVariableName("Sketch1.D1"));
    EXPECT_FALSE(expr::isVariableName("sin"));
    EXPECT_FALSE(expr::isVariableName("mm"));
    EXPECT_FALSE(expr::isVariableName("pi"));
    EXPECT_EQ(expr::quoteName("Sketch1", "D1"), "Sketch1.D1");
    EXPECT_EQ(expr::quoteName("Base sketch", "D1"), "\"Base sketch\".D1");
    using expr::Named;
    // A sketch and a variable with the same name: each is renamed without the other.
    EXPECT_EQ(expr::renameReferences("Sketch1.D1 * 2 + Sketch10.D1 + Sketch1", "Sketch1", "Base", Named::Feature),
              "Base.D1 * 2 + Sketch10.D1 + Sketch1");
    EXPECT_EQ(expr::renameReferences("Sketch1.D1 * 2 + Sketch10.D1 + Sketch1", "Sketch1", "Base", Named::Variable),
              "Sketch1.D1 * 2 + Sketch10.D1 + Base");
    EXPECT_EQ(expr::renameReferences("Sketch1.D1/2", "Sketch1", "Base sketch", Named::Feature), "\"Base sketch\".D1/2");
    EXPECT_EQ(expr::renameReferences("\"Base sketch\".D1 + 1", "Base sketch", "Sketch1", Named::Feature), "Sketch1.D1 + 1");
    EXPECT_EQ(expr::renameReferences("sin(30) + 2 (", "sin", "cos", Named::Variable), "sin(30) + 2 (");
    EXPECT_EQ(expr::renameReferences("sin(30) + sin", "sin", "cos", Named::Variable), "sin(30) + cos");
}

TEST(Equations, DriveDimensionsAndFeatures) {
    Block b;
    EXPECT_NEAR(b.volume(), 40 * 20 * 10, 1e-6);
    b.set({{"Width", "60mm"}, {"Sketch1.D1", "Width"}, {"Sketch1.D2", "Width / 4"}, {"Extrude1.Depth", "Sketch1.D2 * 2"}});
    for (const doc::Equation& eq : b.m.equations) {
        EXPECT_TRUE(eq.error.isEmpty()) << eq.target.toStdString() << ": " << eq.error.toStdString();
    }
    EXPECT_EQ(b.eq(0).valueText, QStringLiteral("60.00 mm"));
    EXPECT_EQ(b.eq(3).valueText, QStringLiteral("30.00 mm"));
    EXPECT_NEAR(b.volume(), 60 * 15 * 30, 1e-6);
    EXPECT_DOUBLE_EQ(b.m.feature(b.extrude)->extrude.depth, 30.0);

    // Equations listed in any order work out in dependency order.
    b.set({{"Extrude1.Depth", "Sketch1.D2 * 2"}, {"Sketch1.D2", "Width / 4"}, {"Width", "40"}});
    EXPECT_TRUE(b.eq(0).error.isEmpty()) << b.eq(0).error.toStdString();
    EXPECT_NEAR(b.volume(), 60 * 10 * 20, 1e-6); // D1 keeps the 60 it was given

    // Plain numbers follow the part's unit.
    b.m.units.system = UnitSystem::Inch;
    b.set({{"Sketch1.D1", "2"}, {"Extrude1.Depth", "1in + 5mm"}});
    EXPECT_NEAR(b.volume(), 50.8 * 10 * 30.4, 1e-6);
    EXPECT_EQ(b.eq(0).valueText, QStringLiteral("2.00 in"));
}

TEST(Equations, ErrorsChangeNothing) {
    Block b;
    b.set({{"A", "B + 1"}, {"B", "A * 2"}, {"C", "5"}, {"Sketch1.D9", "5"}, {"Extrude1.Depth", "Missing"},
           {"C", "6"}, {"2x", "1"}, {"Extrude1.Depth", "10mm * 2mm"}});
    EXPECT_EQ(b.eq(0).error, QStringLiteral("These equations depend on each other: A → B → A."));
    EXPECT_EQ(b.eq(1).error, b.eq(0).error);
    EXPECT_TRUE(b.eq(2).error.isEmpty());
    EXPECT_EQ(b.eq(3).error, QStringLiteral("There is no Sketch1.D9 to set."));
    EXPECT_EQ(b.eq(4).error, QStringLiteral("There is no Missing."));
    EXPECT_EQ(b.eq(5).error, QStringLiteral("C is already set by an equation above."));
    EXPECT_TRUE(b.eq(6).error.startsWith(QStringLiteral("2x cannot be a variable name")));
    EXPECT_EQ(b.eq(7).error, QStringLiteral("Extrude1.Depth is already set by an equation above."));
    EXPECT_NEAR(b.volume(), 40 * 20 * 10, 1e-6);

    // Ranges: lengths above zero, counts whole.
    b.set({{"Extrude1.Depth", "-5"}});
    EXPECT_EQ(b.eq(0).error, QStringLiteral("Extrude1.Depth needs to be above zero."));
    EXPECT_NEAR(b.volume(), 40 * 20 * 10, 1e-6);
    b.set({{"Extrude1.Depth", "30deg"}});
    EXPECT_EQ(b.eq(0).error, QStringLiteral("This needs a length, not an angle"));

    // A value that references a failed one fails too.
    b.set({{"A", "1 +"}, {"Extrude1.Depth", "A"}});
    EXPECT_EQ(b.eq(0).error, QStringLiteral("The expression ends too soon"));
    EXPECT_EQ(b.eq(1).error, QStringLiteral("A has an error."));
}

TEST(Equations, LongChainsWork) {
    // Each equation uses the one after it, so working them out goes as deep as the chain is long.
    const int n = 20000;
    doc::PartModel m;
    for (int i = 0; i < n; ++i) {
        doc::Equation eq;
        eq.target = QStringLiteral("V%1").arg(i);
        eq.expression = i + 1 < n ? QStringLiteral("V%1 + 1").arg(i + 1) : QStringLiteral("1");
        m.equations.push_back(eq);
    }
    doc::applyEquations(m);
    EXPECT_TRUE(m.equations.front().error.isEmpty()) << m.equations.front().error.toStdString();
    EXPECT_EQ(m.equations.front().valueText, QString::number(n));

    // The same chain closed into a loop: every equation on it fails, none crashes.
    m.equations.back().expression = QStringLiteral("V0 + 1");
    doc::applyEquations(m);
    for (const doc::Equation& eq : m.equations) {
        ASSERT_TRUE(eq.error.startsWith(QStringLiteral("These equations depend on each other: V0 → V1 → V2"))) << eq.error.left(80).toStdString();
    }
}

TEST(Equations, SetsAValueOnce) {
    Block b;
    QString error;
    b.set({{"Width", "30"}, {"Sketch1.D1", "Width"}});
    EXPECT_TRUE(doc::setModelValue(b.m, QStringLiteral("Extrude1.Depth"), QStringLiteral("Width / 2"), &error)) << error.toStdString();
    EXPECT_EQ(b.m.equations.size(), 2u);
    doc::rebuild(b.m);
    EXPECT_NEAR(b.volume(), 30 * 20 * 15, 1e-6);
    for (const auto& [name, value] : {std::pair{"Sketch1.D1", "20"}, {"Extrude1.Depth", "0"}, {"Extrude1.Depth", "2 +"},
                                      {"Extrude1.Nothing", "5"}, {"New", "5"}}) {
        EXPECT_FALSE(doc::setModelValue(b.m, QLatin1String(name), QLatin1String(value), &error)) << name;
        EXPECT_FALSE(error.isEmpty()) << name;
    }
    EXPECT_EQ(b.m.equations.size(), 2u);
    doc::rebuild(b.m);
    EXPECT_NEAR(b.volume(), 30 * 20 * 15, 1e-6);
    EXPECT_TRUE(doc::setModelValue(b.m, QStringLiteral("Width"), QStringLiteral("35"), &error)) << error.toStdString();
    EXPECT_EQ(b.m.equations.size(), 2u);
    doc::rebuild(b.m);
    EXPECT_NEAR(b.volume(), 35 * 20 * 15, 1e-6); // a variable's equation is its value
}

TEST(Equations, GoWithWhatTheySet) {
    Block b;
    b.set({{"Width", "30"}, {"Sketch1.D1", "Width"}, {"Extrude1.Depth", "Width / 2"}});
    doc::Configuration row;
    row.name = QStringLiteral("Wide");
    row.cells.insert(QStringLiteral("Sketch1.D1"), QStringLiteral("50"));
    row.cells.insert(QStringLiteral("Width"), QStringLiteral("60"));
    b.m.configurations.push_back(row);
    const doc::PartModel before = b.m;
    sketch::Sketch& s = b.m.sketches[0].sketch;
    const auto d1 = std::find_if(s.constraints().begin(), s.constraints().end(),
                                 [](const sketch::Constraint& c) { return sketch::isDimension(c.type); });
    ASSERT_NE(d1, s.constraints().end());
    s.remove(d1->id);
    doc::dropLostEquations(b.m, before);
    ASSERT_EQ(b.m.equations.size(), 2u);
    EXPECT_EQ(b.m.equations[1].target, QStringLiteral("Extrude1.Depth"));
    EXPECT_EQ(b.m.configurations.back().cells.keys(), QStringList{QStringLiteral("Width")});
}

TEST(Equations, FeatureNamesStayApart) {
    Block b;
    const doc::PartModel before = b.m;
    doc::Feature second = b.m.features.back();
    second.id = QUuid::createUuid();
    second.name = b.m.featureName(b.m.features.back());
    b.m.features.push_back(second);
    second.id = QUuid::createUuid();
    b.m.features.push_back(second);
    doc::keepFeatureNamesApart(b.m, before);
    const size_t n = b.m.features.size();
    EXPECT_EQ(b.m.featureName(b.m.features[n - 3]), QStringLiteral("Extrude1"));
    EXPECT_EQ(b.m.featureName(b.m.features[n - 2]), QStringLiteral("Extrude2"));
    EXPECT_EQ(b.m.featureName(b.m.features[n - 1]), QStringLiteral("Extrude3"));
    EXPECT_TRUE(doc::featureNameTaken(b.m, QStringLiteral("Extrude2"), b.m.features[n - 1].id));
    EXPECT_FALSE(doc::featureNameTaken(b.m, QStringLiteral("Extrude2"), b.m.features[n - 2].id));
}

TEST(Equations, ValuesListAndRenaming) {
    Block b;
    const std::vector<doc::ModelValue> values = doc::modelValues(b.m);
    std::vector<QString> names;
    for (const doc::ModelValue& v : values) {
        names.push_back(v.name);
    }
    EXPECT_EQ(names, (std::vector<QString>{QStringLiteral("Sketch1.D1"), QStringLiteral("Sketch1.D2"),
                                           QStringLiteral("Extrude1.Depth"), QStringLiteral("Extrude1.Depth2"),
                                           QStringLiteral("Extrude1.Draft")}));
    EXPECT_DOUBLE_EQ(values[0].value, 40.0);

    b.set({{"Sketch1.D1", "50"}, {"Extrude1.Depth", "Sketch1.D1 / 5"}});
    doc::renameInEquations(b.m, QStringLiteral("Sketch1"), QStringLiteral("Base sketch"));
    b.m.sketch(b.sketch)->name = QStringLiteral("Base sketch");
    doc::rebuild(b.m);
    EXPECT_EQ(b.eq(0).target, QStringLiteral("Base sketch.D1"));
    EXPECT_EQ(b.eq(1).expression, QStringLiteral("\"Base sketch\".D1 / 5"));
    EXPECT_TRUE(b.eq(1).error.isEmpty()) << b.eq(1).error.toStdString();
    EXPECT_NEAR(b.volume(), 50 * 20 * 10, 1e-6);
}

TEST(Equations, SavesLoadsAndUndoes) {
    Block b;
    b.set({{"Width", "60mm"}, {"Sketch1.D1", "Width"}});
    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath(QStringLiteral("equations.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(b.m, file, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    ASSERT_EQ(loaded.model.equations.size(), 2u);
    EXPECT_TRUE(loaded.model.equations[1].sameInput(b.eq(1)));
    doc::rebuild(loaded.model);
    EXPECT_NEAR(kernel::computeStats(loaded.model.bodies.front().shape).volume, 60 * 20 * 10, 1e-6);

    // Changing an equation is one undoable step that restores the old geometry.
    doc::Document d(doc::DocumentType::Part, QStringLiteral("Part1"), b.m);
    d.transact(QStringLiteral("Equations"), [](doc::PartModel& m) {
        m.equations[0].expression = QStringLiteral("80mm");
        return true;
    });
    EXPECT_NEAR(kernel::computeStats(d.model().bodies.front().shape).volume, 80 * 20 * 10, 1e-6);
    d.undo();
    EXPECT_NEAR(kernel::computeStats(d.model().bodies.front().shape).volume, 60 * 20 * 10, 1e-6);
}

TEST(Equations, WhatIsSetByAnEquation) {
    Block b;
    b.set({{QStringLiteral("Width"), QStringLiteral("50mm")},
           {QStringLiteral("Sketch1.D1"), QStringLiteral("Width")},
           {QStringLiteral("Extrude1.Depth"), QStringLiteral("Width / 5")},
           {QStringLiteral("Extrude1.Depth2"), QStringLiteral("nonsense +")}});
    // The sketch's first driving dimension is D1, set by the second equation.
    const doc::SketchFeature* s = b.m.sketch(b.sketch);
    ASSERT_TRUE(s);
    sketch::Id d1 = 0, d2 = 0;
    for (const sketch::Constraint& c : s->sketch.constraints()) {
        if (sketch::isDimension(c.type) && c.driving) {
            (d1 == 0 ? d1 : d2) = c.id;
        }
    }
    ASSERT_NE(d1, 0);
    ASSERT_NE(d2, 0);
    EXPECT_EQ(doc::dimensionValueName(b.m, b.sketch, d1), QStringLiteral("Sketch1.D1"));
    EXPECT_EQ(doc::dimensionValueName(b.m, b.sketch, d2), QStringLiteral("Sketch1.D2"));
    EXPECT_TRUE(doc::dimensionValueName(b.m, b.sketch, 9999).isEmpty());
    const doc::Equation* width = doc::equationSetting(b.m, QStringLiteral("Sketch1.D1"));
    ASSERT_TRUE(width);
    EXPECT_EQ(width->expression, QStringLiteral("Width"));
    EXPECT_FALSE(doc::equationSetting(b.m, QStringLiteral("Sketch1.D2")));
    // One with an error sets nothing, so it is not counted.
    EXPECT_FALSE(doc::equationSetting(b.m, QStringLiteral("Extrude1.Depth2")));
    const std::vector<const doc::Equation*> extrude = doc::equationsSetting(b.m, b.extrude);
    ASSERT_EQ(extrude.size(), 1u);
    EXPECT_EQ(extrude.front()->target, QStringLiteral("Extrude1.Depth"));
    EXPECT_EQ(doc::equationsSetting(b.m, b.sketch).size(), 1u);
}
