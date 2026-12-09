#pragma once

// The window's end of the MCP server (PLAN.md 6.13): while BrokenLiquid is open, `blcli mcp` sends
// what an assistant asks for here (mcp/Window.h), so that the user sees it happen. The user is asked
// whether to let an assistant in: once while BrokenLiquid runs, or again for each new connection
// after saying no.

#include <QObject>
#include <QPointer>

#include <deque>

class QLocalServer;
class QLocalSocket;

namespace bl::ui {

class MainWindow;

class AssistantLink : public QObject {
    Q_OBJECT
public:
    explicit AssistantLink(MainWindow& window);

    // Starts taking requests; false if another BrokenLiquid takes them.
    bool listen();
    // As if the user had said Allow (the "assistant" smoke test).
    void allowForTest() { m_answer = Answer::Yes; }

private:
    void read(QLocalSocket* socket);
    void serve(); // what came in, one request at a time
    bool allowed();

    MainWindow& m_window;
    QLocalServer* m_server = nullptr;
    struct Request {
        QPointer<QLocalSocket> socket;
        QByteArray line;
    };
    std::deque<Request> m_waiting;
    bool m_serving = false;
    enum class Answer { NotAsked, Yes, No } m_answer = Answer::NotAsked;
};

} // namespace bl::ui
