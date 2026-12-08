// Explorer's thumbnails (src/shell): the ZIP reading and unpacking they do without Qt or zlib, and
// the handler itself, loaded the way Explorer loads it.

#include "doc/Archive.h"
#include "shell/ZipEntry.h"

#include <QBuffer>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>
#include <QtCore/private/qzipwriter_p.h>

#include <gtest/gtest.h>

#include <cstring>
#include <optional>
#include <random>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>

#include <shlwapi.h>
#include <thumbcache.h>
#endif

using namespace bl;

namespace {

std::vector<std::uint8_t> bytesOf(const QByteArray& data) { return {data.begin(), data.end()}; }

std::optional<std::vector<std::uint8_t>> entryOf(const QByteArray& zip, std::string_view name, std::size_t limit = 1u << 20) {
    return shell::readZipEntry(
        static_cast<std::uint64_t>(zip.size()),
        [&](std::uint64_t offset, void* into, std::size_t size) {
            if (offset > static_cast<std::uint64_t>(zip.size()) || size > static_cast<std::uint64_t>(zip.size()) - offset) {
                return false;
            }
            std::memcpy(into, zip.constData() + offset, size);
            return true;
        },
        name, limit);
}

QByteArray zipOf(const doc::ArchiveEntries& entries, QZipWriter::CompressionPolicy policy) {
    QByteArray zip;
    QBuffer buffer(&zip);
    buffer.open(QIODevice::WriteOnly);
    QZipWriter writer(&buffer);
    writer.setCompressionPolicy(policy);
    for (const auto& [name, data] : entries) {
        writer.addFile(name, data);
    }
    writer.close();
    return zip;
}

// A 256 × 256 picture, see-through but for a red square in the middle and a green one at the top right.
QByteArray picture() {
    QImage image(256, 256, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    for (int y = 64; y < 192; ++y) {
        for (int x = 64; x < 192; ++x) {
            image.setPixel(x, y, qRgba(255, 0, 0, 255));
        }
    }
    for (int y = 0; y < 32; ++y) {
        for (int x = 224; x < 256; ++x) {
            image.setPixel(x, y, qRgba(0, 255, 0, 255));
        }
    }
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return png;
}

// What a native file has: some JSON, some geometry, the picture.
doc::ArchiveEntries nativeEntries() {
    QByteArray geometry;
    std::mt19937 random(7);
    for (int i = 0; i < 20000; ++i) {
        geometry += QByteArray::number(static_cast<int>(random() % 1000)) + ' ';
    }
    return {{QStringLiteral("manifest.json"), QByteArrayLiteral("{\"format\": 1}")},
            {QStringLiteral("geometry/body-1.brep"), geometry},
            {QString::fromLatin1(doc::kThumbnailEntry), picture()},
            {QStringLiteral("features.json"), QByteArray(5000, 'x')}};
}

} // namespace

TEST(ShellThumbnails, InflatesWhatZlibDeflates) {
    std::mt19937 random(3);
    std::vector<QByteArray> inputs = {QByteArrayLiteral("a"), QByteArray(100000, 'z'), picture()};
    QByteArray text;
    for (int i = 0; i < 3000; ++i) {
        text += "line " + QByteArray::number(i % 37) + " of some text that repeats, more or less\n";
    }
    inputs.push_back(text);
    QByteArray noise(70000, '\0'); // nothing to gain: stored blocks
    for (char& c : noise) {
        c = static_cast<char>(random());
    }
    inputs.push_back(noise);
    for (const QByteArray& input : inputs) {
        for (const int level : {0, 1, 6, 9}) {
            // qCompress: the size (4 bytes), then a zlib stream: a 2-byte header, deflate data, a 4-byte sum.
            const QByteArray packed = qCompress(input, level);
            ASSERT_GT(packed.size(), 10);
            std::vector<std::uint8_t> out;
            ASSERT_TRUE(shell::inflate(reinterpret_cast<const std::uint8_t*>(packed.constData()) + 6,
                                       static_cast<std::size_t>(packed.size() - 10), out, static_cast<std::size_t>(input.size())))
                << "level " << level << ", " << input.size() << " bytes";
            EXPECT_EQ(out, bytesOf(input)) << "level " << level;
            // More than the limit is refused.
            out.clear();
            EXPECT_FALSE(shell::inflate(reinterpret_cast<const std::uint8_t*>(packed.constData()) + 6,
                                        static_cast<std::size_t>(packed.size() - 10), out, static_cast<std::size_t>(input.size() - 1)));
        }
    }
}

TEST(ShellThumbnails, FindsTheEntryStoredOrDeflated) {
    const doc::ArchiveEntries entries = nativeEntries();
    for (const auto policy : {QZipWriter::AlwaysCompress, QZipWriter::NeverCompress, QZipWriter::AutoCompress}) {
        const QByteArray zip = zipOf(entries, policy);
        for (const auto& [name, data] : entries) {
            const auto found = entryOf(zip, name.toStdString());
            ASSERT_TRUE(found) << name.toStdString();
            EXPECT_EQ(*found, bytesOf(data)) << name.toStdString();
        }
        EXPECT_FALSE(entryOf(zip, "thumb.jpg"));
        EXPECT_FALSE(entryOf(zip, "thumb.pn"));
        EXPECT_FALSE(entryOf(zip, "thumb.png", static_cast<std::size_t>(entries[2].second.size() - 1))); // over the limit
    }
    EXPECT_FALSE(entryOf(QByteArray(), "thumb.png"));
    EXPECT_FALSE(entryOf(QByteArray(21, 'P'), "thumb.png"));
    EXPECT_FALSE(entryOf(QByteArray(100000, '\0'), "thumb.png"));
}

// Every damage of an archive ends in nothing found or the true picture, never a crash: this code
// runs inside Explorer. BL_FUZZ_ROUNDS and BL_FUZZ_SEED run a longer or different search locally.
TEST(ShellThumbnails, DamagedArchivesFindNothingWrong) {
    const doc::ArchiveEntries entries = nativeEntries();
    const std::vector<std::uint8_t> truth = bytesOf(entries[2].second);
    const QByteArray roundsEnv = qgetenv("BL_FUZZ_ROUNDS");
    const QByteArray seedEnv = qgetenv("BL_FUZZ_SEED");
    const int rounds = roundsEnv.isEmpty() ? 1500 : roundsEnv.toInt();
    std::mt19937 random(seedEnv.isEmpty() ? 11u : seedEnv.toUInt());
    for (const auto policy : {QZipWriter::AlwaysCompress, QZipWriter::NeverCompress}) {
        const QByteArray zip = zipOf(entries, policy);
        for (int round = 0; round < rounds; ++round) {
            QByteArray damaged = zip;
            if (round % 10 == 0) {
                damaged.truncate(static_cast<qsizetype>(random() % static_cast<unsigned>(zip.size())));
            } else {
                for (int n = 1 + static_cast<int>(random() % 8); n > 0; --n) {
                    damaged[static_cast<qsizetype>(random() % static_cast<unsigned>(damaged.size()))] = static_cast<char>(random());
                }
            }
            if (const auto found = entryOf(damaged, "thumb.png")) {
                EXPECT_EQ(*found, truth);
            }
        }
    }
    // And deflate data of nothing but noise.
    for (int round = 0; round < 2 * rounds; ++round) {
        std::vector<std::uint8_t> noise(1 + random() % 2000);
        for (auto& byte : noise) {
            byte = static_cast<std::uint8_t>(random());
        }
        std::vector<std::uint8_t> out;
        shell::inflate(noise.data(), noise.size(), out, 1u << 20);
        EXPECT_LE(out.size(), 1u << 20);
    }
}

TEST(ShellThumbnails, Crc32) {
    const char* text = "123456789";
    EXPECT_EQ(shell::crc32(reinterpret_cast<const std::uint8_t*>(text), 9), 0xcbf43926u);
    EXPECT_EQ(shell::crc32(nullptr, 0), 0u);
}

#ifdef _WIN32

namespace {

// The thumbnail DLL beside this program, loaded and asked for its object as COM does.
class Handler {
public:
    Handler() {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const QString dll = QFileInfo(QString::fromWCharArray(exe)).dir().filePath(QStringLiteral("BrokenLiquidThumbnails.dll"));
        m_library = LoadLibraryExW(reinterpret_cast<const wchar_t*>(dll.utf16()), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (m_library) {
            m_getClassObject = reinterpret_cast<decltype(m_getClassObject)>(GetProcAddress(m_library, "DllGetClassObject"));
            m_canUnloadNow = reinterpret_cast<decltype(m_canUnloadNow)>(GetProcAddress(m_library, "DllCanUnloadNow"));
        }
    }
    ~Handler() {
        if (m_library) {
            FreeLibrary(m_library);
        }
    }
    Handler(const Handler&) = delete;
    Handler& operator=(const Handler&) = delete;

    bool loaded() const { return m_getClassObject && m_canUnloadNow; }
    bool canUnload() const { return m_canUnloadNow() == S_OK; }

    // A new provider; null if there is none.
    IThumbnailProvider* create(REFCLSID id = kId) const {
        IClassFactory* factory = nullptr;
        if (FAILED(m_getClassObject(id, IID_IClassFactory, reinterpret_cast<void**>(&factory)))) {
            return nullptr;
        }
        IThumbnailProvider* provider = nullptr;
        factory->CreateInstance(nullptr, IID_IThumbnailProvider, reinterpret_cast<void**>(&provider));
        factory->Release();
        return provider;
    }

    static constexpr CLSID kId = {0x2b3d2684, 0x8275, 0x4d90, {0xbb, 0x6d, 0x3b, 0x47, 0x99, 0x34, 0xce, 0x60}};

private:
    HMODULE m_library = nullptr;
    HRESULT(__stdcall* m_getClassObject)(REFCLSID, REFIID, void**) = nullptr;
    HRESULT(__stdcall* m_canUnloadNow)() = nullptr;
};

struct Thumbnail {
    HRESULT result = E_FAIL;
    int width = 0;
    int height = 0;
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    std::vector<std::uint8_t> pixels; // BGRA, top row first
};

// What Explorer gets for the file at `path`, asked for at most `size` pixels.
Thumbnail thumbnailOf(const Handler& handler, const QString& path, UINT size) {
    Thumbnail made;
    IThumbnailProvider* provider = handler.create();
    if (!provider) {
        return made;
    }
    IInitializeWithStream* init = nullptr;
    IStream* stream = nullptr;
    if (SUCCEEDED(provider->QueryInterface(IID_PPV_ARGS(&init))) &&
        SUCCEEDED(SHCreateStreamOnFileEx(reinterpret_cast<const wchar_t*>(path.utf16()), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE,
                                         nullptr, &stream)) &&
        SUCCEEDED(init->Initialize(stream, STGM_READ))) {
        EXPECT_EQ(init->Initialize(stream, STGM_READ), HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED));
        HBITMAP bitmap = nullptr;
        made.result = provider->GetThumbnail(size, &bitmap, &made.alpha);
        if (SUCCEEDED(made.result)) {
            DIBSECTION dib{};
            if (GetObjectW(bitmap, sizeof dib, &dib) == sizeof dib) {
                made.width = dib.dsBm.bmWidth;
                made.height = dib.dsBm.bmHeight;
                EXPECT_EQ(dib.dsBm.bmBitsPixel, 32);
                const auto* bits = static_cast<const std::uint8_t*>(dib.dsBm.bmBits);
                made.pixels.assign(bits, bits + static_cast<std::size_t>(4 * made.width * made.height));
            }
            DeleteObject(bitmap);
        }
    }
    if (stream) {
        stream->Release();
    }
    if (init) {
        init->Release();
    }
    provider->Release();
    return made;
}

const std::uint8_t* pixel(const Thumbnail& t, int x, int y) { return t.pixels.data() + static_cast<std::size_t>(4 * (y * t.width + x)); }

} // namespace

TEST(ShellThumbnails, ExplorerGetsThePictureOfTheFile) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        Handler handler;
        ASSERT_TRUE(handler.loaded()) << "BrokenLiquidThumbnails.dll is not beside the tests";
        EXPECT_EQ(handler.create(CLSID_NULL), nullptr);

