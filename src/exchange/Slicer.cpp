#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <wrl/client.h>
#endif

#include "exchange/Slicer.h"

#include "assembly/AssemblyExchange.h"
#include "core/Paths.h"
#include "doc/PartExchange.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QLocale>
#include <QObject>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <QSet>
#include <algorithm>
#include <memory>
#include <thread>

namespace bl::exchange {
namespace {

QString settings() {
    return QString::fromStdWString((paths::configDir() / "printing.ini").wstring());
}

#ifdef Q_OS_WIN
using Microsoft::WRL::ComPtr;

struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() {
        if (SUCCEEDED(result)) CoUninitialize();
    }
};

QString label(IAssocHandler* handler) {
    PWSTR value = nullptr;
    if (FAILED(handler->GetUIName(&value))) return {};
    const auto name = QString::fromWCharArray(value);
    CoTaskMemFree(value);
    return name;
}

QString program(IAssocHandler* handler) {
    PWSTR value = nullptr;
    if (FAILED(handler->GetName(&value))) return {};
    const auto path = QString::fromWCharArray(value);
    CoTaskMemFree(value);
    return path;
}
#endif

bool saysSlicer(const QString& text) { return text.contains(QLatin1String("slic"), Qt::CaseInsensitive); }

} // namespace

std::vector<Handler> desktopHandlers(const QStringList& folders) {
    std::vector<Handler> result;
    QSet<QString> seen;
    const auto locale = QLocale::system().name();
    for (const auto& folder : folders) {
        QDir dir(folder);
        for (const auto& file : dir.entryList({"*.desktop"}, QDir::Files)) {
            if (seen.contains(file)) continue;
            seen.insert(file);
            QFile input(dir.absoluteFilePath(file));
            if (!input.open(QIODevice::ReadOnly)) continue;
            QMap<QString, QString> values;
            bool active = false;
            while (!input.atEnd()) {
                const auto line = QString::fromUtf8(input.readLine()).trimmed();
                if (line.startsWith('[')) active = line == "[Desktop Entry]";
                if (!active || line.startsWith('#')) continue;
                const auto i = line.indexOf('=');
                if (i > 0) values[line.left(i)] = line.mid(i + 1);
            }
            const auto types = values["MimeType"].split(';');
            if (values["Type"] != "Application" || values["Hidden"] == "true" ||
                (!types.contains("model/3mf") && !types.contains("application/vnd.ms-package.3dmanufacturing-3dmodel+xml"))) {
                continue;
            }
            const auto name = values.value("Name[" + locale + "]",
                values.value("Name[" + locale.section('_', 0, 0) + "]", values["Name"]));
            if (!name.isEmpty()) {
                result.push_back({name, [path = input.fileName()](const QString& file) {
                    return QProcess::startDetached("gio", {"launch", path, file});
                }});
            }
        }
    }
    return result;
}

#ifdef Q_OS_WIN
namespace {

// Every hand-off works in an apartment of its own, so it can run on any thread.
template <class F>
void eachHandler(F&& f) {
    ComPtr<IEnumAssocHandlers> list;
    if (FAILED(SHAssocEnumHandlers(L".3mf", ASSOC_FILTER_NONE, &list))) return;
    ComPtr<IAssocHandler> handler;
    ULONG count = 0;
    while (list->Next(1, handler.ReleaseAndGetAddressOf(), &count) == S_OK && count) {
        const auto name = label(handler.Get());
        if (!name.isEmpty() && f(name, handler.Get())) return;
    }
}

bool openWith(const QString& name, const QString& file) {
    Apartment apartment;
    bool opened = false;
    eachHandler([&](const QString& candidate, IAssocHandler* handler) {
        if (candidate != name) return false;
        ComPtr<IShellItem> item;
        ComPtr<IDataObject> data;
        const auto path = QDir::toNativeSeparators(file).toStdWString();
        opened = SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
                 SUCCEEDED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))) &&
                 SUCCEEDED(handler->Invoke(data.Get()));
        return true;
    });
    return opened;
}

bool openWithDefault(const QString& file) {
    Apartment apartment;
    const auto path = QDir::toNativeSeparators(file).toStdWString();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_NOASYNC; // the thread may end as soon as this returns
    info.lpVerb = L"open";
    info.lpFile = path.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) != FALSE;
}

} // namespace
#endif

