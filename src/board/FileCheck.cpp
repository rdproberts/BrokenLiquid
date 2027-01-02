#include "board/FileCheck.h"

#include "board/FileTables.h"
#include "board/Filling.h"
#include "board/LayoutLook.h"
#include "board/Lengths.h"
#include "board/Marks.h"
#include "board/Parts.h"
#include "board/Taken.h"
#include "fabrication/read/Compare.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <set>
#include <thread>

namespace bl::board {
namespace {

namespace read = fabrication::read;
using planar::Area;
using planar::Bounds;
using planar::Pieces;

[[noreturn]] void refuse(const QString& why) { throw std::runtime_error(why.toStdString()); }

struct FaultWords {
    std::string_view key;
    const char* title;
};
constexpr std::array<FaultWords, kFileFaults> kFaults{{
    {"unreadable", QT_TRANSLATE_NOOP("QObject", "Files that cannot be read")},
    {"no-file", QT_TRANSLATE_NOOP("QObject", "Files that are missing")},
    {"second-file", QT_TRANSLATE_NOOP("QObject", "Files that do not belong to it")},
    {"other-layer", QT_TRANSLATE_NOOP("QObject", "Files that hold another layer")},
    {"misnamed", QT_TRANSLATE_NOOP("QObject", "Files with a misleading name")},
    {"lies", QT_TRANSLATE_NOOP("QObject", "Mirrored, turned or moved")},
    {"joined", QT_TRANSLATE_NOOP("QObject", "Joined, and apart in the layout")},
    {"cut", QT_TRANSLATE_NOOP("QObject", "Apart, and joined in the layout")},
    {"copper", QT_TRANSLATE_NOOP("QObject", "Copper")},
    {"net-name", QT_TRANSLATE_NOOP("QObject", "Names of nets")},
    {"hole", QT_TRANSLATE_NOOP("QObject", "Holes")},
    {"edge", QT_TRANSLATE_NOOP("QObject", "Edge of the board")},
    {"mask", QT_TRANSLATE_NOOP("QObject", "Solder mask")},
    {"paste", QT_TRANSLATE_NOOP("QObject", "Paste")},
    {"print", QT_TRANSLATE_NOOP("QObject", "Print")},
    {"placement", QT_TRANSLATE_NOOP("QObject", "Placement file")},
    {"parts-list", QT_TRANSLATE_NOOP("QObject", "Parts list")},
}};

// Does work(0) to work(count - 1) on several threads, and asks in between whether to go on.
template <class Work> void onThreads(int count, const std::function<bool(int)>& goOn, Work&& work) {
    std::atomic<int> next = 0, done = 0;
    std::atomic<bool> stop = false;
    const auto run = [&] {
        for (int i = next++; i < count && !stop; i = next++) {
            try {
                work(i);
            } catch (...) {
                stop = true;
                throw;
            }
            ++done;
        }
    };
    const int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) * 3 / 4, 1, std::max(1, count));
    std::vector<std::future<void>> jobs;
    for (int i = 0; i < threads; ++i) {
        jobs.push_back(std::async(std::launch::async, run));
    }
    bool stopped = false;
    for (std::future<void>& job : jobs) {
        while (job.wait_for(std::chrono::milliseconds(40)) != std::future_status::ready) {
            if (!stopped && !goOn(done)) {
                stop = stopped = true;
            }
        }
    }
    for (std::future<void>& job : jobs) {
        job.get();
    }
    if (stopped || !goOn(count)) {
        refuse(QObject::tr("Stopped."));
    }
}

// --- what should be there ------------------------------------------------------------------------------

struct Thing { // one shape of the layout on one layer
    enum class Kind { Pad, Via, Track, Fill, Print };
    Kind kind = Kind::Print;
    Area area;
    QUuid item, net;
    QString pad; // its number
    Point inside;
    Bounds box;
};
struct Wanted {
    Layer layer;
    FileFault fault = FileFault::Copper;
    bool needsFile = true; // also when there is nothing on it
    std::vector<Thing> things;
    planar::BoxIndex where; // of the things
    Area whole;

    void add(Thing thing) {
        if (!thing.area.empty()) {
            thing.box = thing.area.bounds();
            things.push_back(std::move(thing));
        }
    }
    void join() {
        std::vector<Area> all;
        for (std::size_t i = 0; i < things.size(); ++i) {
            where.put(static_cast<int>(i), things[i].box);
            all.push_back(things[i].area);
        }
        whole = Area::join(all);
    }
};
struct WantedBore {
    read::Bore bore;
    Thing of;     // without an area
    QString name; // of a hole of the board
};

Area wholeOf(Pad pad) { // as if it had no hole
    pad.hole.reset();
    return copperOf(pad);
}

read::Bore boreIn(const Pad& pad) {
    const Hole& hole = *pad.hole;
    const Length size = std::min(hole.width, hole.height), rest = std::max(hole.width, hole.height) - size;
    const Point half = planar::turned(hole.width > hole.height ? Point{rest / 2, 0} : Point{0, rest / 2}, pad.angle);
    return {pad.at - half, pad.at + half, size, hole.plated};
}

// What a role of a file ("Copper,L2,Inr", "Soldermask,Top") stands for on a board.
std::optional<Layer> layerOf(const QString& role, const Stack& stack) {
    const QStringList parts = role.split(QLatin1Char(','));
    const QString kind = parts.front();
    const bool bottom = parts.contains(QLatin1String("Bot"));
    if (kind == QLatin1String("Copper")) {
        const QList<Layer> all = copperLayers(stack);
        static const QRegularExpression number(QStringLiteral("^L(\\d+)$"));
        for (const QString& part : parts) {
            if (const auto match = number.match(part); match.hasMatch()) {
                const int n = match.captured(1).toInt();
                return n >= 1 && n <= all.size() ? std::optional(all.at(n - 1)) : std::nullopt;
            }
        }
        const Layer side{LayerKind::Copper, bottom};
        return (bottom || parts.contains(QLatin1String("Top"))) && all.contains(side) ? std::optional(side) : std::nullopt;
    }
    if (kind == QLatin1String("Profile")) return Layer{LayerKind::Outline};
    if (!bottom && !parts.contains(QLatin1String("Top"))) return std::nullopt;
    if (kind == QLatin1String("Soldermask")) return Layer{LayerKind::Mask, bottom};
    if (kind == QLatin1String("Paste")) return Layer{LayerKind::Paste, bottom};
    if (kind == QLatin1String("Legend")) return Layer{LayerKind::Silkscreen, bottom};
    return std::nullopt;
}

