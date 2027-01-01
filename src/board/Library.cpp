#include "board/Library.h"

#include "core/NameOrder.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include "electrical/Json.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <thread>

namespace bl::board {

using namespace electrical::files;

namespace {

constexpr int kLibrarySchema = 1;
constexpr const char* kSuffix = ".json";
const QUuid kProgram = QUuid::fromString(QStringLiteral("{7b1f7e0c-5b0e-4d0b-9a53-0d6f1c6f7a11}"));

[[noreturn]] void say(const QString& what) { refuse(text(what)); }

QByteArray contentOf(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        say(file.errorString());
    }
    return file.readAll();
}
json jsonIn(const QString& path) {
    try {
        return json::parse(contentOf(path).toStdString());
    } catch (const json::exception&) {
        refuse("it is not JSON");
    }
}
QString fileIn(const QString& folder, const char* kind, const QString& name) {
    return QStringLiteral("%1/%2/%3%4").arg(folder, QLatin1String(kind), fileNameOf(name), QLatin1String(kSuffix));
}
// Null when it is not there. Throws when it is, and cannot be read.
template <class T, class From> std::shared_ptr<const T> thingIn(const QString& folder, const char* kind, const QString& name, const From& from) {
    const QString path = fileIn(folder, kind, name);
    if (name.isEmpty() || !QFileInfo::exists(path)) {
        return nullptr;
    }
    auto thing = from(jsonIn(path));
    return thing.name == name ? std::make_shared<const T>(std::move(thing)) : nullptr;
}
std::shared_ptr<const electrical::Symbol> symbolIn(const QString& folder, const QString& name) {
    if (auto own = thingIn<electrical::Symbol>(folder, "symbols", name, electrical::symbolFrom)) {
        return own;
    }
    const electrical::Symbol* standard = electrical::standardSymbols().find(name);
    return standard ? std::make_shared<const electrical::Symbol>(*standard) : nullptr;
}
std::shared_ptr<const Footprint> footprintIn(const QString& folder, const QString& name) {
    return thingIn<Footprint>(folder, "footprints", name, [](const json& j) { return footprintFrom(j); });
}
// A model is a file beside the others. A library somebody sent must not name one elsewhere on this computer.
bool isPlainName(const QString& file) { return !file.isEmpty() && file == QFileInfo(file).fileName() && !file.contains(u'\\') && !file.contains(u':') && file != u".."; }
QString modelIn(const QString& folder, const QString& file) { return folder + QStringLiteral("/bodies/") + file; }

struct Head {
    QUuid id;
    QString name;
};
std::optional<Head> headOf(const QString& folder) { // none: it is no library yet
    const QString path = folder + QStringLiteral("/library.json");
    if (!QFileInfo::exists(path)) {
        return std::nullopt;
    }
    const json j = jsonIn(path);
    if (value<std::string>(j, "type", {}) != "library" || value(j, "schema", 0) > kLibrarySchema) {
        refuse(value(j, "schema", 0) > kLibrarySchema ? "the library was made by a newer BrokenLiquid" : "its library.json is something else");
    }
    return Head{id(j, "id"), string(j, "name")};
}

// Where a library that is not in `folder` any more went: near the last folder on the way there that is still there.
QString findAgain(const QString& folder, const QUuid& id) {
    if (id.isNull()) {
        return {};
    }
    QString from = folder;
    while (!QFileInfo(from).isDir()) {
        const QString up = QFileInfo(from).path();
        if (up == from || up.isEmpty() || up == u".") {
            return {};
        }
        from = up;
    }
    // Below the folder it was in, then below the one round that, but not on a whole drive.
    constexpr int deepest = 3, most = 1000;
    for (int round = 0; round < 3 && !QDir(from).isRoot(); ++round, from = QFileInfo(from).path()) {
        std::deque<std::pair<QString, int>> open{{from, 0}};
        for (int looked = 0; !open.empty() && looked < most; ++looked) {
            const auto [here, depth] = open.front();
            open.pop_front();
            try {
                if (const auto head = headOf(here); head && head->id == id) {
                    return here;
                }
            } catch (const std::exception&) { // something else with that name
            }
            if (depth < deepest) {
                for (const QString& name : QDir(here).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
                    open.emplace_back(here + u'/' + name, depth + 1);
                }
            }
        }
    }
    return {};
}

// --- what the search looks in --------------------------------------------------------------------------
// Words in small letters with a space on both sides, those of the name first.

const QRegularExpression& between() {
    static const QRegularExpression it(QStringLiteral("[\\s,;()/\"]+"));
    return it;
}
void addWords(QString& to, const QString& from) {
    for (const QString& word : from.toLower().split(between(), Qt::SkipEmptyParts)) {
        to += word + u' ';
        if (QString joined = word; joined.remove(u'-').remove(u'_') != word && !joined.isEmpty()) { // "soic8" is SOIC-8
            to += joined + u' ';
        }
    }
}
QString valueWord(Quantity quantity, double amount) {
    return QStringLiteral(" %1=%2 ").arg(static_cast<int>(quantity)).arg(amount, 0, 'g', 9);
}
QString anyValueWord(Quantity quantity) { return QStringLiteral(" %1=* ").arg(static_cast<int>(quantity)); }

} // namespace

