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

// Lists what is open, for the inspect tool. `asked`: the arguments.
const char* const kInspect = R"py(
def _bl_inspect(asked):
    import os
    import brokenliquid as bl

    first, count, find = asked.get("from", 1), asked.get("count", 200), asked.get("find", "").strip().lower()

    def n(v):
        return f"{v:.6g}"

    def many(count, one, more=None):
        return f"{count} {one if count == 1 else more or one + 's'}"

    def at(p):
        return "(" + ", ".join(n(round(v, 9)) for v in p) + ")"

    def box(b):
        (x0, y0, z0), (x1, y1, z1) = b
        return (f"{n(x1 - x0)} x {n(y1 - y0)} x {n(z1 - z0)} mm "
                f"(from {n(x0)}, {n(y0)}, {n(z0)} to {n(x1)}, {n(y1)}, {n(z1)})")

    # A list: what `find` picks of it, from `first` on, with how many there are.
    def section(title, make, note=""):
        try:
            lines = list(make())
        except Exception as e:
            lines = [f"(could not be read: {e})"]
        if not lines:
            return
        found = [line for line in lines if find in line.lower()] if find else lines
        shown = found[first - 1:first - 1 + count]
        notes = [note] if note else []
        if find:
            notes.append(f"{len(found)} of {len(lines)} have \"{find}\"")
        if len(shown) < len(found):
            notes.append(f"{first} to {first + len(shown) - 1} of {len(found)}" if shown else f"{len(found)}, none from {first} on")
        if find and not found:
            return
        print(f"  {title}{' (' + '; '.join(notes) + ')' if notes else ''}:")
        for line in shown:
            print(f"    {line}")
        if first - 1 + len(shown) < len(found):
            print(f"    ... and {len(found) - first + 1 - len(shown)} more: inspect with from={first + len(shown)}")

    def beside(document, path):  # as short as it can be told
        folder = os.path.dirname(document.path) if document.path else ""
        inside = folder and os.path.normcase(path).startswith(os.path.normcase(folder) + os.sep)
        return path[len(folder) + 1:] if inside else path

    documents = bl.documents()
    try:
        folder = os.getcwd()
    except OSError:  # deleted, which some systems allow
        folder = "none, the one there was is gone: give whole paths"
    print(f"Working folder (where relative paths start): {folder}")
    if not documents:
        print("No document is open: bl.new_part(), bl.new_assembly(), bl.new_drawing(), bl.new_board() or bl.open(path) makes one.")
        return
    active = bl.active()
    if name := asked.get("document", "").strip():
        def called(d):
            file = os.path.basename(d.path or "")
            same = d.path and os.path.normcase(os.path.abspath(name)) == os.path.normcase(d.path)
            return same or name.lower() in (d.title.lower(), file.lower(), os.path.splitext(file)[0].lower())
        chosen = [d for d in documents if called(d)]
        if not chosen:
            raise SystemExit(f"No open document is called {name}. Open: {', '.join(d.title for d in documents)}.")
        documents = chosen
    for d in documents:
        kind = d._type_name
        print(f"{kind} \"{d.title}\"{' (active)' if d == active else ''}: "
              f"{d.path or 'not saved yet'}{', changed since saved' if d.modified else ''}; shows {d.units}")
        if d.changed_on_disk:
            print("  Its file was changed by something else since it was opened or saved here: save() will not write over "
                  "it. Save under another name, compare the two (bl.open() of a copy), or save(replace=True).")
        def on_board(owner, p):
            pins = ", ".join(f"{number}={net}" for number, net in p["pins"] if net)
            return f"{owner} / {p['reference']} {p['value']} ({p['kind']})" + (f": {pins}" if pins else "")
        if isinstance(d, bl.Part):
            section("Board parts and nets", lambda: (on_board(f.name, p) for f in d.features if f.type == "board"
                                                   for p in f.board_parts))
            section("Features", lambda: (
                f"{f.name} ({f.type}): {f.state}" + (f" - {f.message}" if f.message else "") for f in d.features))
            section("Routes", lambda: (
                f"{f.name}: {n(f.route_length)} mm, {', '.join(f.route_wires)}"
                + f", wire {n(f.length)} mm, cut {n(f.cut_length)} mm"
                + (f", tightest {n(f.tightest)} mm" if f.tightest is not None else ", straight")
                + (", wire data out of date" if f.route_stale else "")
                for f in d.features if f.type == "route" and f.route_length is not None))
            def branches():
                return (f for f in d.features if f.type == "route" and f.route_length is not None
                        and len(f.route_segments) > 1)
            section("Harness segments", lambda: (
                f"{f.name} S{i+1}: {n(s['diameter'])} mm diameter, {n(s['length'])} mm long, "
                + ", ".join(f"W{j+1}" for j in s["wires"])
                for f in branches() for i, s in enumerate(f.route_segments)))
            section("Harness paths", lambda: (
                f"{f.name} W{i+1} {w['name']}: {n(w['length'])} mm, offset up to {n(w['offset_error'])} mm, "
                + " / ".join(f"S{j+1}" for j in w["segments"])
                for f in branches() for i, w in enumerate(f.wire_paths)))
            section("Splices", lambda: (
                f"{f.name} {p['splice']} at {at(p['point'])}, {n(p['length'])} mm"
                for f in branches() for p in f.route_nodes if p["kind"] == "splice"))
            section("Bodies", lambda: (
                f"{b.name}: {n(b.volume)} mm3, {box(b.bounds)}" + ("" if b.visible else ", hidden") for b in d.bodies))
            section("Connection points", lambda: (
                f"{c.name}: at {at(c.position)}, wires {'both ways along' if c.kind == 'clip' else 'leave along'} {at(c.direction)}"
                + (f", {many(len(c.pins), 'pin')} {c.pins[0].number} to {c.pins[-1].number}" if len(c.pins) > 1 else "")
                + (f", holds {n(c.largest)} mm" if c.largest else "")
                + "".join(f", {p.number}={p.name or p.signal}" for p in c.pins if p.name or p.signal) for c in d.connections))
            section("Values", lambda: (f"{k} = {n(v)}" for k, v in d.values.items()))
            section("Equations", lambda: (f"{k} = {v}" for k, v in d.equations.items()))
            if len(d.configurations) > 1:
                section("Configurations", lambda: (
                    name + (" (active)" if name == d.active_configuration else "") + (": " if cells else "")
                    + ", ".join(f"{k} = {v}" for k, v in cells.items()) for name, cells in d.configurations.items()))
            section("Material", lambda: [str(d.material)] if d.material else [])
            section("Errors", lambda: d.errors)
        elif isinstance(d, bl.Assembly):
            weights = {}  # of each part and configuration

            def component(c):
                key = c.path, c.shown_configuration
                if key not in weights:
                    weights[key] = c.mass
                words = [f"{c.name}: {beside(d, c.path)}"]
                overrides = c.overrides
                if c.configuration or overrides:
                    words.append(f"configuration {c.shown_configuration}"
                                 + (f" ({', '.join(f'{k} = {v}' for k, v in overrides.items())})" if overrides else ""))
                words.append(", ".join(filter(None, [c.material, f"{n(weights[key])} g" if weights[key] else ""])))
                words.append("suppressed" if c.suppressed else "fixed" if c.fixed else many(c.freedom, "way") + " to move")
                words.append("hidden" if c.hidden else "")
                return "; ".join(filter(None, words)) + (f" - {c.message}" if c.message else "")

            components = d.components
            states = [many(len({c.path for c in components}), "file")]
            for word, has in (("fixed", lambda c: c.fixed), ("hidden", lambda c: c.hidden), ("suppressed", lambda c: c.suppressed),
                              ("with a message", lambda c: c.message)):
                if some := sum(1 for c in components if has(c)):
                    states.append(f"{some} {word}")
            section(f"{many(len(components), 'component')} of {', '.join(states)}", lambda: map(component, components))

            section("Board parts and nets", lambda: (on_board(c.name, p) for c in components for p in c.board_parts))

            def supplies():
                for row in d.bom(weigh=False):
                    if row["unit"] == "mm":
                        same = {}
                        for value in map(n, row["cuts"]):
                            same[value] = same.get(value, 0) + 1
                        cuts = ", ".join(f"{k} x {value}" if k > 1 else value for value, k in same.items())
                        amount = f"{n(row['quantity'])} mm (cuts in mm: {cuts})"
                    elif not row["path"]:
                        amount = many(row["quantity"], "piece")
                    else:
                        continue
                    name = " ".join(dict.fromkeys(filter(None, [row["part_number"], row["description"]])))
                    yield f"{name}: {amount}" + (f" - {row['note']}" if row["note"] else "")

            section("Stock and supplies", supplies)
            section("Mates", lambda: (
                f"{m.name} ({m.type}): {m.state}" + (f" - {m.message}" if m.message else "") for m in d.mates))

            def study(s):
                text = f"{s.name}: {n(s.seconds)} s, {n(s.fps)} frames a second, {many(len(s.motors), 'motor')}"
                if not s.recorded:
                    return text + "; not run yet"
                contacts = len(s.contacts)
                return (text + f"; {many(len(s.times), 'frame')} recorded"
                        + (f", {contacts} with contact" if s.contact_components or contacts else "")
                        + (", out of date: the assembly changed since, run it again" if s.out_of_date else "")
                        + (f" - {s.stopped}" if s.stopped else "") + (f" - {s.notes}" if s.notes else ""))

            section("Motion studies", lambda: map(study, d.motion_studies))
        elif isinstance(d, bl.Drawing):
            section("Sheets", lambda: [", ".join(d.sheets) + f"; showing {d.sheet} at {d.scale}"])
            section("Views", lambda: (
                f"{v.name}: scale {n(v.scale)}" + (f" - {v.message}" if v.message else "") for v in d.views))
            section("Not dimensioned yet", lambda: d.missing_dimensions)
        elif isinstance(d, bl.Electrical):
            if d.assembly_path:
                section("Assembly", lambda: [d.assembly_problem or d.assembly_path])
            tags = {x["id"]: x["tag"] for x in d.devices}
            pins = {p["id"]: tags[p["device"]] + " pin " + p["number"] for p in d.pins}
            splices = {s["id"]: "splice " + s["tag"] for s in d.splices}
            def terminal(key):
                return pins.get(key) or splices.get(key, key) if key else "open"
            section("Devices", lambda: (x["tag"] + " " + x["part_number"] for x in d.devices))
            section("Pins", lambda: (pins[p["id"]] + " " + p["name"] + " " + p["kind"] for p in d.pins))
            section("Wires", lambda: (w["number"] + ": " + terminal(w["from"]) + " to " + terminal(w["to"]) for w in d.wires))
            section("Signals", lambda: (s["name"] + ": " + ", ".join(terminal(k) for k in s["pins"] + s["splices"])
                                        for s in d.signals))
        elif isinstance(d, bl.Board):
            section("Pages", lambda: (p.name for p in d.pages))
            section("Components", lambda: (
                f"{c.reference}: " + ", ".join(filter(None, [c.value, c.part_number, f"symbol {c.symbol}",
                                                              f"footprint {c.footprint}" if c.footprint else "",
                                                              "not fitted" if c.do_not_fit else ""])) for c in d.components))
            section("Nets", lambda: (f"{net.name}: " + ", ".join(f"{part} pin {pin}" for part, pin in net.pins) for net in d.nets))
            section("On the board", lambda: (
                f"{p.reference}: at ({n(p.at[0])}, {n(p.at[1])}), {n(p.angle)} degrees, {p.side}" for p in d.placements))
            section("Not on the board yet", lambda: d.waiting)
            section("The layout differs from the circuit, see update_from_schematic()", lambda: (x.text for x in d.compare_with_schematic()))
            section("Copper", lambda: [", ".join(d.copper_layers) + f"; {n(d.thickness)} mm thick; "
                                       f"{len(d.tracks)} tracks, {len(d.vias)} vias, {len(d.areas)} areas"])
            section("Copper areas to be filled with fill_copper()", lambda: (
                f"{a.net or 'no net'} on {a.layer}" for a in d.areas if not a.filled))
            section("Not joined yet", lambda: (
                f"{o.net}: ({n(o.start[0])}, {n(o.start[1])}) to ({n(o.end[0])}, {n(o.end[1])})" for o in d.open_connections))
            section("Pins with nothing on them", lambda: (f"{part} pin {pin}" for part, pin in d.open_pins))
            section("Problems", lambda: d.problems)
        if hasattr(d, "files"):

            def attention():
                for f in d.files():
                    if f["missing"]:
                        yield f"{f['path']}: is not there"
                    elif f["unsaved"]:
                        yield (f"{f['path']}: is open here with changes that are not saved; "
                               + ("it is shown with them, and its file is older" if f["shown"] == "edited"
                                  else f"it is shown as it was saved: save it and {d.title} follows"))
                    elif f["instead"]:
                        yield f"{f['path']}: {f['instead']}"
                    elif f["outside"]:
                        yield f"{f['path']}: is outside the folder of {d.title} (package() makes a copy with every file in it)"

            section("Files to look at", attention)


