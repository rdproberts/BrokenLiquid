#include "board/FormEdit.h"

#include "doc/PartModel.h"
#include "sketch/Sketch.h"

#include <algorithm>

namespace bl::board {

namespace {

using Kind = Property::Kind;

bool refuse(QString* why, const QString& reason) {
    if (why) {
        *why = reason;
    }
    return false;
}

Property told(const char* key, const QString& label, Kind kind, QVariant value) { return {QLatin1String(key), label, kind, std::move(value), {}, true}; }
QVariant nm(Length length) { return QVariant::fromValue<qint64>(length); }

} // namespace

QString sideOf(const KeepOut& k) {
    const bool top = k.layers.contains(Layer{LayerKind::Copper, false}), bottom = k.layers.contains(Layer{LayerKind::Copper, true});
    return k.layers.isEmpty() || (top && bottom) ? QStringLiteral("both") : top ? QStringLiteral("top") : bottom ? QStringLiteral("bottom") : QStringLiteral("inner");
}

void setSide(KeepOut& k, const QString& side) {
    if (side != sideOf(k)) {
        k.layers = side == QLatin1String("top") ? QList<Layer>{{LayerKind::Copper, false}} : side == QLatin1String("bottom") ? QList<Layer>{{LayerKind::Copper, true}} : QList<Layer>();
    }
}

QString problemWith(const KeepOut& k) {
    if (!k.tracks && !k.vias && !k.areas && !k.parts) {
        return QObject::tr("Choose what is kept out: tracks, vias, copper areas or parts.");
    }
    if (k.height < 0 || k.height > planar::kLimit) {
        return QObject::tr("The height of the parts that may stand there is between 0 and %1 mm. 0: none may.").arg(planar::toMm(planar::kLimit));
    }
    return {};
}

// --- properties --------------------------------------------------------------------------------------------

std::vector<QList<Property>> formProperties(const Design& design, const QSet<QUuid>& ids) {
    std::vector<QList<Property>> out;
    const auto shape = design.form.shape;
    if (!shape) {
        return out;
    }
    if (ids.contains(shape->sketch)) {
        QList<Property> list;
        if (!shape->loops.empty() && shape->loops[0].kind == FormLoop::Kind::Edge) {
            planar::Bounds box;
            for (const Point p : shape->loops[0].ring) {
                box.add(p);
            }
            list << told("board.width", QObject::tr("Width"), Kind::Length, nm(box.high.x - box.low.x))
                 << told("board.height", QObject::tr("Height"), Kind::Length, nm(box.high.y - box.low.y));
        }
        const auto cuts = std::ranges::count(shape->loops, FormLoop::Kind::CutOut, &FormLoop::kind);
        list << told("board.thickness", QObject::tr("Thickness"), Kind::Length, nm(design.layout.stack.thickness()))
             << told("board.cutouts", QObject::tr("Cut-outs"), Kind::Count, static_cast<int>(cuts))
             << told("board.holes", QObject::tr("Holes"), Kind::Count, static_cast<int>(shape->holes.size()));
        out.push_back(std::move(list));
    }
    std::vector<const BoardHole*> holes;
    for (const BoardHole& hole : shape->holes) {
        if (ids.contains(hole.id)) {
            holes.push_back(&hole);
        }
    }
    if (holes.empty()) {
        return out;
    }
    const auto common = [&](auto&& of) { // none when they differ
        const QVariant first = of(*holes.front());
        return std::ranges::all_of(holes, [&](const BoardHole* h) { return of(*h) == first; }) ? first : QVariant();
    };
    const Point origin = design.layout.origin;
    QList<Property> list;
    list << Property{QStringLiteral("hole.name"), QObject::tr("Name"), Kind::Text, common([](const BoardHole& h) { return QVariant(h.name); }), {}, holes.size() > 1};
    list << Property{QStringLiteral("hole.size"), QObject::tr("Diameter"), Kind::Length, common([](const BoardHole& h) { return nm(h.size); }), {}, false};
    list << Property{QStringLiteral("hole.plated"), QObject::tr("Plated"), Kind::Flag, common([](const BoardHole& h) { return QVariant(h.plated); }), {}, false};
    if (std::ranges::all_of(holes, &BoardHole::isSlot)) {
        list << told("hole.length", QObject::tr("Length"), Kind::Length, common([](const BoardHole& h) {
            return nm(h.size + std::llround(std::hypot(static_cast<double>(h.to.x - h.from.x), static_cast<double>(h.to.y - h.from.y))));
        }));
    }
    list << told("hole.x", QObject::tr("Place X"), Kind::Length, common([&](const BoardHole& h) { return nm((h.from.x + h.to.x) / 2 - origin.x); }))
         << told("hole.y", QObject::tr("Place Y"), Kind::Length, common([&](const BoardHole& h) { return nm((h.from.y + h.to.y) / 2 - origin.y); }));
    out.push_back(std::move(list));
    return out;
}

bool isFormProperty(const QString& key) { return key.startsWith(QLatin1String("hole.")); }

bool setFormProperty(BoardDocument& board, const QSet<QUuid>& ids, const QString& key, const QVariant& value, QString* why) {
    HoleChange change;
    if (key == QLatin1String("hole.name")) {
        change.name = value.toString();
    } else if (key == QLatin1String("hole.size")) {
        change.size = value.toLongLong();
    } else if (key == QLatin1String("hole.plated")) {
        change.plated = value.toBool();
    } else {
        return false;
    }
    QMap<QUuid, HoleChange> changes;
    if (const auto shape = board.design().form.shape) {
        for (const BoardHole& hole : shape->holes) {
            if (ids.contains(hole.id)) {
                changes.insert(hole.id, change);
            }
        }
    }
    return changeHoles(board, changes, why);
}

// --- changes -----------------------------------------------------------------------------------------------

bool startForm(BoardDocument& board, const QString& label, const FormStart& start, QString* why) {
    if (!start.sketch) {
        return refuse(why, start.error.isEmpty() ? QObject::tr("There are no lines for an outline.") : start.error);
    }
    return board.form().edit(label, [&](doc::PartModel& sketches, Design& design) {
        setOutline(sketches, design.form, *start.sketch, start.holes);
        for (const FormStart::Area& area : start.areas) {
            KeepOut k = area.keepOut;
            k.id = addSketch(sketches, k.name.isEmpty() ? QStringLiteral("Keep-out1") : k.name, *area.sketch);
            design.layout.keepOuts.put(k);
        }
        return true;
    }, why);
}

bool changeHoles(BoardDocument& board, const QMap<QUuid, HoleChange>& changes, QString* why) {
    QString reason;
    const bool done = board.form().edit(changes.size() == 1 ? QObject::tr("Change Hole") : QObject::tr("Change Holes"), [&](doc::PartModel& sketches, Design& design) {
        const auto shape = design.form.shape;
        for (auto it = changes.cbegin(); it != changes.cend() && reason.isEmpty(); ++it) {
            const BoardHole* hole = shape ? shape->hole(it.key()) : nullptr;
            reason = hole ? changeHole(sketches, design.form, *hole, it.value()) : QObject::tr("The hole is not there any more.");
        }
        return reason.isEmpty();
    }, why);
    return done || (reason.isEmpty() ? false : refuse(why, reason));
}

QUuid putKeepOut(BoardDocument& board, const KeepOut& keepOut, const std::shared_ptr<sketch::Sketch>& sketch, QString* why) {
    if (const QString wrong = problemWith(keepOut); !wrong.isEmpty()) {
        refuse(why, wrong);
        return {};
    }
    const KeepOut* there = board.design().layout.keepOuts.find(keepOut.id);
    if (there && !sketch) {
        board.transact(QObject::tr("Change Keep-out"), [&](Design& design) {
            KeepOut now = keepOut;
            now.outline = there->outline;
            design.layout.keepOuts.put(std::move(now));
            return true;
        });
        return keepOut.id;
    }
    if (!sketch) {
        refuse(why, QObject::tr("The keep-out has no lines."));
        return {};
    }
    QUuid id = keepOut.id;
    const bool done = board.form().edit(there ? QObject::tr("Change Keep-out") : QObject::tr("New Keep-out"), [&](doc::PartModel& sketches, Design& design) {
        KeepOut now = keepOut;
        if (doc::SketchFeature* s = there ? sketches.sketch(id) : nullptr) {
            sketch::Sketch fresh = *sketch;
            fresh.goOnFrom(s->sketch.nextId());
            s->sketch = std::move(fresh);
        } else {
            id = addSketch(sketches, now.name.isEmpty() ? (now.height > 0 ? QStringLiteral("Height limit1") : QStringLiteral("Keep-out1")) : now.name, *sketch);
        }
        now.id = id;
        now.outline.clear();
        design.layout.keepOuts.put(std::move(now));
        return true;
    }, why);
    return done ? id : QUuid();
}

bool removeFromForm(BoardDocument& board, const QSet<QUuid>& ids, QString* why) {
    const Design& now = board.design();
    const auto shape = now.form.shape;
    int keepOuts = 0, holes = 0;
    bool outline = false, locked = false;
    for (const QUuid& id : ids) {
        const KeepOut* k = now.layout.keepOuts.find(id);
        locked = locked || (k && k->locked);
        keepOuts += k && !k->locked;
        holes += shape && shape->hole(id);
        outline = outline || (!id.isNull() && id == now.form.outline);
    }
    if (keepOuts + holes == 0 && !outline) {
        return locked ? refuse(why, QObject::tr("The keep-out is locked.")) : false;
    }
    const QString label = outline ? QObject::tr("Delete Outline") : holes == 0 ? QObject::tr("Delete Keep-out") : QObject::tr("Delete Hole");
    return board.form().edit(label, [&](doc::PartModel& sketches, Design& design) {
        for (const QUuid& id : ids) {
            if (const KeepOut* k = design.layout.keepOuts.find(id); k && !k->locked) {
                design.layout.keepOuts.remove(id);
                removeSketch(sketches, id);
            }
        }
        if (outline) {
            removeSketch(sketches, design.form.outline);
            design.form.outline = {};
            design.form.holes.clear();
            return true;
        }
        doc::SketchFeature* s = sketches.sketch(design.form.outline);
        for (const FormLoop& loop : shape ? shape->loops : std::vector<FormLoop>()) {
            const auto hole = std::ranges::find_if(shape->holes, [&](const BoardHole& h) {
                return ids.contains(h.id) && std::ranges::any_of(loop.lines, [&](const FormLine& l) { return l.curve == h.curve; });
            });
            if (s && hole != shape->holes.end()) {
                for (const FormLine& line : loop.lines) {
                    s->sketch.remove(line.curve);
                }
            }
        }
        return true;
    }, why);
}

} // namespace bl::board