Library::File Library::entryOf(std::shared_ptr<const LibraryPart> part) {
    File file;
    QString& all = file.text;
    all = u' ';
    addWords(all, part->name);
    all += u"\n ";
    for (const QString& s : {part->description, part->value, part->symbol}) {
        addWords(all, s);
    }
    const auto& spec = part->electrical;
    for (const auto& s : {spec.kind, spec.series, spec.matingNumber}) addWords(all, s);
    for (const auto& s : spec.wireSizes + spec.terminals + spec.accessories) addWords(all, s);
    for (const QString& s : part->words) {
        addWords(all, s);
    }
    for (const FootprintChoice& c : part->footprints) {
        addWords(all, c.footprint);
    }
    for (const MakerNumber& n : part->numbers) {
        addWords(all, n.maker);
        addWords(all, n.number);
    }
    for (const Field& f : part->fields) {
        addWords(all, f.name);
        addWords(all, f.value);
        if (f.value.contains(u' ')) { // "50 V", looked for as "50V"
            all += f.value.toLower().remove(u' ') + u' ';
        }
    }
    if (part->family != Quantity::None) {
        file.values = anyValueWord(part->family);
    } else if (!part->value.isEmpty()) {
        for (int i = 1; i < electrical::kQuantities; ++i) {
            const auto quantity = static_cast<Quantity>(i);
            if (const auto amount = electrical::amountOf(part->value, quantity)) {
                file.values += valueWord(quantity, *amount);
            }
        }
    }
    file.part = std::move(part);
    return file;
}

// --- one folder ----------------------------------------------------------------------------------------

void Library::sort() {
    QHash<QString, const File*> byName;
    std::vector<const File*> all;
    for (const auto& [name, file] : m_files) {
        if (!file.part) {
            m_faults << QStringLiteral("%1: %2").arg(name, file.fault);
        } else if (byName.contains(file.part->name)) {
            m_faults << QObject::tr("%1: another file has a component called %2 as well.").arg(name, file.part->name);
        } else {
            byName.insert(file.part->name, &file);
            all.push_back(&file);
        }
    }
    std::ranges::sort(all, [](const File* a, const File* b) { return compareNames(a->part->name, b->part->name) < 0; });
    m_entries = std::move(all);
    m_parts.reserve(m_entries.size());
    for (const File* file : m_entries) {
        m_parts.push_back(file->part);
    }
}

std::shared_ptr<const Library> Library::empty(const QString& folder, const QString& name) {
    auto library = std::make_shared<Library>();
    library->m_folder = folder;
    library->m_name = name;
    return library;
}

std::shared_ptr<const Library> Library::of(const QString& name, const std::vector<LibraryPart>& parts) {
    auto library = std::make_shared<Library>();
    library->m_name = name;
    library->m_id = QUuid::createUuid();
    for (const LibraryPart& part : parts) {
        library->m_files[part.name] = entryOf(std::make_shared<const LibraryPart>(part));
    }
    library->sort();
    return library;
}

