#include "mcp/Headless.h"

#include "mcp/Picture.h"
#include "python/Host.h"
#include "python/Interpreter.h"

#include <QFile>

#include <cstdio>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace bl::mcp {

HeadlessBackend::HeadlessBackend() : m_host(std::make_unique<python::HeadlessHost>()) {
    python::Interpreter& python = python::Interpreter::instance();
    python.setHost(m_host.get());
    python.forgetKept(); // what an earlier session kept stood for its documents
}

HeadlessBackend::~HeadlessBackend() {
    python::Interpreter& python = python::Interpreter::instance();
    if (python.host() == m_host.get()) {
        python.setHost(nullptr);
    }
}

void HeadlessBackend::end() { python::Interpreter::instance().shutdown(); }

Reply HeadlessBackend::python(const QString& code) {
    Reply reply;
    python::Interpreter& python = python::Interpreter::instance();
    python.setOutput([&reply](const QString& text, bool) { reply.text += text; });
    reply.error = python.runKept(code) != 0;
    python.setOutput({});
    return reply;
}

Reply HeadlessBackend::picture(const QString& view, int size, bool keep) {
    Reply reply;
    const doc::DocumentBase* document = m_host->active();
    if (!document) {
        return Reply{QStringLiteral("No document is open."), true, {}};
    }
    reply.png = pictureOf(*document, view, size, &reply.text, &m_frames[document->id()], keep);
    reply.error = reply.png.isEmpty();
    if (!reply.error) {
        reply.text = QStringLiteral("%1, seen from %2.").arg(document->title(), view);
    }
    return reply;
}

QString withoutWindow() {
    return QStringLiteral("without a window (BrokenLiquid is not open): documents last as long as this session, and in the "
                          "files you save them to");
}

QString HeadlessBackend::where() const { return withoutWindow(); }

int serveStdio(Server& server) {
    std::fflush(stdout);
#ifdef _WIN32
    (void)_setmode(_fileno(stdin), _O_BINARY); // a console or pipe either way; nothing to do if it fails
    const int messages = _dup(_fileno(stdout));
    (void)_dup2(_fileno(stderr), _fileno(stdout)); // also the standard output handle of the process
    std::FILE* out = messages < 0 ? nullptr : _fdopen(messages, "wb");
#else
    const int messages = dup(STDOUT_FILENO);
    dup2(STDERR_FILENO, STDOUT_FILENO);
    std::FILE* out = messages < 0 ? nullptr : fdopen(messages, "w");
#endif
    if (!out) {
        std::fputs("blcli: standard output cannot be used\n", stderr);
        return 1;
    }
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.find_first_not_of(" \t") == std::string::npos) {
            continue;
        }
        const QByteArray answer = server.handle(QByteArray::fromStdString(line));
        if (!answer.isEmpty()) {
            std::fwrite(answer.constData(), 1, static_cast<size_t>(answer.size()), out);
            std::fputc('\n', out);
            std::fflush(out);
        }
    }
    std::fclose(out);
    return 0;
}

QString pythonReference() {
    QFile file(QStringLiteral(":/help/PYTHON.md"));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

} // namespace bl::mcp
