#pragma once

// The Python interpreter scripts run in (PLAN.md 6.11). It starts with its first use, so a session
// without scripts pays nothing for it. Free of Python headers. Everything is called on one thread:
// the one that used it first (in the app, the window's).

#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <vector>

namespace bl::python {

class Host;

class Interpreter {
public:
    static Interpreter& instance();

    // What scripts work in; has to outlive its use (null while there is nothing).
    void setHost(Host* host) { m_host = host; }
    Host* host() const { return m_host; }

    // Takes what scripts print (`error`: to stderr, tracebacks too).
    using Output = std::function<void(const QString& text, bool error)>;
    void setOutput(Output output);
    // Asked several times a second, on another thread, while a script runs: true stops it with a
    // KeyboardInterrupt (once its current step of BrokenLiquid is done).
    void setInterrupt(std::function<bool()> wanted);

    // Starts Python unless it runs already. `error` says why it did not.
    bool start(QString* error);
    bool isStarted() const;
    QString version() const; // "3.14.0"; empty before the start

    // 0 when the script ran to its end, else its exit code (1 after an error, which was printed).
    // `params`: "name=value", as bl.params while it runs.
    int runFile(const QString& path, const QStringList& arguments = {}, const QStringList& params = {});
    int runText(const QString& text, const QString& name = QStringLiteral("<script>"));
    // As runText, but what the text defines is kept for the next call (`bl` is imported), and the
    // value of a last expression is printed, as in the console. input() reads nothing. For
    // assistants working through the MCP server (PLAN.md 6.13).
    int runKept(const QString& text, const QString& name = QStringLiteral("<assistant>"));
    void forgetKept(); // starts the kept names afresh
    void forgetPanel();

    // The console: one line at a time.
    enum class Push {
        Done, // ran (an error was printed)
        More, // the statement goes on in the next line
        Exit, // asked to end (`code` of exitCode())
    };
    Push push(const QString& line);
    void clearPushed(); // forgets an unfinished statement
    QStringList complete(const QString& text); // names the end of `text` could go on as
    int exitCode() const { return m_exitCode; }

    // Reads the "plugin.toml" files in the folders of `folder`.
    struct PluginCommand {
        QString id;      // "myplugin.gears"
        QString text;    // "Make Gear"
        QString tip;
        QString call;    // "module:function" in the plugin's folder
        QString shortcut;
    };
    struct Plugin {
        QString id; // its folder's name
        QString name, version, description;
        QString folder;
        std::vector<PluginCommand> commands;
        QString error; // why it cannot be used
        QString hash;  // pluginHash() of its folder
        QStringList files;
    };
    // SHA-256 (hex) of the files in a plugin's folder, with their names: what the user approves before
    // it runs (PLAN.md 12.1). Python's own __pycache__ is left out. `files`: their paths in it, sorted.
    static QString pluginHash(const QString& folder, QStringList* files = nullptr);
    std::vector<Plugin> findPlugins(const QString& folder);
    // Calls a plugin's function; false after an error, which was printed.
    bool runPlugin(const Plugin& plugin, const PluginCommand& command);

    // Ends Python (files scripts left open are written). Nothing can run after it.
    void shutdown();

private:
    Interpreter();
    ~Interpreter();

    struct Data;
    std::unique_ptr<Data> m;
    Host* m_host = nullptr;
    int m_exitCode = 0;
};

} // namespace bl::python
