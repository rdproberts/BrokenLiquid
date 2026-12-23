#include "python/Api.h"

#include "python/Interpreter.h"
#include "python/WriteCheck.h"

#include "bl/Version.h"
#include "core/Paths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include <spdlog/spdlog.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace bl::python {

void useModule(); // Api.cpp: keeps the linker from leaving the `brokenliquid` module out

namespace {

Interpreter::Output g_output; // also used while `Data` is being made

// The part of running scripts that is easier said in Python.
const char* const kSupport = R"py(
import builtins, io, os, sys, types
import _brokenliquid

_OWN = "<brokenliquid>"


class _Output(io.TextIOBase):
    encoding = "utf-8"
    errors = "backslashreplace"

    def __init__(self, error):
        self._error = error

    def writable(self):
        return True

    def write(self, text):
        _brokenliquid.write(text.encode("utf-8", "backslashreplace"), self._error)
        return len(text)


sys.stdout = sys.__stdout__ = _Output(False)
sys.stderr = sys.__stderr__ = _Output(True)


def report(e):
    if isinstance(e, KeyboardInterrupt):
        print("Stopped.", file=sys.stderr)
        return
    import traceback
    tb = e.__traceback__
    while tb is not None and tb.tb_frame.f_code.co_filename == _OWN:
        tb = tb.tb_next
    traceback.print_exception(type(e), e, tb)


def exit_code(e):
    if e.code is None:
        return 0
    if isinstance(e.code, int):
        code = e.code & 0xffffffff or (1 if e.code else 0)  # as the system keeps it, but never 0 for one that is not
        return code - 0x100000000 if code > 0x7fffffff else code
    print(e.code, file=sys.stderr)
    return 1


def _forget(folder, before):
    # Modules beside a script are read again by its next run.
    folder = os.path.normcase(os.path.abspath(folder)) + os.sep
    for name in set(sys.modules) - before:
        file = getattr(sys.modules[name], "__file__", None)
        if file and os.path.normcase(os.path.abspath(file)).startswith(folder):
            del sys.modules[name]


def run(source, name, folder, arguments):
    before = set(sys.modules)
    main = types.ModuleType("__main__")
    main.__builtins__ = builtins
    if folder:
        main.__file__ = name
    kept = sys.modules.get("__main__"), sys.argv, sys.path
    sys.modules["__main__"] = main
    sys.argv = [name, *arguments]
    if folder:
        sys.path = [folder, *sys.path]
    try:
        exec(compile(source, name, "exec"), main.__dict__)
        return 0
    except SystemExit as e:
        return exit_code(e)
    except BaseException as e:
        report(e)
        return 1
    finally:
        sys.modules["__main__"], sys.argv, sys.path = kept
        if folder:
            _forget(folder, before)


_sessions = {}


def run_kept(source, name, panel):
    """Runs source where what it defines is kept for the next call; the value of a last expression
    is printed, as in the console. input() reads nothing."""
    import ast, io
    _kept = _sessions.get(panel)
    if _kept is None:
        _kept = {"__name__": "__main__", "__doc__": None, "__builtins__": builtins}
        exec("import brokenliquid as bl", _kept)
        _sessions[panel] = _kept
    kept_stdin = sys.stdin
    sys.stdin = io.StringIO()
    try:
        tree = ast.parse(source, name, "exec")
        last = tree.body.pop() if tree.body and isinstance(tree.body[-1], ast.Expr) else None
        exec(compile(tree, name, "exec"), _kept)
        if last is not None:
            value = eval(compile(ast.Expression(last.value), name, "eval"), _kept)
            if value is not None:
                print(repr(value))
        return 0
    except SystemExit as e:
        return exit_code(e)
    except BaseException as e:
        report(e)
        return 1
    finally:
        sys.stdin = kept_stdin


def forget_kept(panel=False):
    _sessions.pop(panel, None)


class Console:
    def __init__(self):
        import codeop
        self.lines = []
        self.compile = codeop.CommandCompiler()
        self.globals = {"__name__": "__console__", "__doc__": None, "__builtins__": builtins}
        exec("import brokenliquid as bl", self.globals)

