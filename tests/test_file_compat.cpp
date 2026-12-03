// Part files that hold more than this version understands (ADR 0009): features and data of an
// add-on that is not installed, or features of a newer version. The part must open, the rest of
// it must build, and saving must write the foreign data back unchanged.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <BRepPrimAPI_MakeBox.hxx>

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
