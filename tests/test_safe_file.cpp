// Saving: whatever goes wrong, the old file or the new one is there, complete (doc/Archive.h, core/SafeFile.h).

#include "core/CheckSum.h"
#include "core/SafeFile.h"
#include "doc/Archive.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <stdexcept>
#include <string>

#ifndef _WIN32
#include <unistd.h>
#endif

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
#ifndef _WIN32
    GTEST_SKIP() << "Windows only: elsewhere a file that is open can be replaced, and its reader keeps the old one";
#endif
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("a.blpart"));
    ASSERT_TRUE(doc::writeArchive(path, {{QStringLiteral("a"), "old"}}));
    {
        std::ifstream reader(std::filesystem::path(path.toStdWString()), std::ios::binary); // does not let it be moved or deleted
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

// A virus scanner or Explorer making a thumbnail opens the file for a moment: saving waits for it.
TEST(SafeFile, AFileInUseForAMomentIsReplaced) {
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("a.blpart"));
    ASSERT_TRUE(doc::writeArchive(path, {{QStringLiteral("a"), "old"}}));
    auto reader = std::make_unique<std::ifstream>(std::filesystem::path(path.toStdWString()), std::ios::binary);
    ASSERT_TRUE(reader->good());
    std::thread closer([&reader] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        reader.reset();
    });
    QString error;
    EXPECT_TRUE(doc::writeArchive(path, {{QStringLiteral("a"), "new"}}, &error)) << error.toStdString();
    closer.join();
    EXPECT_EQ(contentOf(path), "new");
}

TEST(SafeFile, AReadOnlyFileIsNotReplaced) {
#ifndef _WIN32
    if (geteuid() == 0) {
        GTEST_SKIP() << "root may write any file";
    }
#endif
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

TEST(SafeFile, WritesBesideAndReplacesOnlyWhenItWorked) {
    QTemporaryDir dir;
    const std::filesystem::path folder = dir.path().toStdWString();
    const std::filesystem::path file = folder / L"W\u00f3z \u8ef8.obj";
    const auto textOf = [](const std::filesystem::path& path) {
        std::ifstream in(path);
        std::string text;
        std::getline(in, text);
        return text;
    };
    const auto names = [&dir] { return QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden); };
    const auto writes = [&file](const std::string& text, bool works) {
        return [&file, text, works](const std::filesystem::path& to) {
            EXPECT_EQ(to.filename(), file.filename());
            std::ofstream(to) << text;
            std::ofstream(std::filesystem::path(to).replace_extension(".mtl")) << text + " too";
            return works;
        };
    };
    std::string error;
    EXPECT_TRUE(safefile::writeBeside(file, writes("first", true), error)) << error;
    EXPECT_EQ(textOf(file), "first");
    EXPECT_EQ(textOf(std::filesystem::path(file).replace_extension(".mtl")), "first too");
    EXPECT_EQ(names().size(), 2);

    EXPECT_FALSE(safefile::writeBeside(file, writes("broken", false), error));
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(textOf(file), "first");
    EXPECT_THROW(safefile::writeBeside(file, [](const std::filesystem::path&) -> bool { throw std::runtime_error("no"); }, error),
                 std::runtime_error);
    EXPECT_EQ(names().size(), 2);

    // A folder of that name is there already: it is not ours.
    std::filesystem::path other = file;
    other += ".saving";
    std::filesystem::create_directory(other);
    std::ofstream(other / "kept") << "kept";
    EXPECT_TRUE(safefile::writeBeside(file, writes("second", true), error)) << error;
    EXPECT_EQ(textOf(file), "second");
    EXPECT_EQ(textOf(other / "kept"), "kept");
    EXPECT_EQ(names().size(), 3);

    EXPECT_FALSE(safefile::writeBeside(folder / "none" / "file", writes("x", true), error));
    EXPECT_FALSE(error.empty());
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

TEST(CheckSum, IsThatOfZipArchives) {
    EXPECT_EQ(crc32("", 0), 0u);
    EXPECT_EQ(crc32("123456789", 9), 0xCBF43926u);
    EXPECT_EQ(crc32("The quick brown fox jumps over the lazy dog", 43), 0x414FA339u);
}

// A changed bit is told from what was written; the picture, only a copy, is left out instead.
TEST(SafeFile, ADamagedArchiveIsNotRead) {
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("a.blpart"));
    const QByteArray text("what the part is"), picture("a picture of it");
    const auto damage = [&](const QByteArray& where) {
        ASSERT_TRUE(doc::writeArchive(path, {{QStringLiteral("a"), text}, {QString::fromLatin1(doc::kThumbnailEntry), picture}}));
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::ReadWrite));
        const qsizetype at = file.readAll().indexOf(where); // short entries are stored as they are
        ASSERT_GT(at, 0);
        ASSERT_TRUE(file.seek(at) && file.putChar('W'));
    };
    damage(text);
    QString why;
    EXPECT_FALSE(doc::readArchive(path, &why).has_value());
    EXPECT_TRUE(why.contains(QStringLiteral("a.blpart")) && why.contains(QStringLiteral("damaged"))) << why.toStdString();
    EXPECT_TRUE(doc::readArchiveEntry(path, QStringLiteral("a")).isEmpty());
    EXPECT_EQ(doc::readArchiveEntry(path, QString::fromLatin1(doc::kThumbnailEntry)), picture);

    damage(picture);
    why.clear();
    const auto entries = doc::readArchive(path, &why);
    ASSERT_TRUE(entries.has_value()) << why.toStdString();
    EXPECT_EQ(entries->at(QStringLiteral("a")), text);
    EXPECT_FALSE(entries->contains(QString::fromLatin1(doc::kThumbnailEntry)));
}
