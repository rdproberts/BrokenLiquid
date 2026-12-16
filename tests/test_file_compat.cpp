// Part files that hold more than this version understands (ADR 0009): features and data of an
// add-on that is not installed, or features of a newer version. The part must open, the rest of
// it must build, and saving must write the foreign data back unchanged.

#include "assembly/AssemblyRebuild.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <BRepPrimAPI_MakeBox.hxx>

#include <QFile>
#include <QTemporaryDir>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <map>

using namespace bl;
using nlohmann::json;

namespace {

std::map<QString, QByteArray> entriesOf(const QString& path) {
    std::map<QString, QByteArray> out;
    QZipReader zip(path);
    for (const QZipReader::FileInfo& info : zip.fileInfoList()) {
        if (info.isFile) {
            out[info.filePath] = zip.fileData(info.filePath);
        }
    }
    return out;
}

void writeEntries(const QString& path, const std::map<QString, QByteArray>& entries) {
    QZipWriter zip(path);
    for (const auto& [name, bytes] : entries) {
        zip.addFile(name, bytes);
    }
    zip.close();
}

json modelOf(const std::map<QString, QByteArray>& entries) {
    return json::parse(entries.at(QStringLiteral("model.json")).toStdString());
}

} // namespace

TEST(PartFile, KeepsWhatAnAddOnOrANewerVersionWrote) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("study.blpart"));

    doc::PartModel m;
    doc::addImport(m, BRepPrimAPI_MakeBox(10, 10, 10).Shape(), QStringLiteral("Block"), QString());
    doc::addImport(m, BRepPrimAPI_MakeBox(gp_Pnt(20, 0, 0), 5, 5, 5).Shape(), QStringLiteral("Cube"), QString());
    QString error;
    ASSERT_TRUE(doc::savePart(m, path, &error)) << error.toStdString();

    // What an add-on would add: a feature of its own between the two, data in model.json's
    // "addons" object, and a file under addons/. Plus a feature type from a newer version.
    std::map<QString, QByteArray> entries = entriesOf(path);
    json model = modelOf(entries);
    const json study = {{"id", "6c1d1a52-8f0a-4c55-9d3e-2f4b7c0e9a11"},
                        {"name", "Study1"},
                        {"type", "staticStudy"},
                        {"addon", "Simulation"},
                        {"suppressed", false},
                        {"loads", json::array({{{"face", "f3a9"}, {"force", 100.0}}})}};
    const json newer = {{"id", "0b7e3c9d-1f2a-4e6b-8c5d-9a0f1e2d3c4b"},
                        {"name", "Wrap1"},
                        {"type", "wrap"},
                        {"depth", 1.5}};
    model["features"].insert(model["features"].begin() + 1, study);
    model["features"].push_back(newer);
    model["addons"] = {{"simulation", {{"mesh", {{"size", 2.5}}}, {"units", "N"}}}};
    const QByteArray results("\x01\x02\x03 results", 11);
    entries[QStringLiteral("model.json")] = QByteArray::fromStdString(model.dump(1));
    entries[QStringLiteral("addons/simulation/results.bin")] = results;
    writeEntries(path, entries);

    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::PartModel& r = loaded.model;
    ASSERT_EQ(r.features.size(), 4u);
    EXPECT_EQ(r.features[1].type, doc::FeatureType::Unknown);
    EXPECT_EQ(r.features[1].unknown.type, "staticStudy");
    EXPECT_EQ(r.features[1].unknown.addon, QStringLiteral("Simulation"));
    EXPECT_EQ(r.features[3].type, doc::FeatureType::Unknown);
    EXPECT_TRUE(r.features[3].unknown.addon.isEmpty());

    // Everything else builds; the foreign features fail alone and say why.
    doc::rebuild(r);
    EXPECT_EQ(r.features[0].state, doc::FeatureState::Ok);
    EXPECT_EQ(r.features[2].state, doc::FeatureState::Ok);
    EXPECT_EQ(r.bodies.size(), 2u);
    EXPECT_EQ(r.features[1].state, doc::FeatureState::Error);
    EXPECT_TRUE(r.features[1].message.contains(QStringLiteral("Simulation add-on"))) << r.features[1].message.toStdString();
    EXPECT_EQ(r.features[3].state, doc::FeatureState::Error);
    EXPECT_TRUE(r.features[3].message.contains(QStringLiteral("\"wrap\""))) << r.features[3].message.toStdString();

    // What any feature allows still works on them: renaming and suppressing.
    r.features[1].name = QStringLiteral("Bracket load case");
    r.features[3].suppressed = true;
    const QString again = dir.filePath(QStringLiteral("again.blpart"));
    ASSERT_TRUE(doc::savePart(r, again, &error)) << error.toStdString();

    const std::map<QString, QByteArray> saved = entriesOf(again);
    const json back = modelOf(saved);
    json expectedStudy = study;
    expectedStudy["name"] = "Bracket load case";
    json expectedNewer = newer;
    expectedNewer["suppressed"] = true;
    ASSERT_EQ(back.at("features").size(), 4u);
    EXPECT_EQ(back.at("features").at(1), expectedStudy);
    EXPECT_EQ(back.at("features").at(3), expectedNewer);
    EXPECT_EQ(back.at("addons"), model.at("addons"));
    ASSERT_TRUE(saved.contains(QStringLiteral("addons/simulation/results.bin")));
    EXPECT_EQ(saved.at(QStringLiteral("addons/simulation/results.bin")), results);

    // And the saved file opens the same way again.
    doc::LoadedPart reopened = doc::loadPart(again);
    ASSERT_TRUE(reopened.ok) << reopened.error.toStdString();
    ASSERT_EQ(reopened.model.features.size(), 4u);
    EXPECT_EQ(reopened.model.features[1].type, doc::FeatureType::Unknown);
    EXPECT_EQ(reopened.model.features[1].name, QStringLiteral("Bracket load case"));
    EXPECT_TRUE(reopened.model.features[3].suppressed);
    EXPECT_EQ(reopened.model.addonFiles.size(), 1u);
}

