// Malformed native files must fail cleanly, never crash (PLAN.md 11.1, fuzz). A part with a bit of
// everything is saved, its model.json damaged in many seeded ways (values of the wrong kind,
// extreme numbers, missing keys, ids swapped for other ids, bytes flipped or cut off), and each
// damaged file opened: it either fails with a reason, or opens, rebuilds and saves again.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "sketch/Geometry.h"

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QTemporaryDir>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace bl;
using nlohmann::json;

namespace {

// A plate with a hole patterned along it, a reference plane, a fillet and an equation.
doc::PartModel samplePart() {
    doc::PartModel m;
    auto addSketch = [&m](const QString& name, const std::function<void(sketch::Sketch&)>& draw) {
        doc::SketchFeature s;
        s.name = s.planeName = name;
        s.plane = doc::standardPlane(0);
        draw(s.sketch);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        return entry.id;
    };
    const QUuid base = addSketch(QStringLiteral("Sketch1"), [](sketch::Sketch& s) {
        const auto lines = sketch::addRectangle(s, {0, 0}, {80, 30});
        s.addDimension(sketch::ConstraintType::Distance, {lines[0]});
    });
    doc::Feature plate;
    plate.type = doc::FeatureType::Extrude;
    plate.name = QStringLiteral("Extrude1");
    plate.body = QUuid::createUuid();
    plate.extrude.sketch = base;
    plate.extrude.depth = 8.0;
    m.features.push_back(plate);

    const QUuid hole = addSketch(QStringLiteral("Sketch2"), [](sketch::Sketch& s) { s.addCircle(10, 15, 3); });
    doc::Feature cut;
    cut.type = doc::FeatureType::Extrude;
    cut.name = QStringLiteral("ExtrudeCut1");
    cut.extrude.sketch = hole;
    cut.extrude.cut = true;
    cut.extrude.end = doc::EndCondition::ThroughAll;
    m.features.push_back(cut);

    doc::Feature pattern;
    pattern.type = doc::FeatureType::Pattern;
    pattern.name = QStringLiteral("LinearPattern1");
    pattern.pattern.features = {cut.id};
    pattern.pattern.direction.standard = 0;
    pattern.pattern.spacing = 15.0;
    pattern.pattern.count = 4;
    m.features.push_back(pattern);

    doc::Feature plane;
    plane.type = doc::FeatureType::Plane;
    plane.name = QStringLiteral("Plane1");
    m.features.push_back(plane);

    doc::rebuild(m);
    doc::Feature fillet;
    fillet.type = doc::FeatureType::Fillet;
    fillet.name = QStringLiteral("Fillet1");
    fillet.fillet.radius = 1.0;
    for (TopExp_Explorer it(m.bodies.front().shape, TopAbs_EDGE); it.More() && fillet.fillet.edges.size() < 2; it.Next()) {
        const kernel::EdgeRef ref = kernel::edgeReferenceTo(m.bodies.front().named, TopoDS::Edge(it.Current()));
        if (!ref.face1.empty() && ref.face1.find("Side") != std::string::npos && ref.face2.find("Side") != std::string::npos) {
            fillet.fillet.edges.push_back(ref);
        }
    }
    m.features.push_back(fillet);

    doc::Equation eq;
    eq.target = QStringLiteral("Sketch1.D1");
    eq.expression = QStringLiteral("80 mm");
    m.equations.push_back(eq);
    doc::rebuild(m);
    return m;
}

struct Container {
    std::vector<std::pair<QString, QByteArray>> files; // everything but model.json
    json model;
};

Container read(const QString& path) {
    Container c;
    QZipReader zip(path);
    for (const QZipReader::FileInfo& info : zip.fileInfoList()) {
        if (!info.isFile) {
            continue;
        }
        if (info.filePath == QLatin1String("model.json")) {
            c.model = json::parse(zip.fileData(info.filePath).toStdString());
        } else {
            c.files.emplace_back(info.filePath, zip.fileData(info.filePath));
        }
    }
    return c;
}

void write(const QString& path, const Container& c, const QByteArray& model) {
    QZipWriter zip(path);
    for (const auto& [name, bytes] : c.files) {
        zip.addFile(name, bytes);
    }
    zip.addFile(QStringLiteral("model.json"), model);
    zip.close();
}

void collect(json& j, std::vector<json*>& out) {
    out.push_back(&j);
    if (j.is_object()) {
        for (auto& item : j.items()) {
            collect(item.value(), out);
        }
    } else if (j.is_array()) {
        for (json& v : j) {
            collect(v, out);
        }
    }
}

// One structural change at a random place in the tree.
void damage(json& root, std::mt19937& rng) {
    std::vector<json*> nodes;
    collect(root, nodes);
    auto pick = [&rng](size_t n) { return std::uniform_int_distribution<size_t>(0, n - 1)(rng); };
    json& n = *nodes[1 + pick(nodes.size() - 1)];
    static const double numbers[] = {0.0, -1.0, 1.0, -1e9, 1e9, 1e300, -1e300, 0.5, 1e-300, 2147483647.0, -2147483648.0, 4294967296.0};
    switch (pick(10)) {
    case 0: n = nullptr; break;
    case 1: n = numbers[pick(std::size(numbers))]; break;
    case 2: n = "x"; break;
    case 3: n = json::array(); break;
    case 4: n = json::object(); break;
    case 5: n = true; break;
    case 6: // another value of the same tree (ids swapped for other ids, a sketch for a feature)
        n = *nodes[1 + pick(nodes.size() - 1)];
        break;
    case 7:
        if (n.is_array() && !n.empty()) {
            if (pick(2) == 0) {
                n.erase(pick(n.size()));
            } else {
                n.push_back(n[pick(n.size())]);
            }
        }
        break;
    case 8:
        if (n.is_object() && !n.empty()) {
            auto it = n.begin();
            std::advance(it, static_cast<long>(pick(n.size())));
            n.erase(it);
        }
        break;
    default:
        if (n.is_number()) {
            n = n.get<double>() * (pick(2) == 0 ? -1.0 : 1e6);
        }
        break;
    }
}

// Opens the file; what opens must rebuild and save again.
void openAndUse(const QString& path, const QString& again) {
    doc::LoadedPart loaded = doc::loadPart(path);
    if (!loaded.ok) {
        EXPECT_FALSE(loaded.error.isEmpty());
        return;
    }
    doc::rebuild(loaded.model);
    doc::rebuild(loaded.model); // and again, from what it built
    QString error;
    doc::savePart(loaded.model, again, &error);
}

} // namespace