    def push(self, line):
        """0: done, 1: more lines needed, (2, code): exit"""
        self.lines.append(line)
        try:
            code = self.compile("\n".join(self.lines), "<console>", "single")
        except (OverflowError, SyntaxError, ValueError) as e:
            self.lines = []
            report(e.with_traceback(None))
            return 0, 0
        if code is None:
            return 1, 0
        self.lines = []
        try:
            exec(code, self.globals)
        except SystemExit as e:
            return 2, exit_code(e)
        except BaseException as e:
            report(e)
        return 0, 0


    def complete(self, text):
        import re, rlcompleter
        word = re.search(r"[\w.]*$", text).group()
        completer = rlcompleter.Completer(self.globals)
        found = []
        while len(found) < 300:
            name = completer.complete(word, len(found))
            if name is None:
                break
            found.append(name)
        return [name.rstrip("( ") for name in found]


def _version(text):
    return tuple(int(n) for n in text.split("-")[0].split("."))


def plugins(folder):
    import tomllib
    found = []
    for entry in sorted(os.scandir(folder), key=lambda e: e.name.lower()):
        file = os.path.join(entry.path, "plugin.toml")
        if not entry.is_dir() or not os.path.isfile(file):
            continue
        p = {"id": entry.name, "folder": entry.path, "name": entry.name, "version": "", "description": "",
             "commands": [], "error": ""}
        found.append(p)
        try:
            with open(file, "rb") as f:
                data = tomllib.load(f)
            for key in ("name", "version", "description"):
                p[key] = str(data.get(key, p[key]))
            least = str(data.get("brokenliquid", ""))
            if least and _version(least) > _version(_brokenliquid.version):
                raise ValueError(f"it needs BrokenLiquid {least} or newer")
            commands = []
            for c in data.get("commands", []):
                missing = [key for key in ("id", "text", "call") if not isinstance(c.get(key), str) or not c[key]]
                if missing:
                    raise ValueError(f"a command has no {missing[0]}")
                if ":" not in c["call"]:
                    raise ValueError(f"call = \"{c['call']}\" is not \"module:function\"")
                commands.append((entry.name + "." + c["id"], c["text"], str(c.get("tip", "")), c["call"],
                                 str(c.get("shortcut", ""))))
            p["commands"] = commands
        except Exception as e:
            p["error"] = str(e) or type(e).__name__
    return found


_changed = {}


def run_plugin(folder, id, call):
    import importlib
    try:
        package = types.ModuleType("brokenliquid_plugins")
        package.__path__ = [folder]
        sys.modules.setdefault("brokenliquid_plugins", package)
        own = "brokenliquid_plugins." + id
        latest = 0
        for where, _, files in os.walk(os.path.join(folder, id)):
            for name in files:
                if name.endswith(".py"):
                    latest = max(latest, os.stat(os.path.join(where, name)).st_mtime_ns)
        if _changed.get(id, latest) != latest:
            for name in [n for n in sys.modules if n == own or n.startswith(own + ".")]:
                del sys.modules[name]
            importlib.invalidate_caches()
        _changed[id] = latest
        module, _, function = call.partition(":")
        getattr(importlib.import_module(own + "." + module), function)()
        return True
    except SystemExit as e:
        return exit_code(e) == 0
    except BaseException as e:
        report(e)
        return False


# What the interactive Python has and site.py would add.
class _Exit:
    def __repr__(self):
        return "Use exit() to close the console."

    def __call__(self, code=None):
        raise SystemExit(code)


builtins.exit = builtins.quit = _Exit()


class _Help:
    def __repr__(self):
        return "help(thing) says what a thing can do: help(bl.Part), help(part.extrude)"

    def __call__(self, *things):
        import pydoc
        if things:
            print(pydoc.plain(pydoc.render_doc(things[0], "Help on %s")))
        else:
            print(self)


builtins.help = _Help()
)py";