// What a name says beyond doubt; single letters, which may mean anything, do not count.
std::optional<Layer> layerNamed(const QString& name, const Stack& stack) {
    static const QHash<QString, Layer> endings{
        {"gtl", {LayerKind::Copper}}, {"gbl", {LayerKind::Copper, true}}, {"gts", {LayerKind::Mask}}, {"gbs", {LayerKind::Mask, true}},
        {"gtp", {LayerKind::Paste}}, {"gbp", {LayerKind::Paste, true}}, {"gto", {LayerKind::Silkscreen}}, {"gbo", {LayerKind::Silkscreen, true}},
        {"gko", {LayerKind::Outline}}};
    const QString lower = name.toLower();
    if (const auto it = endings.constFind(lower.section(QLatin1Char('.'), -1)); it != endings.cend()) {
        return *it;
    }
    static const QRegularExpression other(QStringLiteral("[^a-z]+"));
    const QStringList words = lower.split(other, Qt::SkipEmptyParts);
    const bool top = words.contains(QLatin1String("top")), bottom = words.contains(QLatin1String("bottom")) || words.contains(QLatin1String("bot"));
    std::optional<LayerKind> kind;
    for (const auto& [word, of] : {std::pair("copper", LayerKind::Copper), {"mask", LayerKind::Mask}, {"soldermask", LayerKind::Mask},
                                   {"paste", LayerKind::Paste}, {"silkscreen", LayerKind::Silkscreen}, {"legend", LayerKind::Silkscreen}}) {
        if (words.contains(QLatin1String(word))) {
            if (kind && *kind != of) {
                return std::nullopt;
            }
            kind = of;
        }
    }
    if (!kind && !top && !bottom && std::ranges::any_of(words, [](const QString& w) { return w == QLatin1String("outline") || w == QLatin1String("profile") || w == QLatin1String("edge"); })) {
        return Layer{LayerKind::Outline};
    }
    if (!kind || top != bottom) {
        return kind ? std::optional(Layer{*kind, bottom}) : std::nullopt;
    }
    static const QRegularExpression numbered(QStringLiteral("(?:^|[^a-z0-9])l(\\d+)(?![a-z0-9])")); // "copper-l2", the second from the top
    const auto number = *kind == LayerKind::Copper && !top ? numbered.match(lower) : QRegularExpressionMatch();
    const QList<Layer> all = copperLayers(stack);
    const int n = number.hasMatch() ? number.captured(1).toInt() : 0;
    return n >= 1 && n <= all.size() ? std::optional(all[n - 1]) : std::nullopt;
}

} // namespace

std::string_view keyOf(FileFault fault) { return kFaults[static_cast<std::size_t>(fault)].key; }
QString titleOf(FileFault fault) { return QObject::tr(kFaults[static_cast<std::size_t>(fault)].title); }

// --- the check -----------------------------------------------------------------------------------------

struct FileCheck::State {
    Design design;
    FileCheckOptions options;
    QHash<QUuid, QString> nets;
    std::vector<Wanted> layers;
    std::vector<WantedBore> bores;
    std::vector<int> copper; // places in `layers`, from the top
    std::optional<read::Joined> joined;

    State(const Design& d, const FileCheckOptions& o) : design(d), options(o) {
        if (const FormShape* shape = design.form.shape.get(); !shape || shape->board.empty()) {
            refuse(QObject::tr("The board has no closed outline. Draw one first."));
        }
        setDay(design, options.made);
        nets = netNames(design);
        gather();
        onThreads(static_cast<int>(layers.size()), [](int) { return true; }, [this](int i) { layers[static_cast<std::size_t>(i)].join(); });
        cutPrint();
        std::vector<read::Bore> plain;
        for (const WantedBore& b : bores) {
            plain.push_back(b.bore);
        }
        std::vector<Pieces> pieces;
        for (const int i : copper) {
            pieces.emplace_back(layers[static_cast<std::size_t>(i)].whole);
        }
        joined.emplace(std::move(pieces), plain);
    }

