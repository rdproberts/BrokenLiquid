#include "mcp/Headless.h"

#include "mcp/Picture.h"
#include "python/Host.h"
#include "python/Interpreter.h"

#include <QFile>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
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
    Printed printed; // a loop that prints without end does not fill the memory
    python.setOutput([&printed](const QString& text, bool) { printed.add(text); });
    python.setInterrupt([this, first = true]() mutable {
        return !std::exchange(first, false) && m_interrupted.load(); // the first answer is what it was before
    });
    reply.error = python.runKept(code) != 0;
    python.setInterrupt({});
    python.setOutput({});
    reply.text = printed.text();
    return reply;
}

void HeadlessBackend::setInterrupted(bool on) { m_interrupted = on; }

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

std::optional<QByteArray> readLine(std::FILE* in) {
    QByteArray line;
    std::vector<char> part(1 << 16);
    while (true) {
        // What fgets() leaves of the filling past the end it sets says how much came: a line may hold zero
        // bytes, though no message does.
        std::fill(part.begin(), part.end(), '\n');
        if (!std::fgets(part.data(), static_cast<int>(part.size()), in)) {
            return line.isEmpty() ? std::nullopt : std::optional(line);
        }
        const auto end = std::find(part.begin(), part.end(), '\n');
        if (end == part.end()) { // full, and the line goes on
            line.append(part.data(), static_cast<qsizetype>(part.size() - 1));
            continue;
        }
        const bool whole = end + 1 != part.end() && end[1] == '\0'; // else the input ends without a line end
        line.append(part.data(), static_cast<qsizetype>(end - part.begin()) - (whole ? 0 : 1));
        return line;
    }
}

int serveStdio(Server& server) {
    std::fflush(stdout);
    // The input is read through a handle of its own and standard input is empty: a read that waits
    // on another thread would hold up whoever else looks at it (Python as it starts).
#ifdef _WIN32
    (void)_setmode(_fileno(stdin), _O_BINARY); // a console or pipe either way; nothing to do if it fails
    const int input = _dup(_fileno(stdin));
    if (const int none = _open("NUL", _O_RDONLY | _O_BINARY); none >= 0) {
        (void)_dup2(none, _fileno(stdin));
        (void)_close(none);
    }
    std::FILE* in = input < 0 ? nullptr : _fdopen(input, "rb");
    const int messages = _dup(_fileno(stdout));
    (void)_dup2(_fileno(stderr), _fileno(stdout)); // also the standard output handle of the process
    std::FILE* out = messages < 0 ? nullptr : _fdopen(messages, "wb");
#else
    const int input = dup(STDIN_FILENO);
    if (const int none = open("/dev/null", O_RDONLY); none >= 0) {
        dup2(none, STDIN_FILENO);
        close(none);
    }
    std::FILE* in = input < 0 ? nullptr : fdopen(input, "r");
    const int messages = dup(STDOUT_FILENO);
    dup2(STDERR_FILENO, STDOUT_FILENO);
    std::FILE* out = messages < 0 ? nullptr : fdopen(messages, "w");
#endif
    if (!in || !out) {
        std::fputs("blcli: standard input or output cannot be used\n", stderr);
        return 1;
    }
    // Messages are read on a thread of their own, so that a ping is answered and a cancel heard while a
    // script runs; the work is done here, one message after another.
    std::mutex mutex, writing;
    std::condition_variable arrived;
    std::deque<QByteArray> waiting;
    QByteArray running;
    bool ended = false;
    const auto send = [&](const QByteArray& answer) {
        if (answer.isEmpty()) {
            return;
        }
        const std::lock_guard lock(writing);
        std::fwrite(answer.constData(), 1, static_cast<size_t>(answer.size()), out);
        std::fputc('\n', out);
        std::fflush(out);
    };
    std::thread reader([&] {
        while (const std::optional<QByteArray> line = readLine(in)) {
            const QByteArray message = line->trimmed();
            if (message.isEmpty()) {
                continue;
            }
            QByteArray answer;
            const std::lock_guard lock(mutex);
            if ((!running.isEmpty() || !waiting.empty()) && server.handleAtOnce(message, running, waiting, &answer)) {
                send(answer);
                continue;
            }
            waiting.push_back(message);
            arrived.notify_one();
        }
        const std::lock_guard lock(mutex);
        ended = true;
        arrived.notify_one();
    });
    while (true) {
        std::unique_lock lock(mutex);
        arrived.wait(lock, [&] { return ended || !waiting.empty(); });
        if (waiting.empty()) {
            break;
        }
        running = std::move(waiting.front());
        waiting.pop_front();
        server.starting();
        const QByteArray message = running;
        lock.unlock();
        const QByteArray answer = server.handle(message);
        lock.lock();
        running.clear();
        lock.unlock();
        send(answer);
    }
    reader.join();
    std::fclose(in);
    std::fclose(out);
    return 0;
}

QString pythonReference() {
    QFile file(QStringLiteral(":/help/PYTHON.md"));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

} // namespace bl::mcp
