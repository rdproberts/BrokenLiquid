#include "board/BoardImport.h"
#include "board/StepBoard.h"

#include "assembly/AssemblyModel.h"
#include "doc/BoardFit.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <set>

namespace bl::board {
namespace {
using doc::BoardShape;
using planar::Point;
using std::string;

[[noreturn]] void refuse(const QString& reason) { throw std::runtime_error(reason.toStdString()); }

QString mm(int64_t n) { return QString::number(planar::toMm(n), 'g', 10); }
QString q(const string& s) { return QString::fromStdString(s); }

using Lost = std::map<string, string>;

enum class Change { Added, Removed, Renamed };

// Reserve id matches in a separate pass. Otherwise a new footprint can take the old one's
// reference before the renamed original is reached. `used` has the names of all holes and parts of before.
template <class Items, class Key, class Compare, class Say>
void match(const Items& before, Items& after, std::set<string>& used, Key key, Compare compare, Say say, Lost& lost) {
    using Item = typename Items::value_type;
    std::map<string, const Item*> ids;
    std::map<string, std::vector<const Item*>> refs; // several parts can have the same one
    // Copies of a part can have pads with the same ids. Such an id says nothing.
    std::map<string, int> before_, after_;
    for (const auto& old : before) ++before_[old.sourceId];
    for (const auto& now : after) ++after_[now.sourceId];
    for (const auto& old : before) {
        if (!old.sourceId.empty() && before_[old.sourceId] == 1 && after_[old.sourceId] <= 1) ids[old.sourceId] = &old;
        refs[old.reference].push_back(&old);
    }
    std::map<const Item*, const Item*> matches;
    std::set<const Item*> paired;
    for (const auto& now : after) {
        if (auto it = ids.find(now.sourceId); it != ids.end() && paired.insert(it->second).second)
            matches[&now] = it->second;
    }
    for (const bool sameSpot : {true, false}) {
        for (const auto& now : after) {
            if (matches.contains(&now)) continue;
            for (const auto* old : refs[now.reference]) {
                if ((sameSpot && old->at != now.at) || !paired.insert(old).second) continue;
                matches[&now] = old;
                break;
            }
        }
    }
    for (auto& now : after) {
        const auto* old = matches[&now];
        if (old) {
            key(now) = key(*old);
            if (old->reference != now.reference) say(Change::Renamed, *old, now);
            compare(*old, now);
        } else {
            key(now) = distinctName(used, now.reference);
            say(Change::Added, now, now);
        }
    }
    for (const auto& old : before) {
        if (!paired.contains(&old)) {
            say(Change::Removed, old, old);
            lost[key(old)] = old.reference;
        }
    }
}

QString said(Change change, const string& before, const string& now) {
    switch (change) {
    case Change::Added: return QObject::tr("%1 added").arg(q(now));
    case Change::Removed: return QObject::tr("%1 removed").arg(q(before));
    case Change::Renamed: return QObject::tr("%1 renamed to %2").arg(q(before), q(now));
    }
    return {};
}

using Contours = std::map<string, std::tuple<Point, Point, std::optional<Point>>>;
constexpr std::string_view kSlot = "outline.slot."; // a long hole of a part, not the outline

Contours contours(const BoardShape& board) {
    Contours result;
    const auto add = [&](const auto& loop) {
        for (const auto& e : loop) result["outline." + e.id] = {std::min(e.start, e.end), std::max(e.start, e.end), e.via};
    };
    add(board.outline);
    for (const auto& cut : board.cutouts) add(cut);
    return result;
}

void affected(const doc::PartModel& part, const QUuid& feature, const Assemblies& open, const Lost& lost,
              const BoardShape& after, QStringList& lines) {
    if (lost.empty()) return;
    const auto prefix = doc::namingKey(feature) + "/Board/";
    const auto removed = [&](const string& face) -> QString {
        if (!face.starts_with(prefix)) return {};
        const auto name = face.substr(prefix.size(), face.find_first_of("/^", prefix.size()) - prefix.size());
        auto it = lost.find(name);
        return it == lost.end() ? QString() : q(it->second);
    };
    const auto target = [&](const kernel::FaceRef& face, const kernel::EdgeRef& edge) {
        for (const auto* key : {&face.name, &edge.face1, &edge.face2}) {
            if (auto name = removed(*key); !name.isEmpty()) return name;
        }
        return QString();
    };
    for (const auto& s : part.sketches) {
        if (s.face) {
            const auto name = removed(s.face->name);
            if (!name.isEmpty()) lines << QObject::tr("Sketch %1 loses %2").arg(s.name, name);
        }
    }
    for (const auto* a : open) {
        for (const auto& mate : a->mates) {
            for (const auto& ref : mate.refs) {
                const auto* c = a->component(ref.component);
                if (!c || c->fileId != part.fileId) continue;
                const auto name = target(ref.face, ref.edge);
                if (!name.isEmpty()) lines << QObject::tr("Mate %1 loses %2").arg(mate.name, name);
            }
        }
        for (const auto& c : a->components) {
            if (!c.part) continue;
            for (const auto& link : c.part->external) {
                if (link.frozen || link.sourceFile != part.fileId) continue;
                if (link.kind == doc::ExternalReference::Kind::BoardFit && link.datum.feature == feature) {
                    const auto* f = c.part->feature(link.feature);
                    if (!f || !f->boardFit) continue;
                    for (const auto& p : f->boardFit->places) {
                        if (!lost.contains(p.key)) continue;
                        if (std::ranges::any_of(after.placements, [&](const auto& item) {
                                return item.identity() == p.key;
                            })) continue;
                        lines << (f->boardFit->keepMissing ? QObject::tr("%1 in %2 keeps the shape for %3")
                                                           : QObject::tr("%1 in %2 leaves out %3"))
                                     .arg(c.part->featureName(*f), c.name, q(p.label));
                    }
                    continue;
                }
                auto name = removed(link.face.name);
                for (const auto& edge : link.edges) {
                    if (!name.isEmpty()) break;
                    name = target({}, edge);
                }
                if (name.isEmpty()) continue;
                const auto* f = c.part->feature(link.feature);
                const auto label = f ? c.part->featureName(*f) : link.id.toString();
                lines << QObject::tr("Link %1 in %2 loses %3").arg(label, c.name, name);
            }
        }
    }
}

} // namespace

const doc::Feature& linkedBoard(const doc::PartModel& part, const QUuid& id) {
    for (const auto& f : part.features) {
        if ((id.isNull() || f.id == id) && f.board && f.board->link) return f;
    }
    refuse(QObject::tr("Choose a Board feature made from a file."));
}

Snapshot previewReload(const doc::PartModel& part, const QUuid& id, const Assemblies& open, Progress progress, int plate) {
    const auto& f = linkedBoard(part, id);
    const auto& before = *f.board;
    auto options = before.link->options;
    if (plate) options.plate = plate;
    auto after = std::make_shared<BoardShape>(*fromFile(q(before.link->path), options, progress));
    QStringList lines, parts, holes;
    if (!after->plateFaces.empty()) matchStepBoard(before, *after, lines);
    auto imported = before.areas;
    std::erase_if(imported, [](const auto& a) { return !a.sketch.isNull(); });
    if (imported != after->areas) lines << QObject::tr("Keep-outs or height limits changed");
    for (const auto& area : before.areas)
        if (!area.sketch.isNull()) after->areas.push_back(area);
    after->showAreas = before.showAreas;
    after->connectors = before.connectors;
    Lost lost;
    std::set<string> used{"top", "bottom"};
    for (const auto& hole : before.holes) used.insert(hole.name);
    for (const auto& placement : before.placements) used.insert(placement.identity());
    if (before.thickness != after->thickness)
        lines << QObject::tr("Thickness changed from %1 to %2 mm").arg(mm(before.thickness), mm(after->thickness));
    const auto moved = [&](const auto& a, const auto& b) {
        const auto d = b.at - a.at;
        return QObject::tr("%1 moved %2 mm").arg(q(b.reference), mm(std::llround(std::hypot(double(d.x), double(d.y)))));
    };
    // What the holes of a part do with it is said once, for the part.
    std::set<string> told;
    const auto tell = [&](const auto&... changed) {
        (told.insert({changed.sourceId.empty() ? changed.reference : changed.sourceId, changed.reference}), ...);
    };
    match(before.placements, after->placements, used, [](auto& p) -> auto& { return p.key; },
          [&](const auto& a, const auto& b) {
              const auto name = q(b.reference);
              const auto turn = std::remainder(b.angle - a.angle, 360.);
              const bool turned = std::abs(turn) > 1e-9;
              if (a.at != b.at) parts << moved(a, b);
              if (turned) parts << QObject::tr("%1 turned %2°").arg(name).arg(turn);
              if (a.bottom != b.bottom) parts << QObject::tr("%1 changed sides").arg(name);
              if (a.at != b.at || turned || a.bottom != b.bottom) tell(a, b);
              if (a.value != b.value)
                  parts << QObject::tr("%1 value changed from %2 to %3").arg(name, q(a.value), q(b.value));
              if (a.kind != b.kind)
                  parts << QObject::tr("%1 kind changed from %2 to %3").arg(name, q(a.kind), q(b.kind));
              const bool shape = a.profile != b.profile || (a.profile.empty() && a.body != b.body);
              if (shape) lost[a.identity()] = a.reference;
              if (!std::ranges::equal(a.pins, b.pins, [](const auto& x, const auto& y) {
                      return x.number == y.number && x.name == y.name && x.signal == y.signal && x.at == y.at;
                  })) parts << QObject::tr("%1 pins or nets changed").arg(name);
              if (shape || a.low != b.low || a.high != b.high || a.height != b.height || a.offset != b.offset)
                  parts << QObject::tr("%1 shape changed").arg(name);
          },
          [&](Change change, const auto& a, const auto& b) {
              parts << said(change, a.reference, b.reference);
              tell(a, b);
          }, lost);
    std::map<Change, int> vias;
    int viasMoved = 0;
    match(before.holes, after->holes, used, [](auto& h) -> auto& { return h.name; },
          [&](const auto& a, const auto& b) {
              if (a.at != b.at) {
                  if (b.owner == "via") ++viasMoved;
                  else if (!told.contains(b.owner)) holes << moved(a, b);
              }
              if (a.diameter != b.diameter || a.plated != b.plated)
                  holes << QObject::tr("%1 hole changed to %2 mm, %3").arg(q(b.reference), mm(b.diameter),
                      b.plated ? QObject::tr("plated") : QObject::tr("unplated"));
          },
          [&](Change change, const auto& a, const auto& b) {
              if (b.owner == "via") ++vias[change];
              else if (!told.contains(b.owner)) holes << said(change, a.reference, b.reference);
          }, lost);
    if (viasMoved) holes << QObject::tr("%n via(s) moved", nullptr, viasMoved);
    if (vias[Change::Added]) holes << QObject::tr("%n via(s) added", nullptr, vias[Change::Added]);
    if (vias[Change::Removed]) holes << QObject::tr("%n via(s) removed", nullptr, vias[Change::Removed]);

    const auto oldEdges = contours(before), newEdges = contours(*after);
    bool outline = false;
    std::set<string> longHoles;
    const auto differs = [&](const string& name) {
        if (!name.starts_with(kSlot)) {
            outline = true;
            return;
        }
        const auto slot = name.substr(kSlot.size(), name.rfind('.') - kSlot.size()); // J1.2
        if (!told.contains(slot.substr(0, slot.find('.')))) longHoles.insert(slot);
    };
    for (const auto& [name, edge] : oldEdges) {
        const auto now = newEdges.find(name);
        if (now == newEdges.end()) lost[name] = name;
        if (now == newEdges.end() || now->second != edge) differs(name);
    }
    for (const auto& [name, edge] : newEdges) {
        if (!oldEdges.contains(name)) differs(name);
    }
    for (const auto& slot : longHoles) holes << QObject::tr("Slot %1 changed").arg(q(slot));
    if (outline) lines.prepend(QObject::tr("Outline changed"));
    lines << holes << parts;
    affected(part, f.id, open, lost, *after, lines);
    for (const auto& line : lines) after->link->messages.push_back(line.toStdString());
    return after;
}

QUuid applyBoard(doc::Document& part, Snapshot board, const QUuid& replace) {
    const bool create = replace.isNull();
    const auto id = create ? QUuid::createUuid() : replace;
    if (!create) linkedBoard(part.model(), id);
    const auto title = create ? QObject::tr("Board from File") : QObject::tr("Reload Board");
    const auto changed = part.transact(title, [&](doc::PartModel& m) {
        if (create) {
            doc::Feature f;
            f.id = id;
            f.type = doc::FeatureType::Board;
            f.name = QObject::tr("Board%1").arg(++m.boardCount);
            if (m.rollback < 0) m.features.push_back(f);
            else {
                m.features.insert(m.features.begin() + m.rollback, f);
                ++m.rollback;
            }
        }
        m.feature(id)->board = board;
        return true;
    }, [&](const doc::PartModel& m) {
        const auto* built = m.feature(id);
        if (built->state == doc::FeatureState::Error) refuse(built->message);
        if (built->state != doc::FeatureState::Ok && built->state != doc::FeatureState::Warning)
            refuse(QObject::tr("Unsuppress the board and roll forward before reloading."));
        return true;
    });
    if (!changed) refuse(QObject::tr("The board could not be changed."));
    return id;
}

QString newBoardFile(const QString& source) {
    const QFileInfo info(source);
    const auto stem = info.absoluteDir().filePath(info.completeBaseName());
    auto path = stem + ".blpart";
    for (int i = 2; QFileInfo::exists(path); ++i) path = stem + QStringLiteral("-%1.blpart").arg(i);
    return path;
}

void saveBoardPart(Snapshot board, const QString& target) {
    if (QFileInfo::exists(target) || !target.endsWith(".blpart", Qt::CaseInsensitive))
        refuse(QObject::tr("Choose a new .blpart file for the board."));
    doc::Document part(doc::DocumentType::Part, QFileInfo(target).completeBaseName());
    applyBoard(part, std::move(board));
    QString error;
    if (!doc::savePart(part.model(), target, &error)) refuse(error);
}

} // namespace bl::board