    // The shapes are put together as the layout's own view shows them.
    void gather() {
        const Layout& layout = design.layout;
        const Parts parts(design);
        struct Part {
            const Placement* placement;
            std::vector<PlacedPad> pads;
            std::vector<Print> prints;
        };
        std::vector<Part> placed;
        for (const Placement* p : layout.placements.sorted()) {
            placed.push_back({p, parts.pads(*p), parts.prints(*p)});
        }
        for (const Layer layer : allLayers(layout.stack)) {
            const bool outer = layer.inner == 0;
            Wanted w{.layer = layer};
            switch (layer.kind) {
            case LayerKind::Copper: break;
            case LayerKind::Mask:
                if ((layer.bottom ? layout.stack.bottomMask : layout.stack.topMask) <= 0) {
                    continue;
                }
                w.fault = FileFault::Mask;
                break;
            case LayerKind::Paste: w.fault = FileFault::Paste, w.needsFile = false; break;
            case LayerKind::Silkscreen: w.fault = FileFault::Print, w.needsFile = false; break;
            default: continue;
            }
            for (const Part& part : placed) {
                const QUuid id = part.placement->id;
                for (const PlacedPad& pp : part.pads) {
                    const Pad& pad = pp.pad;
                    const bool here = pad.hole || (outer && pad.bottom == layer.bottom);
                    Thing thing{.kind = Thing::Kind::Pad, .item = id, .net = pp.net, .pad = pad.number};
                    if (layer.kind == LayerKind::Copper && here) {
                        thing.area = copperOf(pad);
                    } else if (layer.kind == LayerKind::Mask && here && pad.hasMask) {
                        thing.area = wholeOf(pad).offset(pad.mask.value_or(kMaskGrowth));
                    } else if (layer.kind == LayerKind::Paste && here && pad.hasPaste && !pad.hole) {
                        thing.area = wholeOf(pad).offset(pad.paste.value_or(0));
                    }
                    w.add(std::move(thing));
                }
                for (const Print& print : part.prints) {
                    if (print.layer == layer) {
                        w.add({.area = inkOf(print), .item = id});
                    }
                }
            }
            for (const Drawing* drawing : layout.drawings.sorted()) {
                if (drawing->print.layer == layer && !drawing->negative) {
                    w.add({.area = inkOf(filledIn(design, drawing->print)), .item = drawing->id});
                }
                if (layer.kind == LayerKind::Mask && drawing->freeRing > 0 && drawing->print.layer.bottom == layer.bottom) {
                    const auto& dot = std::get<PrintLine>(drawing->print.shape);
                    w.add({.area = Area::circle(dot.from, dot.width / 2 + drawing->freeRing), .item = drawing->id});
                }
            }
            if (layer.kind == LayerKind::Mask && layout.stack.openVias) {
                for (const Via* v : layout.vias.sorted()) {
                    w.add({.kind = Thing::Kind::Via, .area = Area::circle(v->at, v->size / 2 + kMaskGrowth), .item = v->id, .net = v->net});
                }
            }
            if (layer.kind == LayerKind::Copper) {
                gatherCopper(w);
                copper.push_back(static_cast<int>(layers.size()));
            }
            layers.push_back(std::move(w));
        }
        for (const Part& part : placed) {
            for (const PlacedPad& pp : part.pads) {
                if (pp.pad.hole) {
                    bores.push_back({boreIn(pp.pad), {.kind = Thing::Kind::Pad, .item = part.placement->id, .net = pp.net, .pad = pp.pad.number}, {}});
                }
            }
        }
        for (const Via* v : layout.vias.sorted()) {
            bores.push_back({{v->at, v->at, v->hole, true}, {.kind = Thing::Kind::Via, .item = v->id, .net = v->net, .inside = v->at}, {}});
        }
        for (const BoardHole& h : design.form.shape->holes) {
            bores.push_back({{h.from, h.to, h.size, h.plated}, {}, h.name.isEmpty() ? QObject::tr("a hole of the board") : QObject::tr("the hole %1").arg(h.name)});
        }
    }
    void gatherCopper(Wanted& w) const {
        const Layout& layout = design.layout;
        for (const Track* t : layout.tracks.sorted()) {
            if (t->layer == w.layer) {
                const std::vector<Point> way = along(*t);
                w.add({.kind = Thing::Kind::Track, .area = copperOf(*t), .item = t->id, .net = t->net, .inside = way[way.size() / 2]});
            }
        }
        for (const Via* v : layout.vias.sorted()) {
            w.add({.kind = Thing::Kind::Via, .area = copperOf(*v), .item = v->id, .net = v->net, .inside = v->at});
        }
        for (const CopperArea* a : layout.areas.sorted()) {
            const auto filling = design.fillings.value(a->id);
            if (a->layer != w.layer || !filling || filling->copper.empty()) {
                continue;
            }
            const Pieces pieces(filling->copper); // each island is joined, or not, on its own
            for (const Pieces::Piece& piece : pieces.all()) {
                std::vector<planar::Ring> rings;
                for (const int ring : piece.rings) {
                    rings.push_back(filling->copper.rings()[static_cast<std::size_t>(ring)]);
                }
                w.add({.kind = Thing::Kind::Fill, .area = Area::clean(rings), .item = a->id, .net = a->net});
            }
        }
        for (Thing& thing : w.things) {
            if (thing.kind == Thing::Kind::Pad || thing.kind == Thing::Kind::Fill || thing.kind == Thing::Kind::Print) {
                thing.inside = read::insideOf(thing.area);
            }
        }
    }
    // Print is left out where there is no solder mask to hold it, over holes and off the board.
    void cutPrint() {
        for (Wanted& w : layers) {
            if (w.layer.kind != LayerKind::Silkscreen || w.whole.empty()) {
                continue;
            }
            std::vector<Area> free;
            const auto open = std::ranges::find(layers, Layer{LayerKind::Mask, w.layer.bottom}, &Wanted::layer);
            if (open != layers.end()) {
                free.push_back(open->whole);
            } else if (const auto bare = std::ranges::find(layers, Layer{LayerKind::Copper, w.layer.bottom}, &Wanted::layer); bare != layers.end()) {
                for (const Thing& thing : bare->things) {
                    if (thing.kind != Thing::Kind::Track && thing.kind != Thing::Kind::Fill) {
                        free.push_back(thing.area);
                    }
                }
            }
            for (const WantedBore& b : bores) {
                if (b.of.kind != Thing::Kind::Via) {
                    free.push_back(Area::track(b.bore.from, b.bore.to, b.bore.size / 2));
                }
            }
            w.whole = w.whole.subtract(free).intersect(design.form.shape->board);
        }
    }

    // --- words -----------------------------------------------------------------------------------------