std::shared_ptr<const Library> Library::read(const QString& folder, const QUuid& id, const std::shared_ptr<const Library>& before) {
    auto now = std::make_shared<Library>();
    now->m_folder = folder;
    now->m_id = id;
    now->m_name = before ? before->m_name : QFileInfo(folder).fileName();
    try {
        if (!QFileInfo(folder).isDir()) {
            const bool known = before && !before->m_problem.isEmpty(); // it was looked for already
            const QString found = known ? QString() : findAgain(folder, id);
            if (found.isEmpty()) {
                now->m_problem = QObject::tr("The folder is not there: %1").arg(QDir::toNativeSeparators(folder));
                return known ? before : now;
            }
            spdlog::info("library {} is now in {}", text(now->m_name), text(found));
            now->m_folder = found;
        }
        now->m_headTime = QFileInfo(now->m_folder + QStringLiteral("/library.json")).lastModified().toMSecsSinceEpoch();
        bool same = before && before->m_problem.isEmpty() && before->m_folder == now->m_folder && before->m_headTime == now->m_headTime;
        if (same) {
            now->m_id = before->m_id;
        } else if (const auto head = headOf(now->m_folder)) {
            now->m_id = head->id;
            now->m_name = head->name.isEmpty() ? QFileInfo(now->m_folder).fileName() : head->name;
        } else if (id.isNull()) { // somebody's folder that cannot be written: always the same id
            now->m_id = QUuid::createUuidV5(kProgram, now->m_folder);
        }

        std::vector<std::pair<QString, File*>> fresh;
        const QFileInfoList all = QDir(now->m_folder + QStringLiteral("/components")).entryInfoList({QStringLiteral("*.json")}, QDir::Files);
        for (const QFileInfo& info : all) {
            File file{.time = info.lastModified().toMSecsSinceEpoch(), .size = info.size()};
            const auto was = before ? before->m_files.find(info.fileName()) : std::map<QString, File>::const_iterator{};
            if (before && was != before->m_files.end() && was->second.time == file.time && was->second.size == file.size) {
                now->m_files.emplace(info.fileName(), was->second);
            } else {
                fresh.emplace_back(info.filePath(), &now->m_files.emplace(info.fileName(), file).first->second);
            }
        }
        same = same && fresh.empty() && before->m_files.size() == now->m_files.size();
        if (same) {
            return before;
        }
        std::atomic<std::size_t> next = 0;
        const auto work = [&] {
            for (std::size_t i = next++; i < fresh.size(); i = next++) {
                auto& [path, file] = fresh[i];
                const qint64 time = file->time, size = file->size;
                try {
                    *file = entryOf(std::make_shared<const LibraryPart>(partFrom(jsonIn(path))));
                } catch (const std::exception& e) {
                    file->fault = QString::fromUtf8(e.what());
                }
                file->time = time, file->size = size;
            }
        };
        std::vector<std::jthread> others; // most of the time goes into opening files
        for (std::size_t i = 1; i < std::min<std::size_t>(4, fresh.size() / 100); ++i) {
            others.emplace_back(work);
        }
        work();
        others.clear();
        now->sort();
        spdlog::info("library {}: {} components, {} files read", text(now->m_name), now->m_parts.size(), fresh.size());
    } catch (const std::exception& e) {
        now->m_files.clear();
        now->m_problem = QString::fromUtf8(e.what());
    }
    return now;
}

std::shared_ptr<const Library> Library::program() {
    static const std::shared_ptr<const Library> it = [] {
        auto library = std::make_shared<Library>();
        library->m_folder = QStringLiteral(":/electrical/library");
        library->m_name = QObject::tr("BrokenLiquid");
        library->m_id = kProgram;
        library->m_program = true;
        const QDir folder(library->m_folder + QStringLiteral("/components"));
        for (const QString& name : folder.entryList({QStringLiteral("*.json")}, QDir::Files)) {
            try {
                library->m_files[name] = entryOf(std::make_shared<const LibraryPart>(partFrom(jsonIn(folder.filePath(name)))));
            } catch (const std::exception& e) {
                library->m_files[name].fault = QString::fromUtf8(e.what());
            }
        }
        for (const QString& name : electrical::standardSymbols().names()) {
            const electrical::Symbol& symbol = *electrical::standardSymbols().find(name);
            if (!symbol.supply) {
                LibraryPart part{.name = symbol.title, .symbol = name, .words = symbol.words};
                part.words << name;
                library->m_files[QStringLiteral("symbols/") + name] = entryOf(std::make_shared<const LibraryPart>(std::move(part)));
            }
        }
        library->sort();
        for (const QString& fault : library->m_faults) {
            spdlog::error("the program's own library: {}", text(fault));
        }
        return library;
    }();
    return it;
}

// The stored lands can be smaller than the general rule allows, for example
// where the drawing sets a maximum pad length.
std::shared_ptr<const Footprint> starterFootprint(const Package& package) {
    auto result = footprintIn(Library::program()->folder(), package.name);
    if (!result) {
        say(QObject::tr("The starter footprint %1 is missing.").arg(package.name));
    }
    return result;
}

// Only the package is shared. In particular a regulator's pin map or another
// component's ordering code must never come along with its body.
WholePart withPackage(const electrical::Symbol& symbol, const Package& package) {
    WholePart whole;
    whole.symbol = std::make_shared<const electrical::Symbol>(symbol);
    auto& part = whole.part;
    part.name = part.symbol = part.value = symbol.name;
    part.description = symbol.title;
    part.footprints.append(FootprintChoice{.footprint = package.name, .package = package});
    whole.footprints.insert(package.name, starterFootprint(package));
    return whole;
}