// The plain-text form (ADR 0008) holds what the packed one does, gives the same bytes for the same
// part, and opens into the same model.
TEST(PartFile, PlainTextHoldsTheSameAndSavesTheSame) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    doc::PartModel m;
    doc::addImport(m, BRepPrimAPI_MakeBox(10, 10, 10).Shape(), QStringLiteral("Block"), QString());
    doc::addImport(m, BRepPrimAPI_MakeBox(gp_Pnt(20, 0, 0), 5, 5, 5).Shape(), QStringLiteral("Cube"), QString());
    m.addonData = R"({"simulation":{"units":"N"}})";
    m.fileId = QUuid::createUuid();
    const QByteArray results("\x01\x02\x03 results", 11);
    m.addonFiles.emplace_back(QStringLiteral("addons/simulation/results.bin"), results);
    doc::rebuild(m);

    const QString packed = dir.filePath(QStringLiteral("packed.blpart"));
    const QString text = dir.filePath(QStringLiteral("text.blpart"));
    const QString again = dir.filePath(QStringLiteral("again.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, packed, &error)) << error.toStdString();
    ASSERT_TRUE(doc::savePart(m, text, &error, {}, true)) << error.toStdString();
    ASSERT_TRUE(doc::savePart(m, again, &error, {}, true)) << error.toStdString();

    const auto bytesOf = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    const QByteArray content = bytesOf(text);
    ASSERT_TRUE(content.startsWith('{'));
    EXPECT_EQ(content, bytesOf(again)); // nothing in it changes from one save to the next
    const json whole = json::parse(content.toStdString());
    EXPECT_FALSE(whole.contains("saved"));
    EXPECT_EQ(whole.at("type"), "part");
    EXPECT_EQ(whole.at("files").size(), 3u); // two bodies, one add-on file
    for (const auto& [name, value] : whole.at("files").items()) {
        EXPECT_EQ(value.is_array(), name.starts_with("shapes/")) << name; // text B-rep, a line each
    }

    doc::LoadedPart loaded = doc::loadPart(text);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_TRUE(loaded.plainText);
    EXPECT_FALSE(doc::loadPart(packed).plainText);
    EXPECT_EQ(assembly::partFileId(text), m.fileId); // how assemblies find a part that moved
    doc::rebuild(loaded.model);
    ASSERT_EQ(loaded.model.bodies.size(), 2u);
    EXPECT_EQ(loaded.model.addonFiles, m.addonFiles);

    // Packed again, it is the file the original packs to (but for when it was saved).
    const QString repacked = dir.filePath(QStringLiteral("repacked.blpart"));
    ASSERT_TRUE(doc::savePart(loaded.model, repacked, &error)) << error.toStdString();
    const std::map<QString, QByteArray> first = entriesOf(packed), second = entriesOf(repacked);
    EXPECT_EQ(modelOf(first), modelOf(second));
    for (const auto& [name, bytes] : first) {
        if (name.startsWith(QLatin1String("shapes/"))) {
            ASSERT_TRUE(second.contains(name)) << name.toStdString();
            EXPECT_EQ(second.at(name).size(), bytes.size()) << name.toStdString();
        }
    }

    // A damaged text file says so.
    QFile broken(dir.filePath(QStringLiteral("broken.blpart")));
    ASSERT_TRUE(broken.open(QIODevice::WriteOnly));
    broken.write(content.left(content.size() / 2));
    broken.close();
    const doc::LoadedPart bad = doc::loadPart(broken.fileName());
    EXPECT_FALSE(bad.ok);
    EXPECT_TRUE(bad.error.contains(QStringLiteral("could not be read"))) << bad.error.toStdString();
}
