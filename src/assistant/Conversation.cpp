#include "assistant/Conversation.h"

#include "python/Interpreter.h"

#include <QJsonDocument>
#include <QTimer>

namespace bl::assistant {
namespace {

QJsonObject result(const QString& id, const QString& text) {
    return {{"role", "tool"}, {"tool_call_id", id}, {"content", text}};
}

} // namespace

Conversation::Conversation(Transport& transport, mcp::Server& tools)
    : m_transport(transport), m_tools(tools) {
    m_policy.stopped = [this] {
        if (pump) pump();
        return m_cancel;
    };
}

Conversation::~Conversation() { m_transport.stop(); }

void Conversation::clear() {
    if (m_busy) return;
    m_policy.allowed = false;
    m_messages = {};
    python::Interpreter::instance().forgetPanel();
}

void Conversation::send(Config config, const QString& text) {
    if (m_busy || text.trimmed().isEmpty()) return;
    if (const auto why = config.problem(); !why.isEmpty()) {
        if (finished) finished(why);
        return;
    }
    if (config.base != m_config.base || config.model != m_config.model ||
        config.pictures != m_config.pictures) clear();
    m_config = std::move(config);
    m_busy = true;
    m_cancel = false;
    m_count = 0;
    if (m_messages.isEmpty()) {
        const auto instructions = m_tools.instructions() + "\nThe user is watching in the window.";
        m_messages.append(QJsonObject{{"role", "system"}, {"content", instructions}});
    }
    m_messages.append(QJsonObject{{"role", "user"}, {"content", text}});
    request();
}

void Conversation::request() {
    m_transport.send(m_config, m_messages, mcp::Server::toolList()["tools"].toArray(), piece,
                     [this](Answer answer) { received(std::move(answer)); });
}

void Conversation::received(Answer answer) {
    if (!m_busy || m_cancel) return;
    if (!answer.error.isEmpty()) return finish(answer.error);
    QJsonObject message{{"role", "assistant"}, {"content", answer.text}};
    if (!answer.calls.isEmpty()) {
        for (int i = 0; i < answer.calls.size(); ++i) {
            auto call = answer.calls[i].toObject();
            if (call["id"].toString().isEmpty()) {
                call["id"] = QStringLiteral("step_%1_%2").arg(m_messages.size()).arg(i);
                answer.calls[i] = call;
            }
        }
        message["tool_calls"] = answer.calls;
    }
    m_messages.append(message);
    m_pending = answer.calls;
    if (m_pending.isEmpty()) return finish();
    next();
}

void Conversation::next() {
    if (m_cancel) return finish(tr("Stopped."));
    if (m_count >= m_config.limit) return finish(tr("Tool step limit reached. Send a message to continue."));
    if (m_pending.isEmpty()) {
        if (!m_images.isEmpty()) {
            m_messages.append(QJsonObject{{"role", "user"}, {"content", m_images}});
            m_images = {};
        }
        request();
        return;
    }
    ++m_count;
    const auto call = m_pending.takeAt(0).toObject();
    const auto function = call["function"].toObject();
    const auto name = function["name"].toString();
    const auto args = function["arguments"].toString();
    const auto parsed = QJsonDocument::fromJson(args.toUtf8());
    QString text;
    QByteArray png;
    m_inside = true;
    if (!parsed.isObject()) {
        text = tr("Error: tool arguments must be a valid JSON object.");
    } else {
        try {
            m_policy.ask = ask;
            const python::WriteCheck guard(m_policy);
            const auto response = m_tools.callTool(name, parsed.object());
            if (response["isError"].toBool()) text = tr("Error: ");
            for (const QJsonValue value : response["content"].toArray()) {
                const auto item = value.toObject();
                if (item["type"] == "image") {
                    png = QByteArray::fromBase64(item["data"].toString().toLatin1());
                } else {
                    text += item["text"].toString();
                }
            }
        } catch (const std::exception& e) {
            text = tr("Tool error: %1").arg(QString::fromUtf8(e.what()));
        }
    }
    m_inside = false;
    if (!png.isEmpty()) {
        if (m_config.pictures) {
            const auto url = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
            m_images.append(QJsonObject{{"type", "image_url"}, {"image_url", QJsonObject{{"url", url}}}});
            text += tr("\nPicture attached.");
        } else {
            text += tr("\nPictures are off for the model. The user can see this picture.");
        }
    }
    if (m_cancel) text += tr("\nStopped by the user.");
    m_messages.append(result(call["id"].toString(), text));
    if (tool) tool(name, name == "python" && parsed.isObject() ? parsed.object()["code"].toString() : args,
                   text, png);
    if (m_cancel) return finish(tr("Stopped."));
    QTimer::singleShot(0, this, [this, count = m_messages.size()] {
        if (m_busy && count == m_messages.size()) next();
    });
}

void Conversation::stop() {
    if (!m_busy) return;
    m_cancel = true;
    m_transport.stop();
    if (!m_inside) finish(tr("Stopped."));
}

void Conversation::finish(const QString& note) {
    for (const auto& call : m_pending) {
        m_messages.append(result(call.toObject()["id"].toString(), tr("Skipped. %1").arg(note)));
    }
    m_pending = {};
    m_images = {};
    m_busy = false;
    if (finished) finished(note);
}

} // namespace bl::assistant
