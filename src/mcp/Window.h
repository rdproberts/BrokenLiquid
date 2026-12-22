#pragma once

// Between `blcli mcp` and the BrokenLiquid window (PLAN.md 6.13): while the window is open, it does
// the work, and the user watches it happen. One JSON object a line each way: {"tool": "python",
// "code": ...} or {"tool": "picture", "view": ..., "size": ..., "keep": ...}, answered with {"text": ..., "error":
// ..., "png": base64}.

#include "mcp/Headless.h"
#include "mcp/Server.h"

#include <QJsonObject>

#include <atomic>
#include <memory>

class QLocalSocket;

namespace bl::mcp {

// The name the window listens on: one for each user, or BL_MCP_WINDOW when that is set (tests).
QString windowServerName();

// A reply as it goes over the line, and back.
QJsonObject toJson(const Reply& reply);
Reply replyFrom(const QJsonObject& json);

// The window as a backend.
class WindowBackend : public Backend {
public:
    WindowBackend();
    ~WindowBackend() override;

    // Whether the window is open and takes requests; connects if it is not connected yet.
    bool reach(int waitMs);
    bool connected() const;

    Reply python(const QString& code) override;
    Reply picture(const QString& view, int size, bool keep) override;
    QString where() const override;

private:
    Reply request(const QJsonObject& message);

    std::unique_ptr<QLocalSocket> m_socket;
};

// The window while BrokenLiquid is open, documents of its own otherwise (HeadlessBackend). Work
// goes to the window only until something was done without it, so that it stays in one place.
class AutoBackend : public Backend {
public:
    AutoBackend();
    ~AutoBackend() override;

    Reply python(const QString& code) override;
    void setInterrupted(bool on) override;
    Reply picture(const QString& view, int size, bool keep) override;
    QString where() const override;

    // Ends Python if it ran here (HeadlessBackend::end).
    void end();

private:
    Backend& pick();
    void noticeClosed(const Backend& used);

    mutable WindowBackend m_window;
    std::unique_ptr<HeadlessBackend> m_headless; // made when first needed
    std::atomic<Backend*> m_running{nullptr};    // where a script runs now
    std::atomic<bool> m_interrupted{false};
    bool m_lost = false;                         // the window was closed while in use
};

} // namespace bl::mcp
