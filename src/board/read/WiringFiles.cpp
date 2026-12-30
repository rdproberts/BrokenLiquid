#include "board/read/WiringFiles.h"

#include "board/read/Expression.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <algorithm>

namespace bl::board::read {
namespace {
using namespace electrical::exchange;
using E = Expression;
QString quoted(const QString& s) {
    auto a = QJsonDocument(QJsonArray{s}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(a.mid(1, a.size() - 2));
}
QString token(const QString& s) {
    return s.contains(' ') || s.contains('"') || s.contains('\\') ? quoted(s) : s;
}
QStringList fields(QString s) {
    QStringList words;
    while (!(s = s.trimmed()).isEmpty()) {
        if (s.startsWith('"')) {
            int i = 1;
            for (; i < s.size() && s[i] != '"'; ++i)
                if (s[i] == '\\')
                    ++i;
            if (i >= s.size())
                reject(QObject::tr("Close the quoted name."));
            auto a = QJsonDocument::fromJson(("[" + s.left(i + 1) + "]").toUtf8()).array();
            if (a.size() != 1)
                reject(QObject::tr("Check the quoted name."));
            words << a.at(0).toString();
            s.remove(0, i + 1);
        } else {
            int i = 0;
            while (i < s.size() && !s[i].isSpace())
                ++i;
            words << s.left(i);
            s.remove(0, i);
        }
    }
    return words;
}

struct NetReader {
    Input in;
    QSet<Terminal> used;
    void part(QString name, QString value) {
        if (name.trimmed().isEmpty() || in.devices.contains(name))
            reject(QObject::tr("Missing or repeated component reference %1.").arg(name));
        auto& d = in.devices[name];
        d.tag = name;
        d.partNumber = value;
    }
    void net(QString name) {
        if (name.trimmed().isEmpty() || in.nets.contains(name))
            reject(QObject::tr("Missing or repeated net name %1.").arg(name));
        in.nets.insert(name, {});
    }
    void attach(const QString& name, QString ref, QString pin, QString label = {}) {
        if (!in.devices.contains(ref) || pin.trimmed().isEmpty())
            reject(QObject::tr("Unknown component or missing pin on %1.").arg(name));
        Terminal end{ref, pin};
        if (used.contains(end))
            reject(QObject::tr("Pin %1.%2 occurs twice.").arg(ref, pin));
        used.insert(end);
        in.nets[name] << end;
        auto& p = in.devices[ref].pins.emplaceBack();
        p.number = pin;
        p.name = label;
    }
    void attach(const QString& name, const QString& address, QChar separator) {
        auto split = address.lastIndexOf(separator);
        while (split > 0 && !in.devices.contains(address.left(split)))
            split = address.lastIndexOf(separator, split - 1);
        if (split <= 0)
            reject(QObject::tr("Check the component and pin in %1.").arg(address));
        attach(name, address.left(split), address.mid(split + 1));
    }
    // The public intermediate netlist format uses the same component and node
    // names in the export tree. Read just the connectivity, without library files.
    void tree(const E& root) {
        in.format = "export";
        auto field = [](const E& e, std::string_view name) {
            for (auto& child : e.children)
                if (child.kind == E::List && child.value == name && !child.children.empty() &&
                    child.children.front().kind != E::List)
                    return QString::fromStdString(child.children.front().value);
            return QString{};
        };
        for (auto& group : root.children)
            if (group.value == "components")
                for (auto& c : group.children)
                    if (c.value == "comp")
                        part(field(c, "ref"), field(c, "value"));
        for (auto& group : root.children)
            if (group.value == "nets")
                for (auto& n : group.children)
                    if (n.value == "net") {
                        auto name = field(n, "name");
                        if (name.isEmpty() && !field(n, "code").isEmpty())
                            name = "N" + field(n, "code");
                        net(name);
                        for (auto& c : n.children)
                            if (c.value == "node")
                                attach(name, field(c, "ref"), field(c, "pin"), field(c, "pinfunction"));
                    }
    }
    // ASCII Layout Format, part list and signal sections.
    void stars(const QStringList& lines) {
        in.format = "signals";
        QString current;
        int section = 0;
        bool other = false; // in a section that says nothing of parts and nets
        for (auto line : lines) {
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith('!') || line.startsWith("*REMARK*") || section == 3)
                continue;
            if (line.startsWith('*')) { // words may follow, and a title come first
                static const QStringList order{"*PART*", "*NET*", "*END*"};
                const auto word = line.section(QRegularExpression("\\s"), 0, 0);
                if (const auto which = order.indexOf(word); which >= 0) {
                    if (which != section)
                        reject(QObject::tr("Unexpected netlist entry %1.").arg(line));
                    ++section;
                    other = false;
                } else if (word == "*SIGNAL*" && section == 2 && !other) {
                    const auto words = fields(line);
                    if (words.size() < 2)
                        reject(QObject::tr("Unexpected netlist entry %1.").arg(line));
                    current = words[1];
                    net(current);
                } else
                    other = true;
                continue;
            }
            if (other)
                continue;
            auto words = fields(line);
            if (section == 1 && words.size() >= 2)
                part(words.first(), words[1]);
            else if (section == 2 && !current.isEmpty())
                for (auto& address : words)
                    attach(current, address, '.');
            else
                reject(QObject::tr("Unexpected netlist entry %1.").arg(line));
        }
        if (section != 3)
            reject(QObject::tr("Missing end of the signal list."));
    }
    // Schematic User's Guide (2002), ASCII component and net blocks.
    void blocks(const QStringList& lines) {
        in.format = "blocks";
        qsizetype i = 0;
        while (i < lines.size()) {
            auto open = lines[i++].trimmed();
            if (open.isEmpty() || open.startsWith(';'))
                continue;
            if (open != "[" && open != "(")
                reject(QObject::tr("Expected a component or net block at line %1.").arg(i));
            auto close = open == "[" ? "]" : ")";
            QStringList block;
            while (i < lines.size() && lines[i].trimmed() != close)
                block << lines[i++].trimmed();
            if (i++ == lines.size() || block.size() < 2)
                reject(QObject::tr("Incomplete block near line %1.").arg(i));
            if (open == "[")
                part(block[0], block.size() > 2 && !block[2].isEmpty() ? block[2] : block[1]);
            else {
                net(block[0]);
                for (auto& address : block.sliced(1))
                    if (!address.isEmpty())
                        attach(block[0], address, '-');
            }
        }
    }
};

QByteArray netBytes(const electrical::Project& p, const QString& format) {
    bool tree = format == "export", blocks = format == "blocks";
    if (!tree && !blocks && format != "signals")
        reject(QObject::tr("Choose harness, yaml, export, signals or blocks."));
    QString out = tree ? "(export (version D)\n (components\n" : blocks ? "" : "*PART*\n";
    QMap<QString, const electrical::Device*> devices;
    for (auto& d : p.devices)
        devices[d.tag] = &d;
    if (devices.empty())
        reject(QObject::tr("A netlist needs components."));
    auto groups = electrical::signalsOf(p);
    QMap<int, QList<Terminal>> pins;
    for (auto* d : std::as_const(devices)) {
        auto name = d->tag, v = d->partNumber;
        if (tree)
            out += "  (comp (ref " + quoted(name) + ") (value " + quoted(v) + "))\n";
        else if (blocks)
            out += "[\n" + name + "\n\n" + v + "\n]\n";
        else
            out += token(name) + " " + (v.isEmpty() ? quoted(v) : token(v)) + "\n";
        for (auto& pin : d->pins)
            pins[groups.group.value(pin.id)] << Terminal{name, pin.number};
    }
    if (tree)
        out += " )\n (nets\n";
    else if (!blocks)
        out += "*NET*\n";
    QSet<QString> used;
    int number = 0;
    for (auto it = pins.cbegin(); it != pins.cend(); ++it) {
        ++number;
        auto name = groups.groups.at(it.key()).name;
        if (name.isEmpty())
            name = QString("N%1").arg(number);
        auto base = name;
        for (int i = 2; used.contains(name); ++i)
            name = base + "_" + QString::number(i);
        used.insert(name);
        if (tree)
            out += "  (net (code " + QString::number(number) + ") (name " + quoted(name) + ")\n";
        else if (blocks)
            out += "(\n" + name + "\n";
        else
            out += "*SIGNAL* " + token(name) + "\n";
        for (auto& [tag, pin] : *it) {
            if (tree)
                out += "   (node (ref " + quoted(tag) + ") (pin " + quoted(pin) + "))\n";
            else if (blocks)
                out += tag + "-" + pin + "\n";
            else
                out += token(tag + "." + pin) + "\n";
        }
        if (tree || blocks)
            out += tree ? "  )\n" : ")\n";
    }
    if (tree)
        out += " ))\n";
    else if (!blocks)
        out += "*END*\n";
    return out.toUtf8();
}
} // namespace

electrical::exchange::Input wiringInput(const QByteArray& bytes) {
    if (bytes.size() > 32 * 1024 * 1024 || bytes.contains('\0'))
        reject(QObject::tr("Choose a wiring file with text, up to 32 MB."));
    const bool utf8 = bytes.isValidUtf8(); // plain net lists are often older than that: a value is then "10\xB5F"
    auto text = (utf8 ? QString::fromUtf8(bytes) : QString::fromLatin1(bytes)).trimmed();
    if (!utf8 && !text.startsWith('[') && !text.startsWith('*') && !text.startsWith('!'))
        reject(QObject::tr("Save the wiring file as UTF-8."));
    if (text.startsWith("harness "))
        return textInput(text);
    if (text.isEmpty())
        reject(QObject::tr("The wiring file is empty."));
    NetReader reader;
    if (text.startsWith('(')) {
        auto root = parse(text.toStdString());
        if (root.value != "export")
            reject(QObject::tr("Expected an export netlist."));
        reader.tree(root);
    } else if (text.startsWith('[') || text.startsWith(';'))
        reader.blocks(text.split('\n'));
    else if (text.startsWith('!') || text.startsWith('*'))
        reader.stars(text.split('\n'));
    else
        return yamlInput(text);
    if (reader.in.devices.empty())
        reject(QObject::tr("The netlist has no components."));
    for (auto& net : std::as_const(reader.in.nets))
        if (net.empty())
            reject(QObject::tr("A net has no pins."));
    return reader.in;
}

electrical::exchange::Input openWiring(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        reject(file.errorString());
    return wiringInput(file.read(32 * 1024 * 1024 + 1));
}
QString wiringFormat(const QString& path) {
    auto ext = QFileInfo(path).suffix().toLower();
    if (ext == "yml")
        return "yaml";
    if (ext == "net")
        return "export";
    if (ext == "txt")
        return "harness";
    return ext;
}
QByteArray wiringBytes(const electrical::Project& p, const QString& format) {
    if (format == "harness")
        return harnessText(p);
    if (format == "yaml")
        return harnessYaml(p);
    return netBytes(p, format);
}
void writeWiring(const electrical::Project& p, const QString& path, QString format) {
    if (format.isEmpty())
        format = wiringFormat(path);
    auto bytes = wiringBytes(p, format);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit())
        reject(f.errorString());
}
} // namespace bl::board::read