// Asks now and then whether to stop the script; Python itself is only touched through the one call
// that is allowed from any thread.
class Watcher {
public:
    explicit Watcher(const std::function<bool()>& wanted) {
        m_panel = WriteCheck::active();
        if (wanted || m_panel) {
            s_running = true;
            m_thread = std::thread([this, &wanted] { watch(wanted); });
        }
    }
    ~Watcher() {
        s_running = false;
        if (m_thread.joinable()) {
            {
                const std::lock_guard lock(m_mutex);
                m_done = true;
            }
            m_wake.notify_all();
            m_thread.join();
        }
    }

private:
    static int raise(void*) {
        if (!s_running) {
            return 0; // the script ended in the meantime
        }
        PyErr_SetNone(PyExc_KeyboardInterrupt);
        return -1;
    }
    static int poll(void*) {
        return s_running && WriteCheck::stopped() ? raise(nullptr) : 0;
    }
    void watch(const std::function<bool()>& wanted) {
        bool before = wanted && wanted(); // ignore Escape held before the script started
        std::unique_lock lock(m_mutex);
        while (!m_wake.wait_for(lock, std::chrono::milliseconds(40), [this] { return m_done; })) {
            if (m_panel) Py_AddPendingCall(&poll, nullptr);
            const bool now = wanted && wanted();
            if (now && !before) {
                Py_AddPendingCall(&raise, nullptr);
            }
            before = now;
        }
    }

    static inline std::atomic<bool> s_running = false;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_done = false;
    bool m_panel = false;
};

std::wstring wide(const std::filesystem::path& p) { return p.wstring(); }

} // namespace

struct Interpreter::Data {
    bool started = false;
    bool ended = false;
    std::function<bool()> interrupt;
    py::dict support; // the names of kSupport
    py::object console;

    py::object call(const char* name) const { return support[name]; }
};

Interpreter& Interpreter::instance() {
    static Interpreter interpreter;
    return interpreter;
}

// No Python object may be made before Python runs: `Data` is only there from then on.
Interpreter::Interpreter() = default;
Interpreter::~Interpreter() {
    if (m && m->started && !m->ended) { // shutdown() was forgotten: too late for it here
        m->support.release();
        m->console.release();
    }
}

void Interpreter::setOutput(Output output) { g_output = std::move(output); }

bool Interpreter::isStarted() const { return m && m->started && !m->ended; }

QString Interpreter::version() const {
    return isStarted() ? QString::fromLatin1(Py_GetVersion()).section(QLatin1Char(' '), 0, 0) : QString();
}

bool Interpreter::start(QString* error) {
    if (isStarted()) {
        return true;
    }
    if (m && m->ended) {
        *error = QStringLiteral("Python has ended.");
        return false;
    }
    useModule();
    const std::filesystem::path home = paths::executableDir() / "python";
    const std::filesystem::path library = home / ("python" + std::to_string(PY_MAJOR_VERSION) + std::to_string(PY_MINOR_VERSION) + ".zip");
    if (!std::filesystem::exists(library)) {
        *error = QStringLiteral("Python's library is missing: %1").arg(QString::fromStdWString(library.wstring()));
        return false;
    }

    // Text files are UTF-8 unless a script says otherwise, whatever Windows is set to.
    PyPreConfig before;
    PyPreConfig_InitIsolatedConfig(&before);
    before.utf8_mode = 1;
    PyStatus status = Py_PreInitialize(&before);
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config); // nothing of a Python installed on this PC
    config.parse_argv = 0;
    config.write_bytecode = 0;
    config.site_import = 0;
    config.pathconfig_warnings = 0;
    const auto set = [&](wchar_t** where, const std::wstring& value) {
        if (!PyStatus_Exception(status)) {
            status = PyConfig_SetString(&config, where, value.c_str());
        }
    };
    set(&config.home, wide(home));
    config.module_search_paths_set = 1;
    for (const std::filesystem::path& p : {library, home / "DLLs", paths::configDir() / "python"}) {
        if (!PyStatus_Exception(status)) {
            status = PyWideStringList_Append(&config.module_search_paths, wide(p).c_str());
        }
    }
    if (!PyStatus_Exception(status)) {
        status = Py_InitializeFromConfig(&config);
    }
    PyConfig_Clear(&config);
    if (PyStatus_Exception(status)) {
        *error = QStringLiteral("Python did not start: %1").arg(QString::fromUtf8(status.err_msg ? status.err_msg : "unknown error"));
        return false;
    }

    m = std::make_unique<Data>();
    m->started = true;
    try {
        m->support["__builtins__"] = py::module_::import("builtins");
        m->support["__name__"] = "_brokenliquid_support";
        WriteCheck::install();
        const py::object code = py::reinterpret_steal<py::object>(Py_CompileString(kSupport, "<brokenliquid>", Py_file_input));
        if (!code) {
            throw py::error_already_set();
        }
        if (!PyEval_EvalCode(code.ptr(), m->support.ptr(), m->support.ptr())) {
            throw py::error_already_set();
        }
    } catch (const std::exception& e) {
        *error = QStringLiteral("Python did not start: %1").arg(QString::fromUtf8(e.what()));
        shutdown();
        return false;
    }
    spdlog::info("Python {} started", version().toStdString());
    return true;
}

