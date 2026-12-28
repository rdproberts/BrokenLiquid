#include "doc/Document.h"
#include "python/Host.h"

#include <QFile>
#include <QTemporaryDir>

#include <gtest/gtest.h>

namespace bl {
namespace {

// Reuse the ordinary undo stack. This format stores only the chosen precision, as one line of text.
const doc::DocumentType testType{QStringLiteral("precision")};

auto precision(const QString& title, const Units& units, assembly::PartCache&) {
    doc::PartModel model;
    model.units = units;
    return std::make_unique<doc::Document>(testType, title, std::move(model));
}

bool write(const doc::DocumentBase& d, const QString& path, QString* error) {
    QFile file(path);
    const QByteArray bytes = QByteArray::number(d.units().decimals);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()) {
        return true;
    }
    *error = file.errorString();
    return false;
}

doc::DocumentKind::Owned read(const doc::DocumentSource& src, assembly::PartCache& cache, QString* error) {
    QFile file(src.file);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return {};
    }
    Units units;
    units.decimals = file.readAll().toInt();
    auto result = precision(src.title, units, cache);
    result->setFilePath(src.originalPath);
    return result;
}

TEST(ElectricalDocuments, RegisteredTypeWorksThroughHostAndCrashRecovery) {
    auto& types = python::documentTypes();
    const doc::DocumentKind kind{testType, "Precision", "bltest", "test", "Precision files",
                                 precision, read, write, write, {}, {}};
    if (!types.find(testType)) {
        ASSERT_TRUE(types.add(kind));
    }
    EXPECT_FALSE(types.add(kind));
    auto duplicate = kind;
    duplicate.type.key = "other";
    duplicate.extension = "BLTEST";
    EXPECT_FALSE(types.add(duplicate));
    EXPECT_TRUE(types.patterns().contains("*.bltest"));

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString file = dir.filePath("job.BLTEST");
    python::HeadlessHost host;
    QString error;
    auto* made = host.create(testType, Units{UnitSystem::Millimetre, 4}, &error);
    ASSERT_TRUE(made);
    ASSERT_TRUE(host.save(*made, file, &error));
    host.close(*made);
    auto* opened = host.open(file, &error);
    ASSERT_TRUE(opened);
    EXPECT_EQ(opened->type(), testType);
    EXPECT_EQ(opened->units().decimals, 4);
    auto& edit = static_cast<doc::Document&>(*opened);
    ASSERT_TRUE(edit.transact("Change", [](doc::PartModel& m) {
        m.units.decimals = 6;
        return true;
    }));
    opened->undo();
    EXPECT_EQ(opened->units().decimals, 4);
    opened->redo();
    EXPECT_EQ(opened->units().decimals, 6);

    {
        doc::AutosaveSession session(dir.path(), types.suffixes());
        ASSERT_TRUE(types.autosave(session, *opened, &error));
        session.leaveForRecovery();
    }
    doc::AutosaveSession next(dir.path(), types.suffixes());
    auto copies = next.findRecoverable();
    ASSERT_EQ(copies.size(), 1u);
    const auto copy = copies.front().file;
    ASSERT_TRUE(QFile::rename(copy, copy + ".bak"));
    next.releaseRecoverable();
    copies = next.findRecoverable();
    ASSERT_EQ(copies.size(), 1u);
    auto restored = types.recover(copies.front(), host.cache(), &error);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->units().decimals, 6);
    EXPECT_EQ(restored->title(), opened->title());
    EXPECT_EQ(restored->filePath(), file);
    EXPECT_TRUE(restored->isModified());
    next.discard(copies.front());
    EXPECT_FALSE(QFile::exists(copy + ".bak"));
}

TEST(ElectricalDocuments, MixedRecoveryKeepsOriginalPathsAndFormats) {
    const auto& types = python::documentTypes();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    QString error;
    python::HeadlessHost host;
    {
        doc::AutosaveSession session(dir.path(), types.suffixes());
        for (const auto& type : {doc::DocumentType::Part, doc::DocumentType::Assembly, doc::DocumentType::Drawing}) {
            auto* d = host.create(type, Units{UnitSystem::Inch, 3}, &error);
            ASSERT_TRUE(d);
            const auto* kind = types.find(type);
            ASSERT_TRUE(kind);
            const auto path = dir.filePath(d->title() + kind->suffix());
            d->setFilePath(path);
            if (auto* part = qobject_cast<doc::Document*>(d)) {
                part->setPlainText(true);
            }
            ASSERT_TRUE(types.autosave(session, *d, &error)) << error.toStdString();
        }
        session.leaveForRecovery();
    }

    doc::AutosaveSession next(dir.path(), types.suffixes());
    const auto copies = next.findRecoverable();
    ASSERT_EQ(copies.size(), 3u);
    for (const auto& copy : copies) {
        auto d = types.recover(copy, host.cache(), &error);
        ASSERT_TRUE(d) << error.toStdString();
        ASSERT_TRUE(types.forFile(copy.originalPath));
        EXPECT_EQ(d->type(), types.forFile(copy.originalPath)->type);
        EXPECT_EQ(d->filePath(), copy.originalPath);
        EXPECT_EQ(d->units().system, UnitSystem::Inch);
        EXPECT_TRUE(d->isModified());
        if (const auto* part = qobject_cast<doc::Document*>(d.get())) {
            EXPECT_TRUE(part->plainText());
        }
        next.discard(copy);
    }
    EXPECT_TRUE(next.findRecoverable().empty());
}

TEST(ElectricalDocuments, UnknownFileGivesOneExplanation) {
    python::HeadlessHost host;
    QString error;
    EXPECT_FALSE(host.open("other.unknown", &error));
    EXPECT_EQ(error, "BrokenLiquid cannot open other.unknown.");
    EXPECT_TRUE(host.documents().empty());
}

} // namespace
} // namespace bl
