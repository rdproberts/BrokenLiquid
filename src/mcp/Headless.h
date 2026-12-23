#pragma once

// The MCP server without a window (PLAN.md 6.13): `blcli mcp` when BrokenLiquid is not open.

#include "kernel/Thumbnail.h"
#include "mcp/Server.h"

#include <QUuid>

#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>

namespace bl::python {
class HeadlessHost;
}

namespace bl::mcp {

// Documents that live as long as the server, and in the files they are saved to.
class HeadlessBackend : public Backend {
public:
    HeadlessBackend();
    ~HeadlessBackend() override;

    Reply python(const QString& code) override;
    void setInterrupted(bool on) override;
    Reply picture(const QString& view, int size, bool keep) override;
    QString where() const override;

    // Ends Python: files scripts left open are written. Nothing can run after it. Before the
    // backend goes, which takes the documents with it.
    void end();

private:
    std::unique_ptr<python::HeadlessHost> m_host;
    std::atomic<bool> m_interrupted{false};
    std::map<QUuid, kernel::ThumbnailFrame> m_frames; // of the last picture of each document
};

// What an assistant is told about working without a window.
QString withoutWindow();

// Answers messages from standard input on standard output until the input ends. Whatever else
// writes to standard output (Python's print included) goes to standard error, which keeps the
// messages apart. Returns the exit code.
int serveStdio(Server& server);

// The next line of `in` without its end, whatever its length and with any zero bytes in it; nullopt at
// the end of the input.
std::optional<QByteArray> readLine(std::FILE* in);

// The Python reference the api_reference tool gives out (docs/PYTHON.md, in the program).
QString pythonReference();

} // namespace bl::mcp