_bl_inspect(asked)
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
             "sheets and views. Long lists come in parts.",
             schema(QJsonObject{
                 {"document", QJsonObject{{"type", "string"}, {"description", "Only this one: its title, file name or path."}}},
                 {"find", QJsonObject{{"type", "string"},
                                      {"description", "Only lines with this text: a name, a file, a configuration, a material, "
                                                      "\"suppressed\", \"hidden\", \"error\" ..."}}},
                 {"from", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"description", "The first line of each list (1 by default)."}}},
                 {"count", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 1000}, {"description", "How many lines of each list (200 by default)."}}},
             }),
             true),
        tool("api_reference", "Python reference",
             "The reference of BrokenLiquid's Python module: what each function, class and property does. With `search`, "
             "only the sections that mention it.",
             schema(QJsonObject{{"search", QJsonObject{{"type", "string"}, {"description", "A word, such as fillet or Sketch."}}}}),
             true),
        tool("picture", "Look at the model",
             "A picture of a document, the active one unless another is named, as a PNG. An assembly is shown as the window shows it: in its exploded "
             "view, when one is shown, with the explode lines.",
             schema(QJsonObject{
                 {"document", QJsonObject{{"type", "string"}, {"description", "Which open document: its title, file name or path (the active one by default)."}}},
                 {"view", QJsonObject{{"type", "string"}, {"enum", views}, {"description", "Where it is seen from (iso by default)."}}},
                 {"size", QJsonObject{{"type", "integer"}, {"minimum", 200}, {"maximum", 1200}, {"description", "Width in pixels (800 by default)."}}},
                 {"fit", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"auto", "keep"}},
                                     {"description", "auto (the default) fits the model into the picture; keep frames it as the "
                                                     "last picture of this document was, so that pictures before and after a "
                                                     "change can be compared."}}},
                 {"quality", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"fine", "coarse"}},
                                         {"description", "coarse is a quick look at a large model (fine by default). A second "
                                                         "picture of the same model is quick either way."}}},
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
        for (const char* text : {"document", "find"}) {
            const QJsonValue v = arguments.value(QLatin1String(text));
            if (!v.isUndefined() && !v.isNull() && !v.isString()) {
                return result(Reply{QStringLiteral("`document` and `find` are texts."), true, {}});
            }
        }
        QJsonObject asked;
        for (const auto& [name, most] : {std::pair("from", 1e9), std::pair("count", 1000.0)}) {
            const QJsonValue v = arguments.value(QLatin1String(name));
            if (v.isUndefined() || v.isNull()) {
                continue;
            }
            const double number = v.toDouble(0.0);
            if (number < 1.0 || number > most || number != std::floor(number)) {
                return result(Reply{QStringLiteral("`from` is a whole number from 1, `count` one from 1 to 1000."), true, {}});
            }
            asked.insert(QLatin1String(name), number);
        }
        asked.insert("find", arguments.value("find").toString());
        asked.insert("document", arguments.value("document").toString());
        const QByteArray code = QJsonDocument(QJsonArray{QString::fromUtf8(kInspect), QString::fromUtf8(QJsonDocument(asked).toJson(QJsonDocument::Compact))})
                                    .toJson(QJsonDocument::Compact);
        return result(m_backend.python(QStringLiteral("import builtins as _bl_builtins, json as _bl_json\n"
                                                      "_bl_builtins.exec(%1[0], {\"__name__\": \"inspect\", \"__builtins__\": _bl_builtins, "
                                                      "\"asked\": _bl_json.loads(%1[1])})\n"
                                                      "del _bl_builtins, _bl_json")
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
    if (wrong("view", QJsonValue::String) || wrong("fit", QJsonValue::String) || wrong("document", QJsonValue::String) ||
        wrong("quality", QJsonValue::String)) {
        return result(Reply{QStringLiteral("`document`, `view`, `fit` and `quality` are texts."), true, {}});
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
    const QString quality = arguments.value("quality").toString(QStringLiteral("fine"));
    if (quality != QLatin1String("fine") && quality != QLatin1String("coarse")) {
        return result(Reply{QStringLiteral("`quality` is fine or coarse."), true, {}});
    }
    return result(m_backend.picture({view, static_cast<int>(size), fit == QLatin1String("keep"), quality == QLatin1String("coarse"),
                                     arguments.value("document").toString()}));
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
