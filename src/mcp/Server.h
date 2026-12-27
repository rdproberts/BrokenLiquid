#pragma once

// The MCP server (PLAN.md 6.13): AI assistants that speak the Model Context Protocol model with
// BrokenLiquid through it. Messages are JSON-RPC 2.0, one per line; the tools run through a Backend,
// which is the window when BrokenLiquid is open and a headless session otherwise.

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <deque>

namespace bl::mcp {

// The longest text a tool gives back: more fills the assistant's context and says little.
inline constexpr qsizetype kLongestText = 60000;

// Text as it is printed, of which only the start and the end are kept.
class Printed {
public:
    void add(const QString& text);
    QString text() const;

private:
    QString m_start, m_end;
    qsizetype m_left = 0; // characters left out between them
};

// What a tool gives back.
struct Reply {
    QString text; // what it printed (Printed::text, when that can be long), or why it failed
    bool error = false;
    QByteArray png; // a picture, when one was asked for
};

// What a picture is to show.
struct Shot {
    QString view = QStringLiteral("iso"); // or "front", "back", "top", "bottom", "left", "right"
    int size = 800;                       // about how many pixels wide
    bool keep = false;                    // framed as the last picture of that document was, instead of fitting the model
    bool coarse = false;                  // a quick look
    QString document;                     // its title or file; empty: the active one
};

class Backend {
public:
    virtual ~Backend() = default;
    // Runs Python in the session kept for the assistant (python::Interpreter::runKept).
    virtual Reply python(const QString& code) = 0;
    // Stops the Python that is running, as Ctrl+C would (and any that starts, until it is off again).
    // From any thread.
    virtual void setInterrupted(bool /*on*/) {}
    // A PNG of a document.
    virtual Reply picture(const Shot& shot) = 0;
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

    // The same for a message that has to be dealt with while handle() is still at an earlier one: true
    // when it was (`answer` may be empty). From any thread. `running` is the message being handled,
    // `waiting` those after it: a cancelled one is taken out.
    bool handleAtOnce(const QByteArray& message, const QByteArray& running, std::deque<QByteArray>& waiting, QByteArray* answer);
    // Before each handle() of such a queue: what was cancelled is over.
    void starting() { m_backend.setInterrupted(false); }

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
