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

#include <QDir>
#include <QFile>
#include <QLocale>
#include <QObject>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <QSet>
#include <memory>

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
#endif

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

std::vector<Handler> slicers() {
#ifdef Q_OS_WIN
    // The shell combines registered handlers and the user's Open With list.
    auto apartment = std::make_shared<Apartment>();
    std::vector<Handler> result;
    ComPtr<IEnumAssocHandlers> list;
    if (SUCCEEDED(SHAssocEnumHandlers(L".3mf", ASSOC_FILTER_NONE, &list))) {
        ComPtr<IAssocHandler> handler;
        ULONG count = 0;
        while (list->Next(1, handler.ReleaseAndGetAddressOf(), &count) == S_OK && count) {
            const auto name = label(handler.Get());
            if (name.isEmpty()) continue;
            result.push_back({name, [apartment, handler](const QString& file) {
                ComPtr<IShellItem> item;
                ComPtr<IDataObject> data;
                const auto path = QDir::toNativeSeparators(file).toStdWString();
                return SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
                       SUCCEEDED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))) &&
                       SUCCEEDED(handler->Invoke(data.Get()));
            }});
        }
    }
    result.insert(result.begin(), Handler{{}, [](const QString& path) {
        const auto file = QDir::toNativeSeparators(path).toStdWString();
        return INT_PTR(ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    }});
#else
    auto result = desktopHandlers(QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation));
    result.insert(result.begin(), Handler{{}, [](const QString& path) {
        return QProcess::startDetached("xdg-open", {path});
    }});
#endif
    return result;
}

QString lastSlicer() {
    return QSettings(settings(), QSettings::IniFormat).value("handler").toString();
}

QString sendToSlicer(const doc::PartModel* part, const assembly::AssemblyModel* model, const Handler& handler) {
    QTemporaryDir folder;
    if (!folder.isValid()) return folder.errorString();
    const auto name = folder.filePath(QStringLiteral("model.3mf"));
    const auto path = name.toStdWString();
    kernel::ExportResult result;
    if (part) {
        result = kernel::exportBodies(doc::exportBodiesOf(*part, true), path, kernel::ExportFormat::ThreeMf);
    } else if (model) {
        const auto data = assembly::exportOf(*model, true);
        result = kernel::exportAssembly("Assembly", data.parts, data.instances, path, kernel::ExportFormat::ThreeMf);
    } else {
        return QObject::tr("Open a part or an assembly first.");
    }
    if (!result.ok) return QString::fromStdString(result.error);
    if (!handler.open(name)) {
        return QObject::tr("Cannot open the 3MF file. Choose another handler or the system default.");
    }
    folder.setAutoRemove(false);
    QSettings(settings(), QSettings::IniFormat).setValue("handler", handler.name);
    return {};
}

} // namespace bl::exchange
