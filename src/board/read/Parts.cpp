#include "board/read/PartsDetail.h"
#include "doc/Archive.h"

#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <cctype>
#include <nlohmann/json.hpp>

namespace bl::board::read {
namespace {
using namespace detail;
constexpr qint64 limit = 128 * 1024 * 1024;

bool modelFile(const QString& path) {
    const auto ext = QFileInfo(path).suffix().toLower();
    return ext == "step" || ext == "stp";
}

void notes(Imported& p, const E& root, const QByteArray& bytes) {
    auto& fields = p.whole.part.fields;
    if (!is(root, "symbol"))
        for (const auto& e : root.children)
            if (is(e, "license") || is(e, "licence") || is(e, "source") || is(e, "copyright"))
                fields.append({QString::fromStdString(e.value), word(e)});
    QStringList lines;
    for (auto line : QString::fromUtf8(bytes).split('\n')) {
        line = line.trimmed();
        if (line.startsWith('#') || line.startsWith(';'))
            lines << line.mid(1).trimmed();
    }
    if (!lines.empty())
        fields.append({QObject::tr("File notes"), lines.join('\n')});
}

// Downloads often hold one part in the formats of several programs, with the same endings for some of them.
bool bracketed(const QByteArray& bytes) {
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        if (bytes[i] == ';' || bytes[i] == '#') {
            i = bytes.indexOf('\n', i);
            if (i < 0)
                return false;
        } else if (!std::isspace(static_cast<unsigned char>(bytes[i])))
            return bytes[i] == '(' || bytes.sliced(i).startsWith("\xEF\xBB\xBF(");
    }
    return false;
}

void check(Imported& p) {
    p.omitted.removeDuplicates();
    auto& w = p.whole;
    QList<Field> fields;
    for (const Field& f : std::as_const(w.part.fields))
        if (!f.value.trimmed().isEmpty() && !fields.contains(f))
            fields << f;
    w.part.fields = fields;
    partFrom(toJson(w.part));
    if (w.symbol)
        electrical::symbolFrom(electrical::toJson(*w.symbol));
    for (auto& fp : std::as_const(w.footprints))
        footprintFrom(toJson(*fp));
}
} // namespace

drawing::Curve2 detail::arc(const E& e, bool flip) {
    const auto c = readCurve(e);
    auto mapped = [&](Point p) {
        if (std::abs(p.x) > planar::kLimit || std::abs(p.y) > planar::kLimit)
            throw Error(e.where, "Arc outside the drawing.");
        return Point{p.x, flip ? -p.y : p.y};
    };
    board::Track track;
    track.from = mapped(c.start);
    track.to = mapped(c.end);
    track.over = mapped(c.mid.value());
    auto bend = bendOf(track);
    if (!bend)
        throw Error(e.where, "Check the three points of the arc.");
    const auto v = paper((bend->sweep < 0 ? track.to : track.from) - bend->centre);
    return drawing::Curve2::arc(paper(bend->centre), std::hypot(v.x, v.y), std::atan2(v.y, v.x),
                                std::abs(bend->sweep));
}

QStringList Imported::problems() const {
    auto result = faultsOf(whole);
    if (whole.symbol)
        result += electrical::faultsOf(*whole.symbol);
    for (const auto& fp : whole.footprints)
        result += faultsOf(*fp);
    return result;
}

bool libraryFile(const QString& path) {
    auto ext = QFileInfo(path).suffix().toLower();
    return ext.endsWith("_sym") || ext.endsWith("_mod") || ext == "sym" || ext == "mod";
}

