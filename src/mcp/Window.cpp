#include "mcp/Window.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QLocalSocket>

namespace bl::mcp {
namespace {

// A long script, or the user deciding whether to let the assistant in.
constexpr int kLongest = 30 * 60 * 1000;

const char* const kClosed = "The BrokenLiquid window was closed: what was not saved there is gone. The next call works "
                            "without a window.";

} // namespace

QString windowServerName() {
    if (const QString name = qEnvironmentVariable("BL_MCP_WINDOW"); !name.isEmpty()) {
        return name; // tests: never the user's own window
    }
    const QByteArray user = qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER", QStringLiteral("user"))).toUtf8();
    return QStringLiteral("BrokenLiquid-mcp-%1").arg(QString::fromLatin1(QCryptographicHash::hash(user, QCryptographicHash::Sha256).toHex().left(16)));
}

QJsonObject toJson(const Reply& reply) {
    QJsonObject json{{"text", reply.text}, {"error", reply.error}};
    if (!reply.png.isEmpty()) {
        json.insert("png", QString::fromLatin1(reply.png.toBase64()));
    }
    return json;
}

Reply replyFrom(const QJsonObject& json) {
    return Reply{json.value("text").toString(), json.value("error").toBool(), QByteArray::fromBase64(json.value("png").toString().toLatin1())};
}

WindowBackend::WindowBackend() = default;
WindowBackend::~WindowBackend() = default;

bool WindowBackend::connected() const { return m_socket && m_socket->state() == QLocalSocket::ConnectedState; }

bool WindowBackend::reach(int waitMs) {
    if (connected()) {
        return true;
    }
    m_socket = std::make_unique<QLocalSocket>();
    m_socket->connectToServer(windowServerName());
    if (!m_socket->waitForConnected(waitMs)) {
        m_socket.reset();
        return false;
    }
    return true;
}

Reply WindowBackend::request(const QJsonObject& message) {
    if (!connected()) {
        return Reply{QString::fromLatin1(kClosed), true, {}};
    }
    m_socket->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    m_socket->waitForBytesWritten(5000);
    QByteArray data = m_socket->readAll(); // what arrived while writing: waitForReadyRead waits for more
    while (!data.contains('\n')) {
        if (!m_socket->waitForReadyRead(kLongest)) {
            m_socket.reset();
            return Reply{QString::fromLatin1(kClosed), true, {}};
        }
        data += m_socket->readAll();
    }
    const QJsonDocument answer = QJsonDocument::fromJson(data.left(data.indexOf('\n')));
    if (!answer.isObject()) {
        return Reply{QStringLiteral("The BrokenLiquid window gave an answer that was not understood."), true, {}};
    }
    return replyFrom(answer.object());
}

Reply WindowBackend::python(const QString& code) { return request({{"tool", "python"}, {"code", code}}); }

Reply WindowBackend::picture(const Shot& shot) {
    return request({{"tool", "picture"}, {"view", shot.view}, {"size", shot.size}, {"keep", shot.keep}, {"coarse", shot.coarse},
                    {"document", shot.document}});
}

QString WindowBackend::where() const {
    return QStringLiteral("in the BrokenLiquid window the user has open: they see each step, and every call is one step they "
                          "can undo (Ctrl+Z)");
}

AutoBackend::AutoBackend() = default;

AutoBackend::~AutoBackend() = default;

Backend& AutoBackend::pick() {
    if (!m_headless && !m_lost && m_window.reach(500)) { // no wait when no window listens
        return m_window;
    }
    if (!m_headless) {
        m_headless = std::make_unique<HeadlessBackend>();
    }
    return *m_headless;
}

void AutoBackend::noticeClosed(const Backend& used) {
    if (&used == &m_window && !m_window.connected()) {
        m_lost = true; // what it had is gone; the rest is done here
    }
}

Reply AutoBackend::python(const QString& code) {
    Backend& used = pick();
    m_running = &used;
    used.setInterrupted(m_interrupted);
    Reply reply = used.python(code);
    m_running = nullptr;
    noticeClosed(used);
    return reply;
}

void AutoBackend::setInterrupted(bool on) {
    m_interrupted = on;
    if (Backend* running = m_running) {
        running->setInterrupted(on);
    }
}

Reply AutoBackend::picture(const Shot& shot) {
    Backend& used = pick();
    Reply reply = used.picture(shot);
    noticeClosed(used);
    return reply;
}

QString AutoBackend::where() const {
    if (m_headless || m_lost) {
        return withoutWindow();
    }
    return m_window.reach(500) ? m_window.where() : withoutWindow(); // asked as the session starts
}

void AutoBackend::end() {
    if (m_headless) {
        m_headless->end();
    }
}

} // namespace bl::mcp