        QTemporaryDir dir;
        ASSERT_TRUE(dir.isValid());
        const QString part = dir.filePath(QStringLiteral("Bracket é中.blpart"));
        ASSERT_TRUE(doc::writeArchive(part, nativeEntries()));

        for (const UINT size : {256u, 96u, 32u}) {
            const Thumbnail t = thumbnailOf(handler, part, size);
            ASSERT_EQ(t.result, S_OK) << size;
            EXPECT_EQ(t.width, static_cast<int>(size));
            EXPECT_EQ(t.height, static_cast<int>(size));
            EXPECT_EQ(t.alpha, WTSAT_ARGB);
            ASSERT_EQ(t.pixels.size(), static_cast<std::size_t>(4 * size * size));
            EXPECT_EQ(pixel(t, 0, 0)[3], 0); // see-through around it
            const std::uint8_t* middle = pixel(t, t.width / 2, t.height / 2);
            EXPECT_EQ(middle[0], 0); // blue
            EXPECT_EQ(middle[1], 0); // green
            EXPECT_EQ(middle[2], 255); // red
            EXPECT_EQ(middle[3], 255);
            if (size == 256) { // top row first
                EXPECT_EQ(pixel(t, 250, 5)[1], 255);
                EXPECT_EQ(pixel(t, 250, 250)[3], 0);
            }
        }

