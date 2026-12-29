#include "app/SingleInstance.h"

#include <QElapsedTimer>
#include <QLocalServer>
#include <QLocalSocket>
#include <QThread>

#include <memory>

namespace bl::app {

namespace {
constexpr char kReceived = '\x06'; // the answer
constexpr char kEnd = '\x04'; // after the last file
}

SingleInstance::SingleInstance(QObject* parent) : QObject(parent) {
    m_name = QStringLiteral("BrokenLiquid-%1").arg(qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER", QStringLiteral("user"))));
}

bool SingleInstance::forwardToRunningInstance(const QStringList& files, int waitMs) {
    QLocalSocket socket;
    QElapsedTimer waiting;
    waiting.start();
    for (;;) {
        socket.connectToServer(m_name);
        if (socket.waitForConnected(300)) {
            break;
        }
        if (waiting.elapsed() >= waitMs) {
            return false;
        }
        QThread::msleep(100);
    }
    socket.write(files.join(QLatin1Char('\n')).toUtf8() + kEnd);
    // Only gone once the other one has it: what is still in the pipe when this process ends is lost.
    QByteArray answer;
    while (!answer.contains(kReceived) && socket.waitForReadyRead(15000)) {
        answer += socket.readAll();
    }
    return answer.contains(kReceived); // if not, open them here
}

void SingleInstance::listen() {
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(m_name)) {
        QLocalServer::removeServer(m_name); // stale socket after a crash
        m_server->listen(m_name);
    }
    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket* socket = m_server->nextPendingConnection()) {
            auto data = std::make_shared<QByteArray>(); // a long list comes in pieces
            const auto read = [this, socket, data] {
                *data += socket->readAll();
                if (!data->endsWith(kEnd)) {
                    return;
                }
                data->chop(1);
                QStringList files;
                for (const QByteArray& line : data->split('\n')) {
                    if (const QString f = QString::fromUtf8(line).trimmed(); !f.isEmpty()) {
                        files << f;
                    }
                }
                data->clear();
                socket->write(&kReceived, 1);
                socket->flush();
                emit filesReceived(files);
            };
            connect(socket, &QLocalSocket::readyRead, socket, read);
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            read(); // what came before anyone listened
        }
    });
}

} // namespace bl::app
