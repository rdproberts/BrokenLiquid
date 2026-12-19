#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QUrl>

#include <functional>

namespace bl { class Settings; }

namespace bl::assistant {

struct Config {
    QUrl base;
    QString model;
    int limit = 25;
    int timeout = 60;
    bool pictures = false;

    static Config read(const Settings& settings);
    void write(Settings& settings) const;
    QString problem(bool needModel = true) const;
    bool local() const;
    int consent(const Settings& settings) const;
    void remember(Settings& settings, int answer) const;
};

QByteArray keyFor(const QUrl& address);
bool saveKey(const QUrl& address, const QByteArray& key);

struct Answer {
    QString text;
    QJsonArray calls;
    QString error;
};

using Piece = std::function<void(const QString&)>;
using Finished = std::function<void(Answer)>;

class Transport {
public:
    virtual ~Transport() = default;
    virtual void send(const Config& config, const QJsonArray& messages, const QJsonArray& tools,
                      Piece piece, Finished done) = 0;
    virtual void stop() = 0;
};

class Connection final : public QObject, public Transport {
public:
    using QObject::QObject;
    void send(const Config& config, const QJsonArray& messages, const QJsonArray& tools,
              Piece piece, Finished done) override;
    void models(const Config& config, const QByteArray& key,
                std::function<void(QStringList, QString)> done);
    void stop() override;

private:
    QNetworkReply* request(const Config& config, const QByteArray& key, const QByteArray& body);
    QNetworkAccessManager m_net;
    QPointer<QNetworkReply> m_reply;
};

} // namespace bl::assistant
