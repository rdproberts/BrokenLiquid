#include "python/Api.h"
#include "python/WriteCheck.h"

#include <QObject>

#include <atomic>
#include <fcntl.h>

namespace bl::python {
namespace {

thread_local WritePolicy* current = nullptr;
std::atomic<int> activeChecks = 0;

void audit(const std::string& name, const py::tuple& args) {
    if (!activeChecks) return;
    if (name == "open") {
        const auto flags = args[2].cast<int>();
        if (!(flags & (O_WRONLY | O_RDWR | O_APPEND | O_CREAT | O_TRUNC))) return;
    } else {
        static const std::string operations[]{
            "os.remove", "os.rename", "os.mkdir", "os.rmdir", "os.truncate", "os.link", "os.symlink",
            "os.chmod", "os.chown", "os.utime", "os.setxattr", "os.removexattr", "os.chdir",
            "os.exec", "os.spawn", "os.posix_spawn", "os.system", "os.startfile", "subprocess.Popen",
            "shutil.copyfile", "shutil.copymode", "shutil.copystat", "shutil.copytree", "shutil.move",
            "shutil.rmtree", "shutil.make_archive", "shutil.unpack_archive", "pathlib.Path.link_to",
            "tempfile.mkstemp", "tempfile.mkdtemp", "sqlite3.connect"};
        if (std::ranges::find(operations, name) == std::end(operations)) return;
    }
    if (!current) throw Error("Run file operations on the main thread so the user can approve them.");
    if (current->allowed) return;
    QStringList details;
    const size_t count = name == "open" ? 1 : name == "os.spawn" ? 3 : 2;
    for (size_t i = 0; i < std::min(count, args.size()); ++i) {
        if (!args[i].is_none()) details << q(py::str(args[i]).cast<std::string>());
    }
    const auto verb = name == "open" ? QObject::tr("Open for writing") : q(name);
    WriteCheck::confirm(verb + "\n" + details.join("\n"));
}

} // namespace

WriteCheck::WriteCheck(WritePolicy& policy) : m_previous(current) {
    current = &policy;
    ++activeChecks;
}

WriteCheck::~WriteCheck() {
    --activeChecks;
    current = m_previous;
}

void WriteCheck::install() {
    py::module_::import("sys").attr("addaudithook")(py::cpp_function(audit));
}

bool WriteCheck::active() { return current != nullptr; }

bool WriteCheck::stopped() { return current && current->stopped && current->stopped(); }

void WriteCheck::confirm(const QString& operation) {
    if (!current && activeChecks) throw Error("Run file operations on the main thread.");
    if (!current || current->allowed) return;
    const auto answer = current->ask ? current->ask(operation) : Permission::Deny;
    if (answer == Permission::Deny) throw Error("The user said no to this operation.");
    current->allowed = answer == Permission::Conversation;
}

} // namespace bl::python