void Interpreter::setInterrupt(std::function<bool()> wanted) {
    QString error;
    if (start(&error)) {
        m->interrupt = std::move(wanted);
    }
}

int Interpreter::runText(const QString& text, const QString& name) {
    QString error;
    if (!start(&error)) {
        if (g_output) {
            g_output(error + QLatin1Char('\n'), true);
        }
        return m_exitCode = 1;
    }
    const Watcher watcher(m->interrupt);
    m_exitCode = m->call("run")(u8(text), u8(name), "", py::list()).cast<int>();
    return m_exitCode;
}

int Interpreter::runKept(const QString& text, const QString& name) {
    QString error;
    if (!start(&error)) {
        if (g_output) {
            g_output(error + QLatin1Char('\n'), true);
        }
        return m_exitCode = 1;
    }
    const Watcher watcher(m->interrupt);
    try {
        m_exitCode = m->call("run_kept")(u8(text), u8(name), WriteCheck::active()).cast<int>();
    } catch (const py::error_already_set& e) {
        if (g_output) g_output(QString::fromUtf8(e.what()), true);
        m_exitCode = 1;
    }
    return m_exitCode;
}

void Interpreter::forgetPanel() {
    if (isStarted()) m->call("forget_kept")(true);
}

void Interpreter::forgetKept() {
    if (isStarted()) {
        m->call("forget_kept")();
    }
}

int Interpreter::runFile(const QString& path, const QStringList& arguments, const QStringList& params) {
    QString error;
    QFile file(path);
    const bool read = file.open(QIODevice::ReadOnly);
    if (!read) {
        error = QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
    }
    if (!read || !start(&error)) {
        if (g_output) {
            g_output(error + QLatin1Char('\n'), true);
        }
        return m_exitCode = 1;
    }
    const QByteArray source = file.readAll();
    file.close();
    const QString full = QFileInfo(path).absoluteFilePath();
    py::list args;
    for (const QString& a : arguments) {
        args.append(u8(a));
    }
    py::dict values;
    for (const QString& param : params) {
        const qsizetype equals = param.indexOf(QLatin1Char('='));
        const QString name = param.left(equals).trimmed(), text = param.mid(equals + 1).trimmed();
        bool whole = false, number = false;
        const qlonglong i = text.toLongLong(&whole);
        const double d = text.toDouble(&number);
        values[py::str(u8(name))] = whole ? py::object(py::int_(i)) : number ? py::object(py::float_(d)) : py::object(py::str(u8(text)));
    }
    py::module_::import("brokenliquid").attr("params") = values;
    const Watcher watcher(m->interrupt);
    m_exitCode = m->call("run")(py::bytes(source.constData(), static_cast<size_t>(source.size())), u8(QDir::toNativeSeparators(full)),
                                u8(QDir::toNativeSeparators(QFileInfo(full).absolutePath())), args)
                     .cast<int>();
    return m_exitCode;
}

