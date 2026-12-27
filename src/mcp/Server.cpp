#include "mcp/Server.h"

#include "bl/Version.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace bl::mcp {
namespace {

// The versions of the protocol this server speaks, newest first. A client asking for another one
// is answered with the newest, and decides itself whether to go on.
const char* const kVersions[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};

const char* const kInstructions = R"(BrokenLiquid is a parametric 3D CAD program: parts built from sketches and features, assemblies of parts, and drawings of both. You are working %1.

- Model with the `python` tool. It runs Python with `import brokenliquid as bl` done; the names you define stay for the next call, and the value of a last expression is printed.
- Read `api_reference` before you start (give it a word to get only the sections that mention it).
- Numbers are millimetres and degrees. Y is up. Sketch planes: "Front" is the XY plane (sketch x is X, y is Y; extrudes go along +Z), "Top" the XZ plane (its normal is +Y; sketch y is -Z), "Right" the YZ plane (its normal is +X; sketch x is -Z).
- Work in small steps and check each: `inspect` lists the documents, the features with their state and what is wrong with them, and the bodies with their volume and size. Compare them with what you expected. `picture` shows the model.
- What cannot be done raises bl.Error with the reason and changes nothing.
- Name features (name="Base") to find them again with part.feature(name). Change a size with part.set_value("Base.Depth", 25) instead of building again.
- Faces and edges are picked with filters (part.faces(normal="+Z"), feature.edges(parallel_to="Z")) or by a point (part.face_at((0, 0, 10))).
- Save with part.save(path). Give files as absolute paths: a relative path is taken from the folder BrokenLiquid works in (`inspect` says which), and that can change when the user opens files.)";

// Lists what is open, for the inspect tool.
const char* const kInspect = R"py(
def _bl_inspect():
    def n(v):
        return f"{v:.6g}"

    def box(b):
        (x0, y0, z0), (x1, y1, z1) = b
        return (f"{n(x1 - x0)} x {n(y1 - y0)} x {n(z1 - z0)} mm "
                f"(from {n(x0)}, {n(y0)}, {n(z0)} to {n(x1)}, {n(y1)}, {n(z1)})")

    def section(title, make):
        try:
            lines = list(make())
        except Exception as e:
            lines = [f"(could not be read: {e})"]
        if lines:
            print(f"  {title}:")
            for line in lines:
                print(f"    {line}")

    # The first `most` lines, and how many more there are and where.
    def some(lines, most, where):
        return lines if len(lines) <= most + 1 else lines[:most] + [f"... and {len(lines) - most} more: {where}"]

    import os
    import brokenliquid as bl
    print(f"Working folder (where relative paths start): {os.getcwd()}")
    documents = bl.documents()
    if not documents:
        print("No document is open: bl.new_part(), bl.new_assembly(), bl.new_drawing() or bl.open(path) makes one.")
        return
    active = bl.active()
    for d in documents:
        kind = type(d).__name__
        same = active is not None and d.title == active.title and d.path == active.path
        print(f"{kind} \"{d.title}\"{' (active)' if same else ''}: "
              f"{d.path or 'not saved yet'}{', changed since saved' if d.modified else ''}; shows {d.units}")
        if d.changed_on_disk:
            print("  Its file was changed by something else since it was opened or saved here: save() will not write over "
                  "it. Save under another name, compare the two (bl.open() of a copy), or save(replace=True).")
        if kind == "Part":
            section("Features", lambda: (
                f"{f.name} ({f.type}): {f.state}" + (f" - {f.message}" if f.message else "") for f in d.features))
            section("Bodies", lambda: (
                f"{b.name}: {n(b.volume)} mm3, {box(b.bounds)}" + ("" if b.visible else ", hidden") for b in d.bodies))
            section("Values", lambda: some([f"{k} = {n(v)}" for k, v in d.values.items()], 200,
                                           "part.values has all of them, part.values[name] one"))
            section("Equations", lambda: (f"{k} = {v}" for k, v in d.equations.items()))
            section("Material", lambda: [str(d.material)] if d.material else [])
            section("Errors", lambda: d.errors)
        elif kind == "Assembly":
            section("Components", lambda: (
                f"{c.name}: {c.path}; " + ("fixed" if c.fixed else f"{c.freedom} ways to move")
                + (", suppressed" if c.suppressed else "") + (f" - {c.message}" if c.message else "")
                for c in d.components))
            section("Mates", lambda: (
                f"{m.name} ({m.type}): {m.state}" + (f" - {m.message}" if m.message else "") for m in d.mates))
        elif kind == "Drawing":
            section("Sheets", lambda: [", ".join(d.sheets) + f"; showing {d.sheet} at {d.scale}"])
            section("Views", lambda: (
                f"{v.name}: scale {n(v.scale)}" + (f" - {v.message}" if v.message else "") for v in d.views))
            section("Not dimensioned yet", lambda: d.missing_dimensions)


