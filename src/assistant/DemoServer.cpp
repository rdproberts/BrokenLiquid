#include "assistant/DemoServer.h"

#include <QJsonDocument>
#include <QTcpSocket>

namespace bl::assistant {

DemoServer::DemoServer(QObject* parent) : QTcpServer(parent) {
    connect(this, &QTcpServer::newConnection, this, [this] {
        auto* socket = nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer = QByteArray()]() mutable {
            buffer += socket->readAll();
            const auto split = buffer.indexOf("\r\n\r\n");
            if (split < 0) return;
            const auto head = buffer.left(split).toLower();
            const auto body = buffer.mid(split + 4);
            int length = 0;
            for (const auto& line : head.split('\n')) {
                if (line.startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
            }
            if (body.size() < length) return;
            paths << head.split(' ').value(1);
            authenticated = head.contains("authorization: bearer ");
            requests << QJsonDocument::fromJson(body).object();
            if (m_queue.isEmpty()) {
                socket->close();
                return;
            }
            const auto reply = m_queue.takeFirst();
            const auto type = reply.body.startsWith("data:") ? "text/event-stream" : "application/json";
            socket->write("HTTP/1.1 " + QByteArray::number(reply.status) + " Reply\r\nContent-Type: " + type +
                          "\r\nConnection: close\r\n\r\n" + reply.body);
            if (!reply.hold) socket->disconnectFromHost();
        });
    });
    listen(QHostAddress::LocalHost);
}

QUrl DemoServer::address() const {
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(serverAddress().toString());
    url.setPort(serverPort());
    return url;
}

void DemoServer::queue(QByteArray body, int status, bool hold) {
    m_queue.push_back({std::move(body), status, hold});
}

void DemoServer::box() {
    queue(R"({"choices":[{"message":{"tool_calls":[{"id":"a","type":"function","function":{"name":"python","arguments":"{\"code\":\"p=bl.new_part()\\np.box(40,30,20)\\nprint(p.volume)\"}"}}]}}]})");
    queue(R"({"choices":[{"message":{"tool_calls":[{"id":"b","type":"function","function":{"name":"inspect","arguments":"{}"}}]}}]})");
    queue("data: {\"choices\":[{\"delta\":{\"content\":\"Checked the box.\"},\"finish_reason\":\"stop\"}]}\r\n\r\ndata: [DONE]\r\n\r\n");
}

} // namespace bl::assistant
