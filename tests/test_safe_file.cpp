// Saving: whatever goes wrong, the old file or the new one is there, complete (doc/Archive.h, core/SafeFile.h).

#include "core/SafeFile.h"
#include "doc/Archive.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <fstream>

using namespace bl;

namespace {

QByteArray contentOf(const QString& path) {
    const auto entries = doc::readArchive(path);
    return entries && entries->contains(QStringLiteral("a")) ? entries->at(QStringLiteral("a")) : QByteArray("not readable");
}

QStringList filesIn(const QTemporaryDir& dir) { return QDir(dir.path()).entryList(QDir::Files, QDir::Name); }

} // namespace

TEST(SafeFile, KeepsTheLastVersion) {
    QTemporaryDir dir;
    const QString path = dir.filePath(QString::fromUtf8("Wałek Ø12 軸.blpart"));
    for (const char* text : {"one", "two", "three"}) {
        QString error;
        ASSERT_TRUE(doc::writeArchive(path, {{QStringLiteral("a"), text}}, &error)) << error.toStdString();
        EXPECT_EQ(contentOf(path), text);
    }
    EXPECT_EQ(contentOf(path + QStringLiteral(".bak")), "two");
    EXPECT_EQ(filesIn(dir).size(), 2); // nothing else is left
}

TEST(SafeFile, AFileInUseStaysAsItWas) {
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("a.blpart"));
    ASSERT_TRUE(doc::writeArchive(path, {{QStringLiteral("a"), "old"}}));
    {
        std::ifstream reader(path.toStdWString(), std::ios::binary); // does not let it be moved or deleted
        ASSERT_TRUE(reader.good());
        QString error;
        EXPECT_FALSE(doc::writeArchive(path, {{QStringLiteral("a"), "new"}}, &error));
        EXPECT_TRUE(error.contains(QStringLiteral("a.blpart"))) << error.toStdString();
        EXPECT_EQ(contentOf(path), "old");
        EXPECT_EQ(filesIn(dir), QStringList{QStringLiteral("a.blpart")});
    }
    EXPECT_TRUE(doc::writeArchive(path, {{QStringLiteral("a"), "new"}}));
    EXPECT_EQ(contentOf(path), "new");
}

TEST(SafeFile, AReadOnlyFileIsNotReplaced) {
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("a.blpart"));
    ASSERT_TRUE(doc::writeArchive(path, {{QStringLiteral("a"), "old"}}));
    ASSERT_TRUE(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ReadUser));
    QString error;
    EXPECT_FALSE(doc::writeArchive(path, {{QStringLiteral("a"), "new"}}, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("read-only"))) << error.toStdString();
    EXPECT_EQ(contentOf(path), "old");
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadUser | QFileDevice::WriteUser);
}

TEST(SafeFile, AFolderThatIsNotThereIsAnError) {
    QTemporaryDir dir;
    QString error;
    EXPECT_FALSE(doc::writeArchive(dir.filePath(QStringLiteral("none/a.blpart")), {{QStringLiteral("a"), "new"}}, &error));
    EXPECT_FALSE(error.isEmpty());
}

TEST(SafeFile, ReplaceNeedsTheNewFile) {
    QTemporaryDir dir;
    const std::filesystem::path folder = dir.path().toStdWString();
    std::ofstream(folder / "file") << "old";
    std::string error;
    EXPECT_FALSE(safefile::replaceFile(folder / "none", folder / "file", folder / "backup", error));
    EXPECT_FALSE(error.empty());
    std::ifstream in(folder / "file");
    std::string text;
    in >> text;
    EXPECT_EQ(text, "old");
}