_bl_inspect()
)py";

QJsonObject schema(const QJsonObject& properties, const QStringList& required = {}) {
    QJsonObject s{{"type", "object"}, {"properties", properties}, {"additionalProperties", false}};
    if (!required.isEmpty()) {
        s.insert("required", QJsonArray::fromStringList(required));
    }
    return s;
}

QJsonObject tool(const char* name, const char* title, const char* description, const QJsonObject& input, bool readOnly) {
    return QJsonObject{
        {"name", name},
        {"title", title},
        {"description", description},
        {"inputSchema", input},
        {"annotations", QJsonObject{{"readOnlyHint", readOnly}, {"destructiveHint", false}, {"openWorldHint", false}}},
    };
}

QByteArray line(const QJsonObject& message) { return QJsonDocument(message).toJson(QJsonDocument::Compact); }

QByteArray answer(const QJsonValue& id, const QJsonObject& result) {
    return line(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}});
}

QByteArray failure(const QJsonValue& id, int code, const QString& message) {
    return line(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", code}, {"message", message}}}});
}

constexpr qsizetype kLeftOutRoom = 120; // for the line that says so

QString shortened(const QString& text) {
    if (text.size() <= kLongestText + kLeftOutRoom) {
        return text; // also one shortened already, which says how much is missing
    }
    Printed kept;
    kept.add(text);
    return kept.text();
}

QJsonObject result(const Reply& reply) {
    QJsonArray content;
    if (!reply.png.isEmpty()) {
        content.append(QJsonObject{{"type", "image"}, {"data", QString::fromLatin1(reply.png.toBase64())}, {"mimeType", "image/png"}});
    }
    if (!reply.text.isEmpty() || content.isEmpty()) {
        content.append(QJsonObject{{"type", "text"}, {"text", reply.text.isEmpty() ? QStringLiteral("(nothing printed)") : shortened(reply.text)}});
    }
    QJsonObject r{{"content", content}};
    if (reply.error) {
        r.insert("isError", true);
    }
    return r;
}

} // namespace

void Printed::add(const QString& text) {
    constexpr qsizetype half = kLongestText / 2;
    const qsizetype first = std::min(text.size(), half - m_start.size());
    m_start += QStringView(text).left(first);
    m_end += QStringView(text).mid(first);
    if (m_end.size() > 4 * half) { // not at every line
        m_left += m_end.size() - half;
        m_end = m_end.right(half);
    }
}

QString Printed::text() const {
    constexpr qsizetype half = kLongestText / 2;
    const qsizetype left = m_left + std::max<qsizetype>(0, m_end.size() - half);
    return left == 0 ? m_start + m_end
                     : m_start + QStringLiteral("\n... (%1 characters left out; print less at a time to see them) ...\n").arg(left) + m_end.right(half);
}

Server::Server(Backend& backend, QString reference) : m_backend(backend), m_reference(std::move(reference)) {}

