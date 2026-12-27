#include "ui/AssistantLink.h"

#include "mcp/Window.h"
#include "ui/MainWindow.h"

#include <spdlog/spdlog.h>

#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QPushButton>

namespace bl::ui {

AssistantLink::AssistantLink(MainWindow& window) : QObject(&window), m_window(window) {}

bool AssistantLink::listen() {
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption); // this user's programs only
    if (!m_server->listen(mcp::windowServerName()) && m_server->serverError() == QAbstractSocket::AddressInUseError) {
        QLocalServer::removeServer(mcp::windowServerName()); // a socket file left by a crash (not on Windows)
        m_server->listen(mcp::windowServerName());
    }
    if (!m_server->isListening()) {
        spdlog::info("assistants: not listening ({})", m_server->errorString().toStdString());
        return false;
    }
    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket* socket = m_server->nextPendingConnection()) {
            if (m_answer == Answer::No) {
                m_answer = Answer::NotAsked; // a new session asks again
            }
            connect(socket, &QLocalSocket::readyRead, this, [this, socket] { read(socket); });
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            if (socket->canReadLine()) { // arrived before it was connected
                read(socket);
            }
        }
    });
    return true;
}

void AssistantLink::read(QLocalSocket* socket) {
    while (socket->canReadLine()) {
        m_waiting.push_back({socket, socket->readLine().trimmed()});
    }
    serve();
}

bool AssistantLink::allowed() {
    if (m_answer == Answer::NotAsked) {
        if (m_window.isMinimized()) {
            m_window.showNormal();
        }
        m_window.raise();
        m_window.activateWindow();
        QMessageBox box(QMessageBox::Question, tr("AI Assistant"),
                        tr("An AI assistant wants to work in BrokenLiquid."), QMessageBox::NoButton, &m_window);
        box.setInformativeText(tr("It can make and change documents, and run Python with your rights as scripts do. You see "
                                  "each step it takes, and can undo it. Hold Esc to stop a step.\n\nLet it work here until "
                                  "BrokenLiquid closes?"));
        QPushButton* yes = box.addButton(tr("Allow"), QMessageBox::AcceptRole);
        box.addButton(tr("Don't Allow"), QMessageBox::RejectRole);
        box.setDefaultButton(yes);
        box.exec();
        m_answer = box.clickedButton() == yes ? Answer::Yes : Answer::No;
        spdlog::info("assistants: {}", m_answer == Answer::Yes ? "allowed" : "not allowed");
    }
    return m_answer == Answer::Yes;
}

void AssistantLink::serve() {
    if (m_serving) {
        return; // the request being served lets the window go on, and this came in meanwhile
    }
    m_serving = true;
    while (!m_waiting.empty()) {
        const Request request = m_waiting.front();
        m_waiting.pop_front();
        if (!request.socket) {
            continue;
        }
        const QJsonObject message = QJsonDocument::fromJson(request.line).object();
        const QString tool = message.value("tool").toString();
        mcp::Reply reply;
        if (!allowed()) {
            reply = {tr("The user did not let assistants work in the BrokenLiquid window. Ask them to, or to close BrokenLiquid "
                        "so that you work without it."),
                     true, {}};
        } else if (tool == QLatin1String("python")) {
            reply = m_window.runForAssistant(message.value("code").toString());
        } else if (tool == QLatin1String("picture")) {
            reply = m_window.pictureForAssistant({message.value("view").toString(), message.value("size").toInt(800),
                                                  message.value("keep").toBool(), message.value("coarse").toBool(),
                                                  message.value("document").toString()});
        } else {
            reply = {tr("Unknown request: %1").arg(tool), true, {}};
        }
        if (request.socket) {
            request.socket->write(QJsonDocument(mcp::toJson(reply)).toJson(QJsonDocument::Compact) + '\n');
            request.socket->flush();
        }
    }
    m_serving = false;
}

} // namespace bl::ui