QMap<QString, Package> starterPackages() {
    QMap<QString, Package> packages;
    for (const auto& part : Library::program()->parts()) {
        for (const auto& choice : part->footprints) {
            if (choice.package) {
                packages.insert(choice.package->name, *choice.package);
            }
        }
    }
    return packages;
}

std::shared_ptr<const LibraryPart> Library::find(const QString& name) const {
    const auto at = std::ranges::lower_bound(m_parts, name, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; }, &LibraryPart::name);
    return at != m_parts.end() && (*at)->name == name ? *at : nullptr;
}

WholePart Library::whole(const LibraryPart& part) const {
    WholePart whole{.part = part};
    whole.part.library = m_id;
    whole.part.original = part.name;
    const auto attempt = [&](const auto& read) {
        try {
            read();
        } catch (const std::exception& e) {
            spdlog::warn("library {}, {}: {}", text(m_name), text(part.name), e.what());
        }
    };
    if (!part.symbol.isEmpty()) {
        attempt([&] { whole.symbol = symbolIn(m_folder, part.symbol); });
    }
    for (const FootprintChoice& c : part.footprints) {
        attempt([&] {
            if (auto footprint = footprintIn(m_folder, c.footprint)) {
                whole.footprints.insert(c.footprint, std::move(footprint));
            }
        });
        if (isPlainName(c.model) && QFileInfo::exists(modelIn(m_folder, c.model))) {
            attempt([&] { whole.models.insert(c.model, contentOf(modelIn(m_folder, c.model))); });
        }
    }
    return whole;
}

// --- writing -------------------------------------------------------------------------------------------

QString fileNameOf(const QString& name) {
    QString out;
    for (const QChar c : name) {
        if (c < u' ' || QStringLiteral("\"*/:<>?\\|%").contains(c)) {
            out += QStringLiteral("%%1").arg(static_cast<int>(c.unicode()), 2, 16, QLatin1Char('0')).toUpper();
        } else {
            out += c;
        }
    }
    // Names Windows keeps for itself, and ends it drops.
    static const QRegularExpression kept(QStringLiteral("^(con|prn|aux|nul|com\\d|lpt\\d)(\\..*)?$"), QRegularExpression::CaseInsensitiveOption);
    if (kept.match(out).hasMatch() || out.startsWith(u'.')) {
        out.prepend(u'%');
    }
    return out;
}