Interpreter::Push Interpreter::push(const QString& line) {
    QString error;
    if (!start(&error)) {
        if (g_output) {
            g_output(error + QLatin1Char('\n'), true);
        }
        return Push::Done;
    }
    if (!m->console) {
        m->console = m->call("Console")();
    }
    const Watcher watcher(m->interrupt);
    const auto [state, code] = m->console.attr("push")(u8(line)).cast<std::pair<int, int>>();
    if (state == 2) {
        m_exitCode = code;
    }
    return state == 0 ? Push::Done : state == 1 ? Push::More : Push::Exit;
}

void Interpreter::clearPushed() {
    if (isStarted() && m->console) {
        m->console.attr("lines") = py::list();
    }
}

QStringList Interpreter::complete(const QString& text) {
    QString error;
    QStringList names;
    if (!start(&error)) {
        return names;
    }
    if (!m->console) {
        m->console = m->call("Console")();
    }
    try {
        for (const std::string& name : m->console.attr("complete")(u8(text)).cast<std::vector<std::string>>()) {
            names << q(name);
        }
    } catch (const std::exception& e) { // looking something up can fail
        spdlog::debug("completion: {}", e.what());
    }
    return names;
}

std::vector<Interpreter::Plugin> Interpreter::findPlugins(const QString& folder) {
    std::vector<Plugin> all;
    QString error;
    if (!QDir(folder).exists() || QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty() || !start(&error)) {
        return all;
    }
    try {
        for (const py::handle item : m->call("plugins")(u8(folder)).cast<py::list>()) {
            const auto d = item.cast<py::dict>();
            const auto text = [&d](const char* key) { return q(d[key].cast<std::string>()); };
            Plugin p{text("id"), text("name"), text("version"), text("description"), text("folder"), {}, text("error"), {}, {}};
            p.hash = pluginHash(p.folder, &p.files);
            for (const py::handle command : d["commands"].cast<py::list>()) {
                const auto c = command.cast<std::vector<std::string>>();
                p.commands.push_back({q(c[0]), q(c[1]), q(c[2]), q(c[3]), q(c[4])});
            }
            all.push_back(std::move(p));
        }
    } catch (const std::exception& e) {
        spdlog::error("plugins: {}", e.what());
    }
    return all;
}

QString Interpreter::pluginHash(const QString& folder, QStringList* files) {
    const QDir root(folder);
    QStringList found;
    QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString relative = root.relativeFilePath(it.next());
        if (!relative.contains(QLatin1String("__pycache__/")) && !relative.endsWith(QLatin1String(".pyc"))) {
            found << relative;
        }
    }
    found.sort(Qt::CaseInsensitive);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const QString& relative : std::as_const(found)) {
        QFile file(root.filePath(relative));
        hash.addData(relative.toUtf8());
        hash.addData(QByteArrayView("\0", 1));
        if (file.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = file.readAll();
            hash.addData(QByteArray::number(bytes.size()));
            hash.addData(QByteArrayView("\0", 1));
            hash.addData(bytes);
        } else {
            hash.addData("unreadable"); // and so not what was approved
        }
    }
    if (files) {
        *files = found;
    }
    return QString::fromLatin1(hash.result().toHex());
}

bool Interpreter::runPlugin(const Plugin& plugin, const PluginCommand& command) {
    if (!isStarted()) {
        return false;
    }
    const Watcher watcher(m->interrupt);
    return m->call("run_plugin")(u8(QFileInfo(plugin.folder).absolutePath()), u8(plugin.id), u8(command.call)).cast<bool>();
}

void Interpreter::shutdown() {
    if (!isStarted()) {
        return;
    }
    m->console = py::object();
    m->support = py::reinterpret_steal<py::dict>(py::handle()); // a py::dict() would be a new one
    py::finalize_interpreter();
    m->ended = true;
}

} // namespace bl::python

PYBIND11_EMBEDDED_MODULE(_brokenliquid, m) {
    m.attr("version") = bl::kVersion;
    m.def("write", [](const pybind11::bytes& text, bool error) {
        if (bl::python::g_output) {
            bl::python::g_output(QString::fromStdString(std::string(text)), error);
        }
    });
}
