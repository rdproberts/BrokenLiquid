#pragma once

// The MCP server (PLAN.md 6.13): AI assistants that speak the Model Context Protocol model with
// BrokenLiquid through it. Messages are JSON-RPC 2.0, one per line; the tools run through a Backend,
// which is the window when BrokenLiquid is open and a headless session otherwise.

#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace bl::mcp {

// What a tool gives back.
struct Reply {
    QString text; // what it printed, or why it failed
    bool error = false;
    QByteArray png; // a picture, when one was asked for
};

class Backend {
public:
    virtual ~Backend() = default;
    // Runs Python in the session kept for the assistant (python::Interpreter::runKept).
    virtual Reply python(const QString& code) = 0;
    // A PNG of the active document seen from `view` ("iso", "front", "back", "top", "bottom", "left",
    // "right"), about `size` pixels wide. `keep`: framed as the last picture of that document was,
    // instead of fitting the model.
    virtual Reply picture(const QString& view, int size, bool keep) = 0;
    // Where the work is done, for the assistant: in the window, or headless.
    virtual QString where() const = 0;
};

class Server {
public:
    // `reference`: the Python reference (docs/PYTHON.md), which the api_reference tool gives out.
    Server(Backend& backend, QString reference);

    // One message in; the line to send back (without its line end), empty for a notification or
    // anything else that gets no answer.
    QByteArray handle(const QByteArray& message);

    // The tools as tools/list gives them.
    static QJsonObject toolList();
    // The sections of `reference` that mention `word` (all of it when `word` is empty).
    static QString referenceFor(const QString& reference, const QString& word);

    QString instructions() const;
    QJsonObject callTool(const QString& name, const QJsonObject& arguments);

private:

    Backend& m_backend;
    QString m_reference;
};

} // namespace bl::mcp
