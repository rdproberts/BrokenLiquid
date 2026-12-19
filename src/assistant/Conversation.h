#pragma once

#include "assistant/Connection.h"
#include "mcp/Server.h"
#include "python/WriteCheck.h"

namespace bl::assistant {

class Conversation final : public QObject {
public:
    Conversation(Transport& transport, mcp::Server& tools);
    ~Conversation() override;

    void send(Config config, const QString& text);
    void stop();
    void clear();
    bool busy() const { return m_busy; }
    bool runningTool() const { return m_inside; }
    const QJsonArray& messages() const { return m_messages; }

    Piece piece;
    std::function<void(const QString&, const QString&, const QString&, const QByteArray&)> tool;
    std::function<void(const QString&)> finished;
    std::function<void()> pump;
    std::function<python::Permission(const QString&)> ask;

private:
    void request();
    void received(Answer answer);
    void next();
    void finish(const QString& note = {});
    Transport& m_transport;
    mcp::Server& m_tools;
    Config m_config;
    python::WritePolicy m_policy;
    QJsonArray m_messages, m_pending, m_images;
    int m_count = 0;
    bool m_busy = false, m_inside = false, m_cancel = false;
};

} // namespace bl::assistant