        // A file without a picture (one saved by an early version) and one that is no archive.
        const QString old = dir.filePath(QStringLiteral("old.blpart"));
        ASSERT_TRUE(doc::writeArchive(old, {{QStringLiteral("manifest.json"), QByteArrayLiteral("{}")}}));
        EXPECT_TRUE(FAILED(thumbnailOf(handler, old, 96).result));
        const QString junk = dir.filePath(QStringLiteral("junk.blpart"));
        QFile file(junk);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(QByteArray(3000, 'j'));
        file.close();
        EXPECT_TRUE(FAILED(thumbnailOf(handler, junk, 96).result));
        // And one whose picture is far larger than any BrokenLiquid makes.
        QImage wide(4097, 1, QImage::Format_ARGB32);
        wide.fill(Qt::red);
        QByteArray widePng;
        QBuffer buffer(&widePng);
        buffer.open(QIODevice::WriteOnly);
        wide.save(&buffer, "PNG");
        const QString strange = dir.filePath(QStringLiteral("strange.blpart"));
        ASSERT_TRUE(doc::writeArchive(strange, {{QString::fromLatin1(doc::kThumbnailEntry), widePng}}));
        EXPECT_TRUE(FAILED(thumbnailOf(handler, strange, 96).result));

        EXPECT_TRUE(handler.canUnload()); // nothing of it is left in use
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
}

#endif