QJsonObject Server::toolList() {
    const QJsonArray views{"iso", "front", "back", "top", "bottom", "left", "right"};
    return QJsonObject{{"tools", QJsonArray{
        tool("python", "Run Python",
             "Runs Python in BrokenLiquid, with `import brokenliquid as bl` done. Names defined stay for the next call; "
             "the value of a last expression is printed. Gives back what it printed, and the traceback if it failed. "
             "Read api_reference first.",
             schema(QJsonObject{{"code", QJsonObject{{"type", "string"}, {"description", "The Python to run."}}}}, {"code"}),
             false),
        tool("inspect", "Inspect the model",
             "Lists the open documents: of a part its features with their state and what is wrong with them, its bodies "
             "with volume and size, its values and equations; of an assembly its components and mates; of a drawing its "
             "sheets and views.",
             schema({}), true),
        tool("api_reference", "Python reference",
             "The reference of BrokenLiquid's Python module: what each function, class and property does. With `search`, "
             "only the sections that mention it.",
             schema(QJsonObject{{"search", QJsonObject{{"type", "string"}, {"description", "A word, such as fillet or Sketch."}}}}),
             true),
        tool("picture", "Look at the model",
             "A picture of the active document, as a PNG. An assembly is shown as the window shows it: in its exploded "
             "view, when one is shown, with the explode lines.",
             schema(QJsonObject{
                 {"view", QJsonObject{{"type", "string"}, {"enum", views}, {"description", "Where it is seen from (iso by default)."}}},
                 {"size", QJsonObject{{"type", "integer"}, {"minimum", 200}, {"maximum", 1200}, {"description", "Width in pixels (800 by default)."}}},
                 {"fit", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"auto", "keep"}},
                                     {"description", "auto (the default) fits the model into the picture; keep frames it as the "
                                                     "last picture of this document was, so that pictures before and after a "
                                                     "change can be compared."}}},
             }),
             true),
    }}};
}

QString Server::referenceFor(const QString& reference, const QString& word) {
    if (word.trimmed().isEmpty()) {
        return reference;
    }
    // Sections start at headings; a match in one gives the whole section, under its heading.
    static const QRegularExpression heading(QStringLiteral("^#{2,3} "), QRegularExpression::MultilineOption);
    QStringList found;
    qsizetype start = 0;
    const auto take = [&](qsizetype end) {
        const QString part = reference.mid(start, end - start).trimmed();
        if (part.contains(word.trimmed(), Qt::CaseInsensitive)) {
            found.append(part);
        }
    };
    for (QRegularExpressionMatchIterator it = heading.globalMatch(reference); it.hasNext();) {
        const qsizetype at = it.next().capturedStart();
        if (at > start) {
            take(at);
        }
        start = at;
    }
    take(reference.size());
    return found.isEmpty() ? QStringLiteral("Nothing in the reference mentions \"%1\".").arg(word.trimmed()) : found.join(QStringLiteral("\n\n"));
}

QString Server::instructions() const { return QString::fromUtf8(kInstructions).arg(m_backend.where()); }

QJsonObject Server::callTool(const QString& name, const QJsonObject& arguments) {
    if (name == QLatin1String("python")) {
        const QJsonValue code = arguments.value("code");
        if (!code.isString()) {
            return result(Reply{QStringLiteral("`code` is needed: the Python to run, as text."), true, {}});
        }
        return result(m_backend.python(code.toString()));
    }
    if (name == QLatin1String("inspect")) {
        // In a namespace of its own: names of the assistant's session (type, len, ...) do not get in its way, nor its in theirs.
        const QByteArray code = QJsonDocument(QJsonArray{QString::fromUtf8(kInspect)}).toJson(QJsonDocument::Compact);
        return result(m_backend.python(QStringLiteral("import builtins as _bl_builtins\n"
                                                      "_bl_builtins.exec(%1[0], {\"__name__\": \"inspect\", \"__builtins__\": _bl_builtins})\n"
                                                      "del _bl_builtins")
                                           .arg(QString::fromUtf8(code))));
    }
    if (name == QLatin1String("api_reference")) {
        if (m_reference.isEmpty()) {
            return result(Reply{QStringLiteral("The reference is missing from this installation."), true, {}});
        }
        return result(Reply{referenceFor(m_reference, arguments.value("search").toString()), false, {}});
    }
    if (name != QLatin1String("picture")) return result({QStringLiteral("Unknown tool."), true, {}});
    const auto wrong = [&arguments](const char* what, QJsonValue::Type type) {
        const QJsonValue v = arguments.value(QLatin1String(what));
        return !v.isUndefined() && !v.isNull() && v.type() != type;
    };
    if (wrong("view", QJsonValue::String) || wrong("fit", QJsonValue::String)) {
        return result(Reply{QStringLiteral("`view` and `fit` are texts."), true, {}});
    }
    const double size = arguments.value("size").toDouble(800.0);
    if (wrong("size", QJsonValue::Double) || !(size >= 200.0 && size <= 1200.0) || size != std::floor(size)) {
        return result(Reply{QStringLiteral("`size` is a whole number of pixels, 200 to 1200."), true, {}});
    }
    const QString view = arguments.value("view").toString(QStringLiteral("iso"));
    static const QStringList views{"iso", "front", "back", "top", "bottom", "left", "right"};
    if (!views.contains(view)) {
        return result(Reply{QStringLiteral("`view` is one of: %1.").arg(views.join(QStringLiteral(", "))), true, {}});
    }
    const QString fit = arguments.value("fit").toString(QStringLiteral("auto"));
    if (fit != QLatin1String("auto") && fit != QLatin1String("keep")) {
        return result(Reply{QStringLiteral("`fit` is auto or keep."), true, {}});
    }
    return result(m_backend.picture(view, static_cast<int>(size), fit == QLatin1String("keep")));
}

