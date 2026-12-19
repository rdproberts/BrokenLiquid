#include "assistant/Connection.h"

#include <QJsonDocument>
#include <QNetworkReply>
#include <QTimer>

namespace bl::assistant {
namespace {

QString invalid() { return QObject::tr("The server sent an incomplete or invalid reply. Try again."); }

QString failure(QNetworkReply* reply) {
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->property("expired").toBool()) return QObject::tr("The request timed out. Try a longer timeout.");
    if (status == 401 || status == 403) return QObject::tr("Access denied. Check the key in Options.");
    if (status == 404) return QObject::tr("Address or model not found. Check both in Options.");
    if (status == 429) return QObject::tr("Too many requests. Wait a moment and try again.");
    if (status >= 500) return QObject::tr("Server error (%1). Try again later.").arg(status);
    if (status >= 300) return QObject::tr("The server rejected the request (%1). Check the address.").arg(status);
    if (reply->error() != QNetworkReply::NoError) return QObject::tr("Cannot connect. Check the address and server.");
    return {};
}

struct Stream {
    QByteArray buffer;
    bool events = false, complete = false, received = false, ended = false;
    Answer answer;
    Piece piece;

    void message(const QByteArray& bytes, bool streamed) {
        const auto choices = QJsonDocument::fromJson(bytes).object()["choices"].toArray();
        if (choices.isEmpty()) {
            if (streamed && bytes.contains("\"usage\"")) return;
            answer.error = invalid();
            return;
        }
        const auto choice = choices.first().toObject();
        const auto body = choice[streamed ? "delta" : "message"];
        if (!body.isObject()) {
            answer.error = invalid();
            return;
        }
        received = true;
        const auto text = body["content"].toString();
        answer.text += text;
        int next = 0;
        for (const QJsonValue value : body["tool_calls"].toArray()) {
            const auto item = value.toObject();
            const int index = item["index"].toInt(next++);
            if (index < 0 || index > 255) {
                answer.error = invalid();
                return;
            }
            while (answer.calls.size() <= index) answer.calls.append(QJsonObject{});
            auto call = answer.calls[index].toObject();
            auto function = call["function"].toObject();
            for (const auto* field : {"name", "arguments"}) {
                function[field] = function[field].toString() + item["function"].toObject()[field].toString();
            }
            call["id"] = call["id"].toString() + item["id"].toString();
            call["type"] = "function";
            call["function"] = function;
            answer.calls[index] = call;
        }
        if (!choice["finish_reason"].toString().isEmpty()) complete = true;
        if (!text.isEmpty() && piece) piece(text);
    }

    void read(QByteArray bytes, bool end) {
        buffer += bytes;
        if (!events && buffer.trimmed().startsWith('{')) {
            if (end) {
                message(buffer, false);
                complete = true;
            }
            return;
        }
        while (!buffer.isEmpty() && answer.error.isEmpty()) {
            auto i = buffer.indexOf('\n');
            if (i < 0 && !end) break;
            if (i < 0) i = buffer.size();
            auto line = buffer.left(i).trimmed();
            buffer.remove(0, i + 1);
            if (line.isEmpty() || line.startsWith(':') || line.startsWith("event:")) continue;
            if (!line.startsWith("data:")) {
                answer.error = invalid();
                return;
            }
            events = true;
            line = line.mid(5).trimmed();
            if (line == "[DONE]") {
                ended = complete = true;
                return;
            }
            else if (!line.isEmpty()) message(line, true);
        }
    }
};

} // namespace

QNetworkReply* Connection::request(const Config& c, const QByteArray& key, const QByteArray& body) {
    stop();
    auto url = c.base;
    auto path = url.path();
    if (!path.endsWith('/')) path += '/';
    url.setPath(path + (body.isEmpty() ? "models" : "chat/completions"));
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (!key.isEmpty()) request.setRawHeader("Authorization", "Bearer " + key);
    m_reply = body.isEmpty() ? m_net.get(request) : m_net.post(request, body);
    QTimer::singleShot(c.timeout * 1000, m_reply, [reply = m_reply] {
        if (reply && reply->isRunning()) {
            reply->setProperty("expired", true);
            reply->abort();
        }
    });
    return m_reply;
}

void Connection::send(const Config& c, const QJsonArray& messages, const QJsonArray& tools,
                      Piece piece, Finished done) {
    if (const auto error = c.problem(); !error.isEmpty()) {
        done({{}, {}, error});
        return;
    }
    QJsonArray functions;
    for (const QJsonValue value : tools) {
        const auto tool = value.toObject();
        const QJsonObject f{{"name", tool["name"]}, {"description", tool["description"]},
                            {"parameters", tool["inputSchema"]}};
        functions.append(QJsonObject{{"type", "function"}, {"function", f}});
    }
    const QJsonObject payload{{"model", c.model}, {"stream", true}, {"messages", messages}, {"tools", functions}};
    auto* reply = request(c, keyFor(c.base), QJsonDocument(payload).toJson(QJsonDocument::Compact));
    auto stream = std::make_shared<Stream>();
    stream->piece = std::move(piece);
    connect(reply, &QNetworkReply::readyRead, this, [this, stream, reply, done] {
        if (!failure(reply).isEmpty()) return;
        stream->read(reply->readAll(), false);
        if (m_reply == reply && (stream->ended || !stream->answer.error.isEmpty())) {
            stop();
            if (!stream->received) stream->answer.error = invalid();
            done(std::move(stream->answer));
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, done, stream, reply] {
        m_reply = nullptr;
        reply->deleteLater();
        if (const auto error = failure(reply); !error.isEmpty()) {
            done({{}, {}, error});
            return;
        }
        stream->read(reply->readAll(), true);
        if (!stream->complete || !stream->received) stream->answer.error = invalid();
        done(std::move(stream->answer));
    });
}

void Connection::models(const Config& c, const QByteArray& key, std::function<void(QStringList, QString)> done) {
    if (const auto error = c.problem(false); !error.isEmpty()) {
        done({}, error);
        return;
    }
    auto* reply = request(c, key, {});
    connect(reply, &QNetworkReply::finished, this, [this, reply, done] {
        m_reply = nullptr;
        reply->deleteLater();
        QStringList names;
        auto error = failure(reply);
        if (error.isEmpty()) {
            const auto data = QJsonDocument::fromJson(reply->readAll()).object().value("data");
            if (!data.isArray()) error = invalid();
            for (const auto& model : data.toArray()) {
                const auto id = model.toObject()["id"].toString();
                if (!id.isEmpty()) names << id;
            }
        }
        done(names, error);
    });
}

void Connection::stop() {
    if (auto* reply = m_reply.data()) {
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}

} // namespace bl::assistant
