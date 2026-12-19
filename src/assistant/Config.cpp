#ifdef _WIN32
#include <windows.h>
#include <wincred.h>
#endif

#include "assistant/Connection.h"

#include "core/Paths.h"
#include "core/Settings.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSaveFile>

namespace bl::assistant {
namespace {

QString identifier(const QUrl& url) {
    const auto digest = QCryptographicHash::hash(url.toEncoded(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("BrokenLiquid-") + QString::fromLatin1(digest);
}

#ifndef Q_OS_WIN
QString secretPath(const QUrl& url) {
    return QDir(QString::fromStdWString(paths::configDir().wstring())).filePath(identifier(url));
}
#endif

} // namespace

Config Config::read(const Settings& settings) {
    Config c;
    c.base = QUrl(QString::fromStdString(settings.get<std::string>("assistant.base", "")));
    c.model = QString::fromStdString(settings.get<std::string>("assistant.model", ""));
    c.limit = std::clamp(settings.get("assistant.limit", 25), 1, 200);
    c.timeout = std::clamp(settings.get("assistant.timeout", 60), 1, 3600);
    c.pictures = settings.get("assistant.pictures", false);
    return c;
}

void Config::write(Settings& settings) const {
    settings.set("assistant.base", base.toString().toStdString());
    settings.set("assistant.model", model.toStdString());
    settings.set("assistant.limit", limit);
    settings.set("assistant.timeout", timeout);
    settings.set("assistant.pictures", pictures);
}

QString Config::problem(bool needModel) const {
    if (!base.isValid() || base.host().isEmpty() || !base.userInfo().isEmpty() ||
        base.hasQuery() || base.hasFragment() || (base.scheme() != "http" && base.scheme() != "https")) {
        return QObject::tr("Enter an HTTP or HTTPS base address without credentials or a query in Options.");
    }
    if (needModel && model.trimmed().isEmpty()) return QObject::tr("Enter a model name in Options.");
    return {};
}

bool Config::local() const {
    const auto host = base.host().toLower();
    return host == "localhost" || host == "127.0.0.1" || host == "::1";
}

int Config::consent(const Settings& settings) const {
    if (local()) return 1;
    return settings.get("assistant.consent." + identifier(base).toStdString(), 0);
}

void Config::remember(Settings& settings, int answer) const {
    settings.set("assistant.consent." + identifier(base).toStdString(), answer);
}

QByteArray keyFor(const QUrl& address) {
#ifdef Q_OS_WIN
    PCREDENTIALW entry = nullptr;
    if (!CredReadW(identifier(address).toStdWString().c_str(), CRED_TYPE_GENERIC, 0, &entry)) return {};
    const QByteArray value(reinterpret_cast<const char*>(entry->CredentialBlob), entry->CredentialBlobSize);
    CredFree(entry);
    return value;
#else
    QFile file(secretPath(address));
    if (!file.open(QIODevice::ReadOnly) ||
        (file.permissions() & (QFile::ReadGroup | QFile::ReadOther))) return {};
    return file.readAll();
#endif
}

bool saveKey(const QUrl& address, const QByteArray& key) {
#ifdef Q_OS_WIN
    auto target = identifier(address).toStdWString();
    if (key.isEmpty()) {
        return CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
    }
    CREDENTIALW entry{};
    entry.Type = CRED_TYPE_GENERIC;
    entry.TargetName = target.data();
    entry.Persist = CRED_PERSIST_LOCAL_MACHINE;
    entry.CredentialBlobSize = DWORD(key.size());
    entry.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(key.constData()));
    return CredWriteW(&entry, 0);
#else
    const auto path = secretPath(address);
    if (key.isEmpty()) return !QFile::exists(path) || QFile::remove(path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) &&
           file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) &&
           file.write(key) == key.size() && file.commit();
#endif
}

} // namespace bl::assistant