QList<Imported> partsIn(const QMap<QString, QByteArray>& files) {
    QMap<QString, QByteArray> models;
    QList<Field> terms;
    QList<Candidate> symbols;
    QMap<QString, Imported> footprints;
    QMap<QString, QByteArray> sources; // of the footprints
    QStringList others;
    for (auto it = files.begin(); it != files.end(); ++it) {
        auto name = QFileInfo(it.key()).fileName();
        if (modelFile(name))
            models.insert(it.key(), it.value());
        else if (name.startsWith("license", Qt::CaseInsensitive) ||
                 name.startsWith("licence", Qt::CaseInsensitive) ||
                 name.startsWith("copying", Qt::CaseInsensitive) ||
                 name.startsWith("readme", Qt::CaseInsensitive))
            terms.append({name, QString::fromUtf8(it.value())});
    }
    for (auto it = files.begin(); it != files.end(); ++it) {
        if (modelFile(it.key()))
            continue;
        if (!bracketed(it.value())) {
            if (libraryFile(it.key()))
                others << QFileInfo(it.key()).fileName();
            continue;
        }
        if (!libraryFile(it.key()) &&
            !it.value().contains("_symbol_lib") && !it.value().contains("(symbol ") &&
            !it.value().contains("(module ") && !it.value().contains("(footprint "))
            continue;
        try {
            auto root = parse(it.value().toStdString());
            if (is(root, "footprint") || is(root, "module")) {
                auto p = detail::footprint(root, models);
                notes(p, root, it.value());
                auto name = p.whole.part.name;
                if (footprints.contains(name) && sources.value(name) == it.value())
                    continue; // the same file in two folders
                if (footprints.contains(name))
                    throw Error(root.where, "Two footprints have the same name. Open them separately.");
                footprints.insert(name, std::move(p));
                sources.insert(name, it.value());
            } else if (is(root, "symbol") || root.value.ends_with("_symbol_lib")) {
                auto set = detail::symbols(root);
                Imported common;
                notes(common, root, it.value());
                for (auto& s : set)
                    s.imported.whole.part.fields += common.whole.part.fields;
                symbols += set;
            } else if (libraryFile(it.key()))
                throw Error(root.where, "Expected a symbol library or footprint.");
        } catch (const std::exception& ex) {
            throw std::runtime_error((it.key() + ": " + QString::fromUtf8(ex.what())).toStdString());
        }
    }
    // Without an explicit model reference only suggest a one-to-one match.
    for (auto& p : footprints) {
        auto& w = p.whole;
        if (models.empty() || !w.models.empty() || !w.footprints.first()->body.name.isEmpty())
            continue;
        if (footprints.size() == 1 && models.size() == 1) {
            auto name = QFileInfo(models.firstKey()).fileName();
            w.part.footprints.first().model = name;
            w.models.insert(name, models.first());
            auto fp = std::make_shared<Footprint>(*w.footprints.first());
            fp->body.name = name;
            w.footprints[fp->name] = fp;
            p.omitted << QObject::tr("No model named. Check the STEP file and its position.");
        } else
            p.omitted << QObject::tr("No matching STEP file. Check the model name.");
    }
    QList<Imported> result;
    QSet<QString> used;
    for (auto& s : symbols) {
        auto& p = s.imported;
        auto& w = p.whole;
        QString name = s.footprint.section(':', -1);
        if (name.isEmpty()) {
            name = w.part.name;
            if (!footprints.contains(name) && footprints.size() == 1 && symbols.size() == 1) {
                name = footprints.firstKey();
                p.omitted << QObject::tr("No footprint named. Check the pairing with %1.").arg(name);
            }
        }
        if (footprints.contains(name)) {
            const auto& other = footprints.constFind(name).value();
            w.part.footprints = other.whole.part.footprints;
            w.footprints = other.whole.footprints;
            w.models = other.whole.models;
            w.part.fields += other.whole.part.fields;
            if (w.part.dataSheet.isEmpty())
                w.part.dataSheet = other.whole.part.dataSheet;
            p.omitted += other.omitted;
            used.insert(name);
        } else if (!s.footprint.isEmpty()) {
            p.omitted << QObject::tr("Footprint %1 was not supplied.").arg(s.footprint);
            w.part.fields.append({QObject::tr("Source footprint"), s.footprint});
        }
        result.append(p);
    }
    for (auto it = footprints.cbegin(); it != footprints.cend(); ++it)
        if (!used.contains(it.key()))
            result.append(it.value());
    if (result.empty() && !others.empty())
        throw Error({}, ("These are in a format that cannot be read: " + others.join(", ") + ".").toStdString());
    if (result.empty())
        throw Error(
            {}, "No symbols or footprints found. Select a library, a footprint or a ZIP containing them.");
    for (auto& p : result) {
        if (!others.empty())
            p.omitted << QObject::tr("Not read, as they are in another format: %1").arg(others.join(", "));
        p.whole.part.fields += terms;
        check(p);
    }
    return result;
}

QList<Imported> importParts(const QStringList& paths) {
    QMap<QString, QByteArray> files;
    qint64 left = limit;
    auto add = [&](QString name, const QByteArray& bytes) {
        if (bytes.size() > left)
            throw Error({}, "Too much data. Open smaller sets of files.");
        left -= bytes.size();
        files.insert(name.replace('\\', '/'), bytes);
    };
    for (const auto& path : paths) {
        if (QFileInfo(path).suffix().toLower() == "zip") {
            QString why;
            auto entries = doc::readArchive(path, &why, limit);
            if (!entries)
                throw std::runtime_error((why.isEmpty() ? QObject::tr("%1 is not a readable ZIP.").arg(QFileInfo(path).fileName()) : why).toStdString());
            for (const auto& [name, data] : *entries)
                add(path + "/" + name, data);
        } else {
            QFile f(path);
            if (!f.open(QFile::ReadOnly))
                throw std::runtime_error(f.errorString().toStdString());
            add(path, f.read(left + 1));
        }
    }
    return partsIn(files);
}
} // namespace bl::board::read