QByteArray Server::handle(const QByteArray& message) {
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(message, &parse);
    if (parse.error != QJsonParseError::NoError) {
        return failure(QJsonValue::Null, -32700, QStringLiteral("Parse error: %1").arg(parse.errorString()));
    }
    if (!document.isObject()) {
        return failure(QJsonValue::Null, -32600, QStringLiteral("Invalid request: one JSON-RPC message per line"));
    }
    const QJsonObject m = document.object();
    const QString method = m.value("method").toString();
    if (!m.contains("id") || method.isEmpty()) {
        return {}; // a notification (initialized, cancelled), or an answer to a request this server never makes
    }
    const QJsonValue id = m.value("id");
    const QJsonObject params = m.value("params").toObject();
    if (method == QLatin1String("initialize")) {
        const QString asked = params.value("protocolVersion").toString();
        QString version = QString::fromLatin1(kVersions[0]);
        for (const char* v : kVersions) {
            if (asked == QLatin1String(v)) {
                version = asked;
            }
        }
        return answer(id, QJsonObject{
            {"protocolVersion", version},
            {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", false}}}}},
            {"serverInfo", QJsonObject{{"name", "brokenliquid"}, {"title", "BrokenLiquid"}, {"version", QString::fromLatin1(kVersion)}}},
            {"instructions", instructions()},
        });
    }
    if (method == QLatin1String("ping")) {
        return answer(id, {});
    }
    if (method == QLatin1String("tools/list")) {
        return answer(id, toolList());
    }
    if (method == QLatin1String("tools/call")) {
        const QString name = params.value("name").toString();
        static const QStringList known{"python", "inspect", "api_reference", "picture"};
        if (!known.contains(name)) {
            return failure(id, -32602, QStringLiteral("Unknown tool: %1").arg(name));
        }
        return answer(id, callTool(name, params.value("arguments").toObject()));
    }
    return failure(id, -32601, QStringLiteral("Method not found: %1").arg(method));
}

bool Server::handleAtOnce(const QByteArray& message, const QByteArray& running, std::deque<QByteArray>& waiting, QByteArray* reply) {
    const QJsonObject m = QJsonDocument::fromJson(message).object();
    const QString method = m.value("method").toString();
    if (method == QLatin1String("ping") && m.contains("id")) {
        *reply = answer(m.value("id"), {});
        return true;
    }
    if (method == QLatin1String("notifications/cancelled")) {
        const QJsonValue id = m.value("params").toObject().value("requestId");
        const auto isIt = [&id](const QByteArray& other) {
            return !other.isEmpty() && !id.isUndefined() && QJsonDocument::fromJson(other).object().value("id") == id;
        };
        if (isIt(running)) {
            m_backend.setInterrupted(true);
        }
        std::erase_if(waiting, isIt);
        return true;
    }
    return false;
}

} // namespace bl::mcp