TEST(FileFuzz, DamagedModelsFailCleanly) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString original = dir.filePath(QStringLiteral("part.blpart"));
    const doc::PartModel part = samplePart();
    for (const doc::Feature& f : part.features) {
        ASSERT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << ": " << f.message.toStdString();
    }
    ASSERT_TRUE(doc::savePart(part, original));
    const Container c = read(original);
    ASSERT_TRUE(c.model.is_object());

    const QString damaged = dir.filePath(QStringLiteral("damaged.blpart"));
    const QString again = dir.filePath(QStringLiteral("again.blpart"));
    // BL_FUZZ_ROUNDS and BL_FUZZ_SEED run a longer or different search locally.
    const QByteArray roundsEnv = qgetenv("BL_FUZZ_ROUNDS");
    const QByteArray seedEnv = qgetenv("BL_FUZZ_SEED");
    const int rounds = roundsEnv.isEmpty() ? 150 : roundsEnv.toInt();
    std::mt19937 rng(seedEnv.isEmpty() ? 20261202u : seedEnv.toUInt());
    for (int round = 0; round < rounds; ++round) {
        json model = c.model;
        const int changes = 1 + static_cast<int>(rng() % 3);
        for (int k = 0; k < changes; ++k) {
            damage(model, rng);
        }
        write(damaged, c, QByteArray::fromStdString(model.dump()));
        SCOPED_TRACE("structural round " + std::to_string(round));
        openAndUse(damaged, again);
    }
    const std::string text = c.model.dump();
    for (int round = 0; round < rounds / 4; ++round) {
        std::string bytes = text;
        if (round % 2 == 0) {
            bytes.resize(rng() % bytes.size()); // cut off
        } else {
            for (int k = 0; k < 4; ++k) {
                bytes[rng() % bytes.size()] = static_cast<char>(rng() % 256); // flipped
            }
        }
        write(damaged, c, QByteArray::fromStdString(bytes));
        SCOPED_TRACE("byte round " + std::to_string(round));
        openAndUse(damaged, again);
    }
}