std::vector<Handler> slicers() {
    std::vector<Handler> result;
#ifdef Q_OS_WIN
    // The shell combines registered handlers and the user's Open With list.
    Apartment apartment;
    eachHandler([&](const QString& name, IAssocHandler* handler) {
        result.push_back({name, [name](const QString& file) { return openWith(name, file); }, saysSlicer(name) || saysSlicer(program(handler))});
        return false;
    });
    std::ranges::stable_partition(result, &Handler::slicer);
    result.insert(result.begin(), Handler{{}, openWithDefault});
#elif defined(Q_OS_MACOS)
    // Finder does not say which programs open a file type without its own API: those whose name says so.
    for (const QString& folder : {QStringLiteral("/Applications"), QDir::home().filePath(QStringLiteral("Applications"))}) {
        for (const QString& program : QDir(folder).entryList({QStringLiteral("*.app")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            if (const QString name = program.chopped(4); saysSlicer(name)) {
                result.push_back({name, [path = QDir(folder).filePath(program)](const QString& file) {
                    return QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-a"), path, file});
                }, true});
            }
        }
    }
    result.insert(result.begin(), Handler{{}, [](const QString& path) {
        return QProcess::startDetached(QStringLiteral("/usr/bin/open"), {path});
    }});
#else
    result = desktopHandlers(QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation));
    for (Handler& h : result) h.slicer = saysSlicer(h.name);
    std::ranges::stable_partition(result, &Handler::slicer);
    result.insert(result.begin(), Handler{{}, [](const QString& path) {
        return QProcess::startDetached("xdg-open", {path});
    }});
#endif
    return result;
}

QString lastSlicer() {
    return QSettings(settings(), QSettings::IniFormat).value("handler").toString();
}

namespace {

QString cannotOpen() {
    return QObject::tr("Cannot open the 3MF file. Choose another handler or the system default.");
}

// Writes the visible bodies to model.3mf in a new temporary folder, which the caller removes when
// the hand-off fails. Returns why it could not.
QString writeModel(const doc::PartModel* part, const assembly::AssemblyModel* model, QString& file) {
    if (!part && !model) return QObject::tr("Open a part or an assembly first.");
    QTemporaryDir folder;
    if (!folder.isValid()) return folder.errorString();
    const auto name = folder.filePath(QStringLiteral("model.3mf"));
    const auto path = name.toStdWString();
    kernel::ExportResult result;
    if (part) {
        result = kernel::exportBodies(doc::exportBodiesOf(*part, true), path, kernel::ExportFormat::ThreeMf);
    } else {
        const auto data = assembly::exportOf(*model, true);
        result = kernel::exportAssembly("Assembly", data.parts, data.instances, path, kernel::ExportFormat::ThreeMf);
    }
    if (!result.ok) return QString::fromStdString(result.error);
    folder.setAutoRemove(false);
    file = name;
    return {};
}

// Hands the file over; remembers the handler when it opened, removes the file when not.
bool handOver(const Handler& handler, const QString& file) {
    if (handler.open && handler.open(file)) {
        QSettings(settings(), QSettings::IniFormat).setValue("handler", handler.name);
        return true;
    }
    QDir(QFileInfo(file).absolutePath()).removeRecursively();
    return false;
}

} // namespace

QString sendToSlicer(const doc::PartModel* part, const assembly::AssemblyModel* model, const Handler& handler) {
    QString file;
    if (auto why = writeModel(part, model, file); !why.isEmpty()) return why;
    return handOver(handler, file) ? QString() : cannotOpen();
}

QString sendToSlicerInBackground(const doc::PartModel* part, const assembly::AssemblyModel* model,
                                 const Handler& handler, std::function<void(const QString&)> failed) {
    QString file;
    if (auto why = writeModel(part, model, file); !why.isEmpty()) return why;
    std::thread([handler, file, failed = std::move(failed)] {
        if (handOver(handler, file) || !failed) return;
        if (auto* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, [failed] { failed(cannotOpen()); }, Qt::QueuedConnection);
        }
    }).detach();
    return {};
}

} // namespace bl::exchange