    QString lengthText(Length length) const { return shown(length, design.units.system == UnitSystem::Inch ? BoardUnit::Mil : BoardUnit::Millimetre); }
    QString placeText(Point p) const {
        const Point from = p - design.layout.origin;
        return QObject::tr("%1, %2 mm").arg(planar::toMm(from.x), 0, 'f', 2).arg(planar::toMm(from.y), 0, 'f', 2);
    }
    QString nameOf(const Thing& t) const {
        const QString net = nets.value(t.net);
        const QString on = net.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(net);
        switch (t.kind) {
        case Thing::Kind::Pad: {
            const Placement* p = design.layout.placements.find(t.item);
            const QString part = p ? board::referenceOf(design, *p) : QString();
            return (t.pad.isEmpty() ? QObject::tr("a pad of %1").arg(part) : QObject::tr("pad %1 of %2").arg(t.pad, part)) + on;
        }
        case Thing::Kind::Via: return QObject::tr("the via at %1").arg(placeText(t.inside == Point{} ? middleOf(t.box) : t.inside)) + on;
        case Thing::Kind::Track: return net.isEmpty() ? QObject::tr("a track without a net") : QObject::tr("a track of %1").arg(net);
        case Thing::Kind::Fill: return net.isEmpty() ? QObject::tr("a copper area without a net") : QObject::tr("a copper area of %1").arg(net);
        case Thing::Kind::Print: break;
        }
        const Placement* p = design.layout.placements.find(t.item);
        return p ? QObject::tr("print of %1").arg(board::referenceOf(design, *p)) : QObject::tr("a text or drawing");
    }
    static Point middleOf(const Bounds& box) { return {(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2}; }
    static QString titleOfLayer(Layer layer) { return board::titleOf(sceneLayer(layer)); }

    QString helpFor(FileFault fault) const {
        switch (fault) {
        case FileFault::Unreadable: return QObject::tr("It may have been cut short when it was copied or sent. Write it again, or copy it once more.");
        case FileFault::NoFile: return QObject::tr("Without it the board cannot be made as it is in the layout. Write the files again, and send all of them.");
        case FileFault::SecondFile: return QObject::tr("Leave one file for each layer in the folder, and none for another board.");
        case FileFault::Misnamed: return QObject::tr("Some factories go by the name and some by what is in the file. Give it the right name, or write the files again.");
        default: break;
        }
        return options.own ? QObject::tr("This is a mistake of this program, and not of yours: please report it, with the board. Nothing has been written.")
                           : QObject::tr("The files were made from another state of this board, or by something that has made a mistake. Write them again from this layout.");
    }
    FileFinding finding(FileFault fault, const QString& file, std::optional<Layer> layer, const QString& text) const {
        return {.fault = fault, .weight = fault == FileFault::Print ? FindingWeight::Warning : FindingWeight::Error, .file = file, .layer = layer,
                .text = text, .help = helpFor(fault)};
    }

    // --- one layer -------------------------------------------------------------------------------------

    const Thing* mostOf(const Wanted& w, const Area& patch) const { // the one most of it belongs to
        const Thing* best = nullptr;
        double most = 0.0;
        for (const int i : w.where.meeting(patch.bounds())) {
            const Thing& thing = w.things[static_cast<std::size_t>(i)];
            if (const double size = thing.area.intersect(patch).area(); size > most) {
                most = size, best = &thing;
            }
        }
        return best;
    }
    const Thing* nearestTo(const Wanted& w, const Area& patch) const {
        for (const Length reach : {planar::kPerMm / 5, 3 * planar::kPerMm}) {
            Bounds room = patch.bounds();
            room.add(room.low - Point{reach, reach});
            room.add(room.high + Point{reach, reach});
            const Thing* best = nullptr;
            double least = static_cast<double>(reach);
            for (const int i : w.where.meeting(room)) {
                const Thing& thing = w.things[static_cast<std::size_t>(i)];
                if (const double away = thing.area.distance(patch); away < least) {
                    least = away, best = &thing;
                }
            }
            if (best) {
                return best;
            }
        }
        return nullptr;
    }

    struct Seen { // a patch of copper, for what it joins or cuts
        int layer;
        bool missing;
        Point at;
    };

    // `area`: of all that is missing of the thing, in `places`.
    void patch(const Wanted& w, const read::Patch& p, const Thing* thing, double area, int places, FileFinding& f) const {
        f.at = p.at;
        f.width = p.width;
        f.item = thing ? thing->item : QUuid();
        const QString wide = lengthText(p.width), name = thing ? nameOf(*thing) : QObject::tr("the place %1").arg(placeText(p.at));
        if (p.missing) {
            const bool whole = thing && area > 0.7 * thing->area.area();
            switch (w.fault) {
            case FileFault::Mask:
                f.text = whole ? QObject::tr("The solder mask covers %1.").arg(name) : QObject::tr("The solder mask covers part of %1, up to %2 wide.").arg(name, wide);
                break;
            case FileFault::Paste:
                f.text = whole ? QObject::tr("There is no paste for %1.").arg(name) : QObject::tr("There is too little paste for %1: %2 are missing.").arg(name, wide);
                break;
            default:
                f.text = whole ? QObject::tr("Missing: %1.").arg(name)
                         : places > 1 ? QObject::tr("Missing: %3 pieces of %1, up to %2 wide.").arg(name, wide).arg(places)
                                      : QObject::tr("Missing: part of %1, up to %2 wide.").arg(name, wide);
            }
            return;
        }
        switch (w.fault) {
        case FileFault::Mask: f.text = QObject::tr("The solder mask is open where it should cover the board, up to %1 wide, beside %2.").arg(wide, name); break;
        case FileFault::Paste: f.text = QObject::tr("There is paste where none should be, up to %1 wide, beside %2.").arg(wide, name); break;
        case FileFault::Print: f.text = QObject::tr("There is print that the layout does not have, up to %1 wide, beside %2.").arg(wide, name); break;
        default: f.text = QObject::tr("There is copper that the layout does not have, up to %1 wide, beside %2.").arg(wide, name);
        }
    }

    // True: what is wrong is known by the patches alone, and the copper can be looked at for what it joins.
    bool compareLayer(const Wanted& w, const QString& file, const Area& made, Length step, QList<FileFinding>& out, std::vector<Seen>& seen) const {
        constexpr std::size_t kMost = 60;
        const Length same = read::kSame + 2 * (step > 1 ? step : 0); // a file with fewer decimals is off by half a step at each side of a line
        const read::Patches patches = read::patchesBetween(w.whole, made, same, kMost);
        if (patches.all.empty()) {
            return true;
        }
        for (const Wanted& other : layers) {
            if (&other != &w && !other.whole.empty() && std::abs(other.whole.area() - made.area()) < 0.005 * made.area() && read::isSame(other.whole, made, same)) {
                out << finding(FileFault::OtherLayer, file, w.layer, QObject::tr("%1 should hold the layer \"%2\" and holds \"%3\".")
                                                                         .arg(file, titleOfLayer(w.layer), titleOfLayer(other.layer)));
                return false;
            }
        }
        if (const auto lie = read::lieOf(w.whole, made, same)) {
            out << finding(FileFault::Lies, file, w.layer, lieText(file, *lie));
            return false;
        }
        // What is missing of one thing is told once: what lies over a pad that is not there leaves pieces of it.
        struct Lost {
            double area = 0.0;
            int places = 0;
            bool isTold = false;
        };
        std::vector<const Thing*> things;
        std::map<const Thing*, Lost> lost;
        for (const read::Patch& p : patches.all) {
            things.push_back(p.missing ? mostOf(w, p.area) : nearestTo(w, p.area));
            if (p.missing) {
                Lost& all = lost[things.back()];
                all.area += p.area.area(), ++all.places;
            }
        }
        for (std::size_t i = 0; i < patches.all.size(); ++i) {
            const read::Patch& p = patches.all[i];
            Lost one{p.area.area(), 1};
            Lost& all = p.missing && things[i] ? lost[things[i]] : one;
            if (w.layer.kind == LayerKind::Copper) {
                seen.push_back({copperIndex(design.layout.stack, w.layer), p.missing, p.at});
            }
            if (std::exchange(all.isTold, true)) {
                continue;
            }
            FileFinding f = finding(w.fault, file, w.layer, {});
            patch(w, p, things[i], all.area, all.places, f);
            f.text = QStringLiteral("%1: %2").arg(titleOfLayer(w.layer), f.text);
            out << f;
        }
        if (patches.count > static_cast<int>(patches.all.size())) {
            out << finding(w.fault, file, w.layer, QObject::tr("%1: %2 more differences.").arg(titleOfLayer(w.layer)).arg(patches.count - static_cast<int>(patches.all.size())));
        }
        return true;
    }
    static Length hundredths(Length length) { return std::llround(static_cast<double>(length) / 10'000.0) * 10'000; } // of a millimetre
    QString lieText(const QString& file, const read::Lie& lie) const { // it is not known to the last micrometre
        QStringList how;
        if (lie.mirrored) {
            how << QObject::tr("mirrored");
        }
        if (lie.quarters) {
            how << QObject::tr("turned by %1°").arg(90 * lie.quarters);
        }
        if (how.isEmpty()) {
            return QObject::tr("The whole picture in %1 is moved by %2 in X and %3 in Y.").arg(file, lengthText(hundredths(lie.by.x)), lengthText(hundredths(lie.by.y)));
        }
        return QObject::tr("The whole picture in %1 is %2.").arg(file, how.join(QObject::tr(" and ")));
    }
};

namespace {

struct Opened {
    Artwork art;
    std::optional<Layer> layer; // that it is for
    std::optional<bool> plated; // what it says of all its holes
    QString error;
    bool isDrill = false;
};

// Files that do not say which holes are plated: they are taken as the layout has those nearest to them.
void takePlating(std::vector<read::Bore>& bores, const std::vector<read::Bore>& wanted) {
    planar::BoxIndex where;
    const auto box = [](const read::Bore& b, Length reach) {
        Bounds out;
        for (const Point end : {b.from, b.to}) {
            out.add(end - Point{reach, reach});
            out.add(end + Point{reach, reach});
        }
        return out;
    };
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        where.put(static_cast<int>(i), box(wanted[i], 0));
    }
    for (read::Bore& b : bores) {
        double least = 1e300;
        for (const int i : where.meeting(box(b, planar::kPerMm))) {
            const read::Bore& w = wanted[static_cast<std::size_t>(i)];
            if (const double away = std::hypot(static_cast<double>(w.from.x - b.from.x), static_cast<double>(w.from.y - b.from.y)); away < least) {
                least = away, b.plated = w.plated;
            }
        }
    }
}

} // namespace

QDateTime madeOf(const std::vector<BoardFile>& files) {
    static const QRegularExpression day(QStringLiteral("TF\\.CreationDate,([^*%\\r\\n]+)"));
    for (const BoardFile& file : files) {
        if (const auto match = day.match(QString::fromLatin1(file.bytes.left(4096))); match.hasMatch()) {
            if (const QDateTime made = QDateTime::fromString(match.captured(1), Qt::ISODate); made.isValid()) {
                return made;
            }
        }
    }
    return {};
}

FileCheck::FileCheck(const Design& design, const FileCheckOptions& options) : m(std::make_shared<const State>(design, options)) {}

FileReport FileCheck::of(const std::vector<BoardFile>& files, const Progress& progress) const {
    FileReport out;
    const Stack& stack = m->design.layout.stack;
    const int steps = static_cast<int>(files.size() + m->layers.size()) + 1;
    int before = 0;
    const auto goOn = [&](int done) { return !progress || progress(before + done, steps); };

    // --- read -----------------------------------------------------------------------------------------
    std::vector<Opened> opened(files.size());
    onThreads(static_cast<int>(files.size()), goOn, [&](int i) {
        const BoardFile& file = files[static_cast<std::size_t>(i)];
        Opened& to = opened[static_cast<std::size_t>(i)];
        if (isTable(file.name)) {
            return;
        }
        try {
            to.art = readArtwork(file);
            const bool plated = to.art.role.startsWith(QLatin1String("Plated")), unplated = to.art.role.startsWith(QLatin1String("NonPlated"));
            to.isDrill = to.art.drill || plated || unplated; // some write holes as a picture
            to.plated = plated || unplated ? std::optional(plated) : std::nullopt;
        } catch (const std::exception& e) {
            to.error = QString::fromUtf8(e.what());
        }
    });
    before = static_cast<int>(files.size());

    struct Made {
        QString file;
        Area image;
        Length step = 0;
    };
    std::map<Layer, Made> made;
    std::vector<const Opened*> drills;
    std::optional<read::Within> edge;
    QString edgeFile;
    std::set<Layer> unread;
    bool lostHoles = false, lostSome = false; // it is not known which
    for (std::size_t i = 0; i < opened.size(); ++i) {
        Opened& file = opened[i];
        const QString& name = files[i].name;
        if (isTable(name)) {
            continue;
        }
        const std::optional<Layer> meant = layerNamed(name, stack);
        if (!file.error.isEmpty()) {
            out.findings << m->finding(FileFault::Unreadable, name, meant, QObject::tr("%1 cannot be read. %2").arg(name, file.error));
            if (looksDrilled(name)) {
                lostHoles = true;
            } else if (meant) {
                unread.insert(*meant);
            } else {
                lostSome = true;
            }
            continue;
        }
        if (!file.art.plot.unknown.empty()) {
            out.findings << m->finding(FileFault::Unreadable, name, meant, QObject::tr("%1 has a command this program does not know: %2. What it draws may be missing here.")
                                                                               .arg(name, QString::fromStdString(file.art.plot.unknown.front()).left(60)));
        }
        if (file.isDrill) {
            drills.push_back(&file);
            out.compared << name;
            continue;
        }
        file.layer = layerOf(file.art.role, stack);
        if (!file.layer) {
            if (file.art.role.startsWith(QLatin1String("Copper"))) {
                out.findings << m->finding(FileFault::SecondFile, name, std::nullopt, QObject::tr("%1 is for a layer that this board does not have: %2.").arg(name, file.art.role));
            } else {
                out.others << name;
            }
            continue;
        }
        if (meant && *meant != *file.layer) {
            out.findings << m->finding(FileFault::Misnamed, name, meant, QObject::tr("The name of %1 says \"%2\", and the file itself \"%3\".")
                                                                             .arg(name, State::titleOfLayer(*meant), State::titleOfLayer(*file.layer)));
        }
        out.compared << name;
        if (file.layer->kind == LayerKind::Outline) {
            if (edge) {
                out.findings << m->finding(FileFault::SecondFile, name, file.layer, QObject::tr("%1 and %2 both hold the edge of the board.").arg(edgeFile, name));
                continue;
            }
            edge = read::withinLines(file.art.plot, read::kSame + file.art.plot.step);
            edgeFile = name;
            continue;
        }
        if (const auto known = made.find(*file.layer); known != made.end()) {
            out.findings << m->finding(FileFault::SecondFile, name, file.layer,
                                       QObject::tr("%1 and %2 are both for the layer \"%3\".").arg(known->second.file, name, State::titleOfLayer(*file.layer)));
            continue;
        }
        made[*file.layer] = {name, file.art.image, file.art.plot.step};
    }

    // --- where they count from ------------------------------------------------------------------------
    const Area& board = m->design.form.shape->board;
    Point origin = m->options.origin.value_or(m->design.layout.origin);
    if (!m->options.origin && !m->options.own) {
        const auto told = [&](const Area& wanted, const Area& picture) {
            if (wanted.empty() || picture.empty()) {
                return false;
            }
            const Bounds a = wanted.bounds(), b = picture.bounds();
            const Point by = a.low - b.low, high = a.high - b.high;
            if (std::abs(by.x - high.x) > 20'000 || std::abs(by.y - high.y) > 20'000) {
                return false; // it is not the same
            }
            // Places that files round are not taken for another origin.
            origin = std::abs(by.x - origin.x) <= 20'000 && std::abs(by.y - origin.y) <= 20'000 ? origin : by;
            return true;
        };
        bool known = edge && told(board, edge->area);
        for (const int i : m->copper) {
            const Wanted& w = m->layers[static_cast<std::size_t>(i)];
            if (const auto it = made.find(w.layer); !known && it != made.end()) {
                known = told(w.whole, it->second.image);
            }
        }
        if (origin != m->design.layout.origin) {
            out.origin = origin;
        }
    }

    // --- layer by layer -------------------------------------------------------------------------------
    for (const Wanted& w : m->layers) {
        if (!made.contains(w.layer) && !unread.contains(w.layer) && !lostSome && (w.needsFile || !w.whole.empty())) {
            out.findings << m->finding(FileFault::NoFile, {}, w.layer, QObject::tr("There is no file for the layer \"%1\".").arg(State::titleOfLayer(w.layer)));
        }
    }
    std::vector<QList<FileFinding>> found(m->layers.size());
    std::vector<std::vector<State::Seen>> seen(m->layers.size());
    std::vector<char> usable(m->layers.size());
    std::vector<Area> onBoard(m->layers.size());
    onThreads(static_cast<int>(m->layers.size()), goOn, [&](int n) {
        const auto i = static_cast<std::size_t>(n);
        const Wanted& w = m->layers[i];
        if (const auto it = made.find(w.layer); it != made.end()) {
            onBoard[i] = it->second.image.moved(origin);
            usable[i] = m->compareLayer(w, it->second.file, onBoard[i], it->second.step, found[i], seen[i]);
        }
    });
    before += static_cast<int>(m->layers.size());
    for (const QList<FileFinding>& list : found) {
        out.findings << list;
    }

    // --- holes ----------------------------------------------------------------------------------------
    std::vector<read::Bore> bores;
    std::vector<QString> boreFiles;
    const auto boreText = [&](const read::Bore& b) {
        const QString size = b.from == b.to ? m->lengthText(b.size)
                                            : QObject::tr("%1 wide and %2 long").arg(m->lengthText(b.size), m->lengthText(b.size + std::llround(std::hypot(static_cast<double>(b.to.x - b.from.x), static_cast<double>(b.to.y - b.from.y)))));
        return b.plated ? QObject::tr("%1, plated").arg(size) : size;
    };
    const auto boreName = [&](int i) {
        const WantedBore& b = m->bores[static_cast<std::size_t>(i)];
        return !b.name.isEmpty() ? b.name : b.of.kind == Thing::Kind::Via ? QObject::tr("the hole of %1").arg(m->nameOf(b.of)) : QObject::tr("the hole in %1").arg(m->nameOf(b.of));
    };
    std::vector<read::Bore> wanted;
    for (const WantedBore& b : m->bores) {
        wanted.push_back(b.bore);
    }
    bool holesLie = false;
    for (const Opened* file : drills) {
        std::vector<read::Bore> own = read::boresOf(file->art.plot);
        for (read::Bore& b : own) {
            b.from = b.from + origin, b.to = b.to + origin;
        }
        if (std::ranges::none_of(file->art.plot.shapes, [](const read::Shape& s) { return s.plated.has_value(); })) {
            if (file->plated) {
                std::ranges::for_each(own, [&](read::Bore& b) { b.plated = *file->plated; });
            } else {
                takePlating(own, wanted);
            }
        }
        if (!own.empty() && std::ranges::all_of(own, [&](const read::Bore& b) { return b.plated == own.front().plated; })) {
            const bool plated = own.front().plated;
            std::vector<read::Bore> same, others;
            for (const read::Bore& b : wanted) {
                (b.plated == plated ? same : others).push_back({b.from, b.to, b.size, plated});
            }
            if (!read::boreFaults(same, own, read::kSame + file->art.plot.step).empty()) {
                if (!others.empty() && read::boreFaults(others, own, read::kSame + file->art.plot.step).empty()) {
                    out.findings << m->finding(FileFault::Hole, file->art.name, std::nullopt,
                                               plated ? QObject::tr("%1 says that its holes are plated. In the layout they are not.").arg(file->art.name)
                                                      : QObject::tr("%1 says that its holes are not plated. In the layout they are.").arg(file->art.name));
                    holesLie = true;
                    continue;
                }
                if (const auto lie = read::lieOf(same, own, read::kSame + file->art.plot.step); lie && !lie->isPlain() && own.size() > 1) {
                    out.findings << m->finding(FileFault::Lies, file->art.name, std::nullopt, m->lieText(file->art.name, *lie));
                    holesLie = true;
                    continue;
                }
            }
        }
        bores.insert(bores.end(), own.begin(), own.end());
        boreFiles.insert(boreFiles.end(), own.size(), file->art.name);
    }
    Length step = 0;
    for (const Opened* file : drills) {
        step = std::max(step, file->art.plot.step);
    }
    std::vector<Area> milled; // round holes that are drawn into the edge instead
    bool noPlated = false;    // what joins the layers is not there: then nothing can be said of what it joins
    if (drills.empty() && !wanted.empty() && !lostHoles && !lostSome) {
        out.findings << m->finding(FileFault::NoFile, {}, std::nullopt, QObject::tr("There is no file for the holes."));
    } else if (!holesLie && !lostHoles) {
        constexpr int kMost = 100;
        int count = 0;
        const auto faults = read::boreFaults(wanted, bores, read::kSame + step);
        for (const bool plated : {true, false}) { // a whole file that is not there says it better than each of its holes
            const auto isIt = [&](const read::BoreFault& f) { return f.kind == read::BoreFault::Kind::Missing && wanted[static_cast<std::size_t>(f.wanted)].plated == plated; };
            const auto all = std::ranges::count(wanted, plated, &read::Bore::plated);
            if (all > 0 && std::ranges::count_if(faults, isIt) == all && std::ranges::none_of(bores, [&](const read::Bore& b) { return b.plated == plated; })) {
                out.findings << m->finding(FileFault::NoFile, {}, std::nullopt, plated ? QObject::tr("There is no file for the plated holes.") : QObject::tr("There is no file for the holes without plating."));
                count = -1 - static_cast<int>(plated);
                noPlated = noPlated || plated;
            }
        }
        const int lost = count < 0 ? -count - 1 : -1; // 1: the plated ones, 0: the others
        count = 0;
        for (const read::BoreFault& f : faults) {
            using Kind = read::BoreFault::Kind;
            const read::Bore& b = f.wanted >= 0 ? wanted[static_cast<std::size_t>(f.wanted)] : bores[static_cast<std::size_t>(f.made)];
            if (f.kind == Kind::Missing && lost == static_cast<int>(b.plated)) {
                continue;
            }
            if (f.kind == Kind::Missing && !b.plated && b.from == b.to && edge && !edge->area.moved(origin).contains(b.from)) {
                milled.push_back(Area::circle(b.from, b.size / 2));
                continue;
            }
            if (++count > kMost) {
                continue;
            }
            QString text;
            switch (f.kind) {
            case Kind::Missing: text = QObject::tr("Missing: %1, %2.").arg(boreName(f.wanted), boreText(b)); break;
            case Kind::TooMany: text = QObject::tr("There is a hole that the layout does not have: %1, at %2.").arg(boreText(b), m->placeText(b.from)); break;
            case Kind::Moved: text = QObject::tr("Moved by %2: %1.").arg(boreName(f.wanted), m->lengthText(f.by)); break;
            case Kind::Size: text = QObject::tr("Of another size: %1. It should be %2, and is %3.").arg(boreName(f.wanted), m->lengthText(b.size), m->lengthText(bores[static_cast<std::size_t>(f.made)].size)); break;
            case Kind::Plating: text = b.plated ? QObject::tr("Not plated, and it should be: %1.").arg(boreName(f.wanted)) : QObject::tr("Plated, and it should not be: %1.").arg(boreName(f.wanted)); break;
            }
            FileFinding& row = out.findings.emplace_back(m->finding(FileFault::Hole, f.made >= 0 ? boreFiles[static_cast<std::size_t>(f.made)] : QString(), std::nullopt, text));
            row.at = State::middleOf([&] { Bounds box; box.add(b.from), box.add(b.to); return box; }());
            row.item = f.wanted >= 0 ? m->bores[static_cast<std::size_t>(f.wanted)].of.item : QUuid();
        }
        if (count > kMost) {
            out.findings << m->finding(FileFault::Hole, {}, std::nullopt, QObject::tr("%1 more differences between the holes.").arg(count - kMost));
        }
    }

    // --- the edge -------------------------------------------------------------------------------------
    const Layer outline{LayerKind::Outline};
    if (!edge) {
        if (!unread.contains(outline) && !lostSome) {
            out.findings << m->finding(FileFault::NoFile, {}, outline, QObject::tr("There is no file for the edge of the board."));
        }
    } else if (edge->open) {
        FileFinding& f = out.findings.emplace_back(m->finding(FileFault::Edge, edgeFile, outline, QObject::tr("The edge of the board is not closed: a line ends at %1.").arg(m->placeText(*edge->open + origin))));
        f.at = *edge->open + origin;
    } else {
        const Area is = edge->area.moved(origin), should = milled.empty() ? board : board.subtract(milled);
        const auto patches = read::patchesBetween(should, is, read::kSame, 30);
        if (const auto lie = patches.all.empty() ? std::nullopt : read::lieOf(should, is); lie) {
            out.findings << m->finding(FileFault::Lies, edgeFile, outline, m->lieText(edgeFile, *lie));
        } else {
            for (const read::Patch& p : patches.all) {
                FileFinding& f = out.findings.emplace_back(m->finding(FileFault::Edge, edgeFile, outline,
                                                                      (p.missing ? QObject::tr("The board is smaller than in the layout, by up to %1, at %2.") : QObject::tr("The board is larger than in the layout, by up to %1, at %2."))
                                                                          .arg(m->lengthText(p.width), m->placeText(p.at))));
                f.at = p.at, f.width = p.width;
            }
        }
    }

    // --- what is joined -------------------------------------------------------------------------------
    if (std::ranges::all_of(m->copper, [&](int i) { return usable[static_cast<std::size_t>(i)] != 0; })) {
        std::vector<Pieces> pieces;
        std::vector<State::Seen> patches;
        for (const int i : m->copper) {
            pieces.emplace_back(std::move(onBoard[static_cast<std::size_t>(i)]));
            patches.insert(patches.end(), seen[static_cast<std::size_t>(i)].begin(), seen[static_cast<std::size_t>(i)].end());
        }
        const read::Joined is(std::move(pieces), drills.empty() || holesLie || lostHoles || noPlated ? std::span<const read::Bore>(wanted) : std::span<const read::Bore>(bores));
        const read::Joined& should = *m->joined;
        struct Group {
            std::map<int, const Thing*> parts; // of the other side, each with something in it; a pad where there is one
            void add(int part, const Thing& thing) {
                const Thing*& known = parts[part];
                if (!known || (known->kind != Thing::Kind::Pad && thing.kind == Thing::Kind::Pad)) {
                    known = &thing;
                }
            }
        };
        std::map<int, Group> bySheet, byFile;
        std::map<int, std::set<QString>> names;
        for (std::size_t layer = 0; layer < m->copper.size(); ++layer) {
            for (const Thing& thing : m->layers[static_cast<std::size_t>(m->copper[layer])].things) {
                const int a = should.at(static_cast<int>(layer), thing.inside), b = is.at(static_cast<int>(layer), thing.inside);
                if (a >= 0 && b >= 0) {
                    bySheet[a].add(b, thing);
                    byFile[b].add(a, thing);
                    names[b].insert(m->nets.value(thing.net));
                }
            }
        }
        const auto whereIs = [&](const read::Joined& in, int group, bool missing, const Thing* other) {
            const auto it = std::ranges::find_if(patches, [&](const State::Seen& s) { return s.missing == missing && in.at(s.layer, s.at) == group; });
            return it != patches.end() ? it->at : other->inside;
        };
        constexpr int kMost = 60;
        int count = 0;
        for (const auto& [group, of] : byFile) {
            if (of.parts.size() > 1 && ++count <= kMost) {
                const Thing *a = of.parts.begin()->second, *b = std::next(of.parts.begin())->second;
                FileFinding& f = out.findings.emplace_back(m->finding(FileFault::Joined, {}, std::nullopt, QObject::tr("%1 and %2 are one piece of copper. In the layout they are apart.").arg(m->nameOf(*a), m->nameOf(*b))));
                f.at = whereIs(is, group, false, a);
                f.item = a->item;
            }
        }
        count = 0;
        for (const auto& [group, of] : bySheet) {
            if (of.parts.size() > 1 && ++count <= kMost) {
                const Thing *a = of.parts.begin()->second, *b = std::next(of.parts.begin())->second;
                FileFinding& f = out.findings.emplace_back(m->finding(FileFault::Cut, {}, std::nullopt, QObject::tr("Nothing joins %1 and %2. In the layout they are joined.").arg(m->nameOf(*a), m->nameOf(*b))));
                f.at = whereIs(should, group, true, a);
                f.item = a->item;
            }
        }
        if (m->options.own) {
            std::set<std::pair<QString, int>> told;
            for (const Opened& file : opened) {
                const int layer = file.layer ? copperIndex(stack, *file.layer) : -1;
                if (layer < 0) {
                    continue;
                }
                for (const read::Shape& s : file.art.plot.shapes) {
                    const auto n = s.attributes.find(".N");
                    if (n == s.attributes.end() || n->second.empty() || s.kind == read::Shape::Region) {
                        continue;
                    }
                    const Point at = (s.kind == read::Shape::Flash ? s.at : s.edge.start) + origin;
                    const int group = is.at(layer, at);
                    const auto known = names.find(group);
                    const QString name = QString::fromStdString(n->second.front());
                    if (known != names.end() && !known->second.contains(name) && told.size() < 60 && told.insert({name, group}).second) {
                        const QString really = known->second.begin()->isEmpty() ? QObject::tr("no net") : *known->second.begin();
                        FileFinding& f = out.findings.emplace_back(m->finding(FileFault::NetName, file.art.name, file.layer, QObject::tr("%1 calls copper of %2 \"%3\".").arg(file.art.name, really, name)));
                        f.at = at;
                    }
                }
            }
        }
    }

    // --- tables ---------------------------------------------------------------------------------------
    for (const BoardFile& file : files) {
        if (!isTable(file.name)) {
            continue;
        }
        const auto table = tableFindings(m->design, file.bytes, m->options.own ? std::optional(origin) : std::nullopt);
        (table ? out.compared : out.others) << file.name;
        for (const TableFinding& t : table.value_or(std::vector<TableFinding>())) {
            FileFinding& f = out.findings.emplace_back(m->finding(t.placement ? FileFault::Placement : FileFault::PartsList, file.name, std::nullopt, t.text));
            f.at = t.at;
            f.item = t.item;
        }
    }
    std::ranges::stable_sort(out.findings, {}, &FileFinding::fault);
    if (!goOn(1)) {
        refuse(QObject::tr("Stopped."));
    }
    return out;
}

QString summaryOf(const FileReport& report) {
    const auto errors = std::ranges::count(report.findings, FindingWeight::Error, &FileFinding::weight);
    const auto warnings = report.findings.size() - errors;
    const qsizetype files = report.compared.size();
    if (report.findings.isEmpty()) {
        return QObject::tr("%1 files show the board as it is in the layout").arg(files);
    }
    return QObject::tr("%1 in %2 files").arg(electrical::countedFindings(errors, warnings)).arg(files);
}

} // namespace bl::board