namespace {

void write(const QString& path, const QByteArray& content) {
    if (QFile file(path); file.open(QIODevice::ReadOnly) && file.readAll() == content) {
        return;
    }
    if (!QDir().mkpath(QFileInfo(path).path())) {
        say(QObject::tr("The folder %1 cannot be made.").arg(QDir::toNativeSeparators(QFileInfo(path).path())));
    }
    // Without the old one beside it: such folders are shared, and often under version control.
    if (QSaveFile file(path); !file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit()) {
        say(QObject::tr("%1 cannot be written: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    }
}

QByteArray fileOfFootprint(const Footprint& footprint) {
    return QByteArray::fromStdString(inLines(toJson(footprint), {"schema", "name", "description", "pads", "prints"}));
}

} // namespace

QUuid makeLibrary(const QString& folder, const QString& name) {
    if (const auto head = QFileInfo(folder).isDir() ? headOf(folder) : std::nullopt) {
        return head->id;
    }
    const QUuid id = QUuid::createUuid();
    const json j{{"format", "BrokenLiquid"}, {"type", "library"}, {"schema", kLibrarySchema}, {"id", text(id)},
                 {"name", text(name.isEmpty() ? QFileInfo(folder).fileName() : name)}};
    write(folder + QStringLiteral("/library.json"), QByteArray::fromStdString(inLines(j, {"format", "type", "schema", "id", "name"})));
    return id;
}

namespace {

// The library in a folder that is to be written to. One that is none yet becomes one.
std::shared_ptr<const Library> toWrite(const QString& folder) {
    if (folder.startsWith(u':')) {
        say(QObject::tr("The program's own library cannot be changed: save it in one of yours."));
    }
    makeLibrary(folder, {});
    auto library = Library::read(folder);
    if (!library->problem().isEmpty()) {
        say(library->problem());
    }
    return library;
}

} // namespace

void savePart(const QString& folder, const WholePart& whole) {
    LibraryPart part = whole.part;
    part.name = part.name.trimmed();
    if (part.name.isEmpty()) {
        say(QObject::tr("The component has no name."));
    }
    const auto library = toWrite(folder);
    const QString path = fileIn(folder, "components", part.name);
    for (const auto& other : library->parts()) { // Windows sees no difference between the two files
        if (other->name != part.name && fileNameOf(other->name).compare(fileNameOf(part.name), Qt::CaseInsensitive) == 0) {
            say(QObject::tr("There is a component called %1 already.").arg(other->name));
        }
    }
    const auto others = [&](const auto& uses) {
        return std::ranges::any_of(library->parts(), [&](const auto& p) { return p->name != part.name && uses(*p); });
    };
    // The name itself, unless other components have something else under it. `there` says what has it now: 0 nothing, 1 the same.
    const auto freeName = [&](const QString& wanted, const auto& there, const auto& uses) {
        for (int i = 1;; ++i) {
            const QString name = i == 1 ? wanted : QStringLiteral("%1 (%2)").arg(wanted).arg(i);
            if (there(name) >= 0 || !others([&](const LibraryPart& p) { return uses(p, name); })) {
                return name;
            }
        }
    };
    if (whole.symbol) {
        electrical::Symbol symbol = *whole.symbol;
        part.symbol = freeName(
            symbol.name,
            [&](const QString& name) {
                symbol.name = name;
                const auto now = symbolIn(folder, name);
                return !now ? 0 : electrical::fileOf(*now) == electrical::fileOf(symbol) ? 1 : -1;
            },
            [](const LibraryPart& p, const QString& name) { return p.symbol == name; });
        const auto now = symbolIn(folder, part.symbol);
        symbol.name = part.symbol;
        if (const QByteArray content = electrical::fileOf(symbol); !now || electrical::fileOf(*now) != content) {
            write(fileIn(folder, "symbols", part.symbol), content);
        }
    }
    for (FootprintChoice& c : part.footprints) {
        if (const auto found = whole.footprints.value(c.footprint)) {
            Footprint footprint = *found;
            c.footprint = freeName(
                footprint.name,
                [&](const QString& name) {
                    footprint.name = name;
                    const auto now = footprintIn(folder, name);
                    return !now ? 0 : *now == footprint ? 1 : -1;
                },
                [](const LibraryPart& p, const QString& name) { return p.choice(name) != nullptr; });
            footprint.name = c.footprint;
            write(fileIn(folder, "footprints", c.footprint), fileOfFootprint(footprint));
        }
        if (const auto model = whole.models.constFind(c.model); model != whole.models.cend()) {
            const QFileInfo own(fileNameOf(QFileInfo(c.model).fileName()));
            const auto nameFor = [&](int i) {
                return i == 1 ? own.fileName() : QStringLiteral("%1 (%2).%3").arg(own.completeBaseName()).arg(i).arg(own.suffix());
            };
            int i = 1;
            for (;; ++i) {
                const QString there = modelIn(folder, nameFor(i));
                if (!QFileInfo::exists(there) || contentOf(there) == *model || !others([&](const LibraryPart& p) {
                        return std::ranges::any_of(p.footprints, [&](const FootprintChoice& f) { return f.model == nameFor(i); });
                    })) {
                    break;
                }
            }
            c.model = nameFor(i);
            write(modelIn(folder, c.model), *model);
        }
    }
    part.library = {};
    part.original.clear();
    write(path, fileOf(part)); // last: whoever reads the folder meanwhile finds what it names
}

QString symbolFile(const QString& folder, const QString& name) { return fileIn(folder, "symbols", name); }

void saveSymbol(const QString& folder, const electrical::Symbol& symbol) {
    electrical::symbolFrom(electrical::toJson(symbol)); // refuses what could not be read again
    const auto library = toWrite(folder);
    const QString path = symbolFile(folder, symbol.name);
    if (QFileInfo::exists(path)) { // Windows sees no difference between "Port" and "port"
        QString there;
        try {
            there = electrical::symbolFrom(jsonIn(path)).name;
        } catch (const std::exception&) { // one that cannot be read may be replaced
        }
        if (!there.isEmpty() && there != symbol.name) {
            say(QObject::tr("There is a symbol called %1 already.").arg(there));
        }
    }
    write(path, electrical::fileOf(symbol));
    if (symbol.supply || std::ranges::any_of(library->parts(), [&](const auto& p) { return p->symbol == symbol.name; })) {
        return;
    }
    LibraryPart part{.symbol = symbol.name, .words = symbol.words};
    const QString title = symbol.title.trimmed().isEmpty() ? symbol.name : symbol.title.trimmed();
    for (int i = 1;; ++i) {
        part.name = i == 1 ? title : QStringLiteral("%1 (%2)").arg(title).arg(i);
        if (std::ranges::none_of(library->parts(), [&](const auto& p) {
                return fileNameOf(p->name).compare(fileNameOf(part.name), Qt::CaseInsensitive) == 0;
            })) {
            break;
        }
    }
    write(fileIn(folder, "components", part.name), fileOf(part));
}

void saveFootprint(const QString& folder, const Footprint& footprint) {
    footprintFrom(toJson(footprint)); // refuses what could not be read again
    toWrite(folder);
    const QString path = fileIn(folder, "footprints", footprint.name);
    if (!QFileInfo::exists(path)) {
        say(QObject::tr("The library has no footprint called %1.").arg(footprint.name));
    }
    write(path, fileOfFootprint(footprint));
}

void removePart(const QString& folder, const QString& name) {
    const auto library = Library::read(folder);
    if (!library->find(name)) {
        say(QObject::tr("The library has no component called %1.").arg(name));
    }
    if (QFile file(fileIn(folder, "components", name)); !file.remove()) {
        say(file.errorString());
    }
}

// --- search --------------------------------------------------------------------------------------------

std::vector<FoundPart> PartSearch::in(const std::vector<std::shared_ptr<const Library>>& libraries, const QString& text) {
    struct Word {
        QString typed, whole, begins, inside; // " 0603 ", " 0603", "0603"
        std::vector<std::pair<QString, QString>> values; // " 1=10000 " and " 1=* "
        bool bare = false; // a plain number, which is a value only when it is found as nothing else
    };
    // "10 kΩ" is one word.
    static const QRegularExpression apart(QStringLiteral("(\\d)\\s+(?=(?:[pnu\u00b5\u03bcmkKMG]?(?:[Oo]hms?|[\u03a9\u2126FHVAW]|Hz)|k|K|M)(?:\\s|$))"));
    QString joined = text;
    joined.replace(apart, QStringLiteral("\\1"));
    std::vector<Word> words;
    for (const QString& typed : joined.split(between(), Qt::SkipEmptyParts)) {
        const QString small = typed.toLower();
        Word word{typed, u' ' + small + u' ', u' ' + small, small};
        const bool number = std::ranges::all_of(typed, [](QChar c) { return c.isDigit(); });
        if (!(number && (typed.size() > 3 || typed.startsWith(u'0')))) { // 0603 and 1206 are sizes
            for (int i = 1; i < electrical::kQuantities; ++i) {
                const auto quantity = static_cast<Quantity>(i);
                if (const auto amount = electrical::amountOf(typed, quantity)) {
                    word.values.emplace_back(valueWord(quantity, *amount), anyValueWord(quantity));
                }
            }
        }
        word.bare = number;
        words.push_back(std::move(word));
    }
    const QString whole = words.empty() ? QString() : u' ' + joined.simplified().toLower();
    std::vector<FoundPart> found;
    for (const auto& library : libraries) {
        for (const Library::File* file : library->m_entries) {
            FoundPart one{library, file->part, {}, 0};
            const QString& all = file->text;
            const bool fits = std::ranges::all_of(words, [&](const Word& word) {
                const auto value = [&](int score) {
                    for (const auto& [exact, any] : word.values) {
                        const bool family = one.value.isEmpty() && file->values.contains(any);
                        if (family || file->values.contains(exact)) {
                            if (family) {
                                one.value = word.typed;
                            }
                            one.score += score;
                            return true;
                        }
                    }
                    return false;
                };
                const qsizetype name = all.indexOf(u'\n');
                if (const qsizetype at = all.indexOf(word.whole); at >= 0) {
                    one.score += at < name ? 50 : 40;
                    return true;
                }
                if (!word.bare && value(35)) {
                    return true;
                }
                if (const qsizetype at = all.indexOf(word.begins); at >= 0) {
                    one.score += at < name ? 30 : 25;
                    return true;
                }
                if (word.inside.size() > 1 && all.contains(word.inside)) {
                    one.score += 10;
                    return true;
                }
                return word.bare && value(5);
            });
            if (fits) {
                if (!whole.isEmpty() && all.startsWith(whole)) {
                    one.score += 20;
                }
                found.push_back(std::move(one));
            }
        }
    }
    std::ranges::stable_sort(found, std::greater(), &FoundPart::score);
    return found;
}

// --- the user's libraries ------------------------------------------------------------------------------

namespace {
constexpr const char *kFolders = "electrical.libraries", *kRecent = "electrical.recentParts", *kFavourites = "electrical.favouriteParts";
constexpr qsizetype kMostRecent = 24;

json keysJson(const QList<PartKey>& keys) {
    json out = json::array();
    for (const PartKey& key : keys) {
        out.push_back({text(key.library), text(key.name)});
    }
    return out;
}
QList<PartKey> keysFrom(const json& j) {
    QList<PartKey> out;
    for (const json& key : j) {
        if (key.is_array() && key.size() == 2 && key[0].is_string() && key[1].is_string()) {
            out.append({QUuid::fromString(QString::fromStdString(key[0].get<std::string>())), QString::fromStdString(key[1].get<std::string>())});
        }
    }
    return out;
}
QString clean(const QString& folder) { return QDir::cleanPath(QFileInfo(folder).absoluteFilePath()); }
} // namespace

Libraries::Libraries(Settings& settings, QString own, QObject* parent)
    : QObject(parent), m_settings(settings), m_own(clean(own)), m_watcher(new QFileSystemWatcher(this)), m_later(new QTimer(this)) {
    m_later->setSingleShot(true);
    m_later->setInterval(300); // whoever writes one file writes more
    connect(m_later, &QTimer::timeout, this, &Libraries::refresh);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, m_later, qOverload<>(&QTimer::start));

    m_entries.push_back({Library::program()->folder(), kProgram, Library::program()});
    m_entries.push_back({m_own, {}, nullptr});
    for (const json& j : m_settings.get<json>(kFolders, json::array())) {
        if (j.is_object() && j.contains("folder") && j["folder"].is_string()) {
            m_entries.push_back({QString::fromStdString(j["folder"].get<std::string>()), QUuid::fromString(string(j, "id")), nullptr});
        }
    }
    m_recent = keysFrom(m_settings.get<json>(kRecent, json::array()));
    m_favourites = keysFrom(m_settings.get<json>(kFavourites, json::array()));
    refresh();
}

Libraries::~Libraries() { m_reading.clear(); } // waits for those that still read

Libraries& Libraries::global() {
    static Libraries it(Settings::global(), QString::fromStdWString((paths::configDir() / "library").wstring()));
    return it;
}

std::vector<std::shared_ptr<const Library>> Libraries::all() const {
    std::vector<std::shared_ptr<const Library>> out;
    for (const Entry& e : m_entries) {
        if (e.library) {
            out.push_back(e.library);
        }
    }
    return out;
}

const Libraries::Entry* Libraries::entry(const QUuid& id) const {
    const auto it = std::ranges::find(m_entries, id, &Entry::id);
    return id.isNull() || it == m_entries.end() ? nullptr : &*it;
}

void Libraries::read(const Entry& entry) {
    if (m_reading.contains(entry.folder)) {
        m_again.insert(entry.folder);
        return;
    }
    const bool own = entry.folder == m_own;
    m_reading.emplace(entry.folder, std::async(std::launch::async, [this, folder = entry.folder, id = entry.id, before = entry.library, own] {
        auto now = own && !QFileInfo(folder).isDir() ? (before && before->id().isNull() ? before : Library::empty(folder, tr("My components")))
                                                     : Library::read(folder, id, before);
        QMetaObject::invokeMethod(this, [this, folder] {
            if (collect(folder)) {
                emit changed();
            }
        }, Qt::QueuedConnection);
        return now;
    }));
}

bool Libraries::collect(const QString& folder) {
    const auto reading = m_reading.find(folder);
    if (reading == m_reading.end()) {
        return false; // somebody waited for it
    }
    const std::shared_ptr<const Library> now = reading->second.get();
    m_reading.erase(reading);
    const auto entry = std::ranges::find(m_entries, folder, &Entry::folder);
    if (entry == m_entries.end()) {
        return false;
    }
    const bool different = entry->library != now, moved = entry->folder != now->folder() || entry->id != now->id();
    entry->library = now;
    entry->folder = now->folder();
    entry->id = now->id();
    if (moved) {
        keepList();
    }
    if (different) {
        watch();
    }
    if (m_again.remove(folder)) {
        read(Entry(*entry));
    }
    return different;
}

void Libraries::refresh() {
    for (const Entry& e : std::vector(m_entries)) {
        if (e.id != kProgram) {
            read(e);
        }
    }
}

void Libraries::wait() {
    bool different = false;
    while (!m_reading.empty()) {
        different = collect(QString(m_reading.begin()->first)) || different;
    }
    if (different) {
        emit changed();
    }
}

bool Libraries::isReading() const { return !m_reading.empty(); }

void Libraries::watch() {
    QStringList wanted;
    for (const Entry& e : m_entries) {
        if (e.id == kProgram) {
            continue;
        }
        for (const char* part : {"", "/components"}) {
            if (const QString folder = e.folder + QLatin1String(part); QFileInfo(folder).isDir()) {
                wanted << folder;
            }
        }
    }
    const QStringList now = m_watcher->directories();
    for (const QString& folder : now) {
        if (!wanted.contains(folder)) {
            m_watcher->removePath(folder);
        }
    }
    for (const QString& folder : wanted) {
        if (!now.contains(folder)) {
            m_watcher->addPath(folder);
        }
    }
}

void Libraries::keepList() {
    json folders = json::array();
    for (const Entry& e : m_entries) {
        if (e.id != kProgram && e.folder != m_own) {
            folders.push_back({{"folder", text(e.folder)}, {"id", text(e.id)}});
        }
    }
    m_settings.set(kFolders, folders);
    m_settings.save();
}

QUuid Libraries::add(const QString& given, const QString& name) {
    const QString folder = clean(given);
    wait();
    const auto known = [&](const QUuid& id) {
        const Entry* e = entry(id);
        return e && e->folder != folder && QFileInfo(e->folder).isDir();
    };
    if (const auto it = std::ranges::find(m_entries, folder, &Entry::folder); it != m_entries.end()) {
        return it->id;
    }
    const QUuid id = makeLibrary(folder, name);
    if (known(id)) {
        say(QObject::tr("This library is in the list already, in %1.").arg(QDir::toNativeSeparators(entry(id)->folder)));
    }
    std::erase_if(m_entries, [&](const Entry& e) { return e.id == id; }); // the one that was gone
    m_entries.push_back({folder, id, Library::read(folder, id)});
    keepList();
    watch();
    emit changed();
    return id;
}

void Libraries::remove(const QUuid& id) {
    wait();
    if (std::erase_if(m_entries, [&](const Entry& e) { return e.id == id && id != kProgram && e.folder != m_own; })) {
        keepList();
        watch();
        emit changed();
    }
}

void Libraries::moveTo(const QUuid& id, const QString& folder) {
    wait();
    const auto now = Library::read(clean(folder));
    if (!now->problem().isEmpty() || now->id() != id) {
        say(now->problem().isEmpty() ? QObject::tr("That is the library %1.").arg(now->name()) : now->problem());
    }
    for (Entry& e : m_entries) {
        if (e.id == id) {
            e.folder = now->folder();
            e.library = now;
        }
    }
    keepList();
    watch();
    emit changed();
}

std::optional<FoundPart> Libraries::find(const PartKey& key) const {
    const Entry* e = entry(key.library);
    const auto part = e && e->library ? e->library->find(key.name) : nullptr;
    return part ? std::optional(FoundPart{e->library, part, {}, 0}) : std::nullopt;
}

std::optional<FoundPart> Libraries::find(const QString& name) const {
    for (std::size_t i = 1; i <= m_entries.size(); ++i) { // the program's last
        const auto& library = m_entries[i % m_entries.size()].library;
        if (const auto part = library ? library->find(name) : nullptr) {
            return FoundPart{library, part, {}, 0};
        }
    }
    return std::nullopt;
}

QUuid Libraries::save(const WholePart& whole, const QUuid& library) {
    return change(library, [&](const QString& folder) { savePart(folder, whole); });
}

QUuid Libraries::save(const electrical::Symbol& symbol, const QUuid& library) {
    return change(library, [&](const QString& folder) { saveSymbol(folder, symbol); });
}

QUuid Libraries::change(const QUuid& library, const std::function<void(const QString& folder)>& what) {
    const Entry* e = library.isNull() ? &m_entries[1] : entry(library);
    if (!e) {
        say(QObject::tr("This library is not in the list."));
    }
    const QString folder = e->folder;
    if (folder == m_own) {
        makeLibrary(folder, tr("My components"));
    }
    what(folder);
    wait();
    read(*std::ranges::find(m_entries, folder, &Entry::folder));
    wait();
    return std::ranges::find(m_entries, folder, &Entry::folder)->id;
}

void Libraries::remove(const PartKey& key) {
    const Entry* e = entry(key.library);
    if (!e || e->id == kProgram) {
        say(e ? QObject::tr("The program's own library cannot be changed.") : QObject::tr("This library is not in the list."));
    }
    removePart(e->folder, key.name);
    read(Entry(*e));
    wait();
}

void Libraries::used(const PartKey& key) {
    m_recent.removeAll(key);
    m_recent.prepend(key);
    m_recent.resize(std::min(m_recent.size(), kMostRecent));
    m_settings.set(kRecent, keysJson(m_recent));
}

void Libraries::setFavourite(const PartKey& key, bool on) {
    m_favourites.removeAll(key);
    if (on) {
        m_favourites.append(key);
    }
    m_settings.set(kFavourites, keysJson(m_favourites));
    m_settings.save();
}

} // namespace bl::board
