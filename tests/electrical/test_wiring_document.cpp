#include "assembly/AssemblyRebuild.h"
#include "bench/ProjectFixture.h"
#include "doc/Thumbnail.h"
#include "electrical/WiringDocument.h"
#include "python/Host.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace bl::electrical {
namespace {

TEST(ElectricalWiringDocument, PreviewIsOptInAndOpeningDoesNotDependOnTheSwitch) {
    const auto& types = python::documentTypes();
    const auto* kind = types.forFile("sample.BLELEC");
    ASSERT_TRUE(kind);
    EXPECT_EQ(kind->type, kElectricalType);
    EXPECT_TRUE(kind->preview);
    EXPECT_TRUE(kind->text);
    QTemporaryDir dir;
    python::HeadlessHost host;
    QString error;
    auto* d = qobject_cast<WiringDocument*>(host.create(kElectricalType, Units{UnitSystem::Millimetre, 4}, &error));
    ASSERT_TRUE(d) << error.toStdString();
    EXPECT_TRUE(d->isPristine());
    EXPECT_TRUE(d->assemblyProblem().isEmpty());
    const auto id = d->fileId();
    const auto path = dir.filePath("free.blelec");
    ASSERT_TRUE(host.save(*d, path, &error)) << error.toStdString();
    ASSERT_TRUE(d->transact("Add device", [](Project& p) {
        p = addDevice(std::move(p), Device{.tag = "J1"});
        return true;
    }));
    EXPECT_TRUE(d->isModified());
    d->undo();
    EXPECT_FALSE(d->isModified());
    EXPECT_TRUE(d->project().devices.empty());
    d->redo();
    EXPECT_TRUE(d->isModified());
    const auto folder = dir.filePath("autosave");
    {
        doc::AutosaveSession session(folder, types.suffixes());
        ASSERT_TRUE(types.autosave(session, *d, &error)) << error.toStdString();
        session.leaveForRecovery();
    }
    doc::AutosaveSession next(folder, types.suffixes());
    const auto found = next.findRecoverable();
    ASSERT_EQ(found.size(), 1u);
    auto back = types.recover(found.front(), host.cache(), &error);
    ASSERT_TRUE(back) << error.toStdString();
    EXPECT_TRUE(back->isModified());
    EXPECT_EQ(back->filePath(), path);
    EXPECT_EQ(back->fileId(), id);
    EXPECT_EQ(toJson(static_cast<WiringDocument&>(*back).project()), toJson(d->project()));
    ASSERT_TRUE(host.save(*d, dir.filePath("copy.blelec"), &error));
    const auto copy = d->fileId();
    EXPECT_NE(copy, id);
    d->undo();
    EXPECT_EQ(d->fileId(), copy);
    host.close(*d);
    auto* opened = qobject_cast<WiringDocument*>(host.open(path, &error));
    ASSERT_TRUE(opened) << error.toStdString();
    EXPECT_EQ(opened->units().decimals, 4);
    EXPECT_EQ(opened->fileId(), id);
    EXPECT_TRUE(opened->project().devices.empty());
}

TEST(ElectricalWiringDocument, TextAndPackedOpenTheSameFiveThousandWires) {
    QTemporaryDir dir;
    const auto kind = wiringKind();
    WiringDocument source("Panel", bench::wiringProject());
    QString error;
    assembly::PartCache cache;
    for (bool plain : {false, true}) {
        const auto path = dir.filePath(plain ? "text.blelec" : "packed.blelec");
        source.setPlainText(plain);
        ASSERT_TRUE(kind.write(source, path, &error)) << error.toStdString();
        if (!plain) EXPECT_FALSE(doc::thumbnailIn(path).isNull());
        auto loaded = kind.read({path, "Panel", path}, cache, &error);
        auto* d = qobject_cast<WiringDocument*>(loaded.get());
        ASSERT_TRUE(d) << error.toStdString();
        EXPECT_FALSE(d->isModified());
        EXPECT_EQ(d->plainText(), plain);
        EXPECT_EQ(d->project().wires.size(), 5000);
        EXPECT_EQ(d->connections().groups.size(), 100);
        EXPECT_EQ(toJson(source.project()), toJson(d->project()));
    }
}

TEST(ElectricalWiringDocument, FollowsTheAssemblyByIdAndReportsAMissingFile) {
    QTemporaryDir dir;
    python::HeadlessHost host;
    QString error;
    const auto save = [&](const QString& path) {
        auto* assembly = host.create(doc::DocumentType::Assembly, std::nullopt, &error);
        if (!assembly || !host.save(*assembly, path, &error)) return QUuid{};
        auto id = assembly->fileId();
        host.close(*assembly);
        return id;
    };
    const auto before = dir.filePath("case.blasm"), moved = dir.filePath("parts/frame.blasm");
    const auto id = save(before);
    ASSERT_FALSE(id.isNull()) << error.toStdString();
    Project p;
    p.assembly = {id, before};
    WiringDocument d("Panel", p);
    EXPECT_TRUE(d.assemblyProblem().isEmpty());
    const auto path = dir.filePath("panel.blelec");
    ASSERT_TRUE(host.save(d, path, &error)) << error.toStdString();
    ASSERT_TRUE(QDir(dir.path()).mkdir("parts"));
    ASSERT_TRUE(QFile::rename(before, moved));
    ASSERT_NE(save(before), id);
    auto* linked = qobject_cast<WiringDocument*>(host.open(path, &error));
    ASSERT_TRUE(linked) << error.toStdString();
    EXPECT_EQ(linked->project().assembly.path, moved);
    EXPECT_TRUE(linked->assemblyProblem().isEmpty());
    ASSERT_TRUE(QFile::remove(moved));
    linked->regenerate();
    EXPECT_FALSE(linked->assemblyProblem().isEmpty());
    EXPECT_EQ(linked->project().assembly.id, id);
    EXPECT_NE(linked->project().assembly.path, before);
}

} // namespace
} // namespace bl::electrical
