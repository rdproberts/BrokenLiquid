#pragma once

#include <QJsonObject>
#include <QTcpServer>
#include <QUrl>

namespace bl::assistant {

// Local scripted replies shared by the panel demo and integration tests.
class DemoServer : public QTcpServer {
public:
    explicit DemoServer(QObject* parent = nullptr);
    QUrl address() const;
    void box();
    void queue(QByteArray body, int status = 200, bool hold = false);
    QList<QJsonObject> requests;
    QList<QByteArray> paths;
    bool authenticated = false;

private:
    struct Response {
        QByteArray body;
        int status;
        bool hold;
    };
    QList<Response> m_queue;
};

} // namespace bl::assistant
