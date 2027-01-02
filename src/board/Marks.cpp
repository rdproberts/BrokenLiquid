#include "board/Marks.h"

#include "board/BoardDocument.h"
#include "board/Check.h"
#include "board/Parts.h"

#include <QDate>
#include <QObject>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bl::board {
namespace {
using planar::toMm;

void require(bool ok, const QString& why) {
    if (!ok)
        throw std::invalid_argument(why.toStdString());
}
QString mm(Length value) {
    return QString::number(toMm(value), 'f', 3);
}

// Columns that stand under each other: all letters of the pen are equally wide.
QString table(const QList<QStringList>& rows) {
    QList<qsizetype> widths;
    for (const QStringList& row : rows) {
        for (qsizetype i = 0; i < row.size(); ++i) {
            if (i == widths.size()) widths << 0;
            widths[i] = std::max(widths[i], row[i].size());
        }
    }
    QStringList lines;
    for (const QStringList& row : rows) {
        QStringList cells;
        for (qsizetype i = 0; i < row.size(); ++i) cells << row[i].leftJustified(widths[i]);
        lines << cells.join(QStringLiteral("  "));
    }
    return lines.join(QLatin1Char('\n'));
}

QString stackTable(const Design& d) {
    const Stack& stack = d.layout.stack;
    QList<QStringList> rows{{"LAYER", "mm"}};
    if (stack.topMask) rows << QStringList{"top-mask", mm(stack.topMask)};
    const QList<Layer> layers = copperLayers(stack);
    for (int i = 0; i < layers.size(); ++i) {
        rows << QStringList{QString::fromStdString(keyOf(layers[i])), mm(stack.copper[i])};
        if (i < stack.between.size()) rows << QStringList{stack.between[i].material, mm(stack.between[i].thickness)};
    }
    if (stack.bottomMask) rows << QStringList{"bottom-mask", mm(stack.bottomMask)};
    return table(rows);
}

QString drillTable(const Design& d) {
    std::map<std::tuple<Length, Length, bool>, int> count; // width and length
    if (d.form.shape) {
        for (const BoardHole& h : d.form.shape->holes) {
            const Point way = h.to - h.from;
            ++count[{h.size, h.size + std::llround(std::hypot(double(way.x), double(way.y))), h.plated}];
        }
    }
    for (const Via& v : d.layout.vias) ++count[{v.hole, v.hole, true}];
    const Parts parts(d);
    for (const Placement& p : d.layout.placements) {
        const Footprint* footprint = parts.footprint(p);
        if (!footprint) continue;
        for (const Pad& pad : footprint->pads) {
            if (const auto& h = pad.hole) ++count[{std::min(h->width, h->height), std::max(h->width, h->height), h->plated}];
        }
    }
    QList<QStringList> rows{{"DRILL mm", "HOLE", "QTY"}};
    for (const auto& [key, n] : count) {
        const auto [width, length, plated] = key;
        rows << QStringList{width == length ? mm(width) : mm(width) + " x " + mm(length), plated ? "plated" : "unplated", QString::number(n)};
    }
    return table(rows);
}

QString wordsOf(const Design& d, const Print& print);

void resolve(const Design& d, Print& print) {
    auto* t = std::get_if<PrintText>(&print.shape);
    if (!t || t->font.isEmpty())
        return;
    t->displayed = t->text.contains('{') ? wordsOf(d, print) : QString();
    t->span = 0;
    if (t->text == "{width}" || t->text == "{depth}") {
        if (!d.form.shape || d.form.shape->board.empty())
            return;
        const auto b = d.form.shape->board.bounds();
        const bool across = t->text == "{width}";
        t->span = across ? b.high.x - b.low.x : b.high.y - b.low.y;
        t->angle = across ? 0 : 90;
        if (across)
            t->at.x = (b.low.x + b.high.x) / 2;
        else
            t->at.y = (b.low.y + b.high.y) / 2;
        t->displayed = mm(t->span) + " mm";
    }
}

QString wordsOf(const Design& d, const Print& print) {
    const auto& t = std::get<PrintText>(print.shape);
    if (t.text == "{layers}")
        return stackTable(d);
    if (t.text == "{drills}")
        return drillTable(d);
    QString words = t.text;
    const auto field = [&](const QString& name, const QString& fallback) {
        for (const auto& f : d.drafting.title)
            if (f.name.compare(name, Qt::CaseInsensitive) == 0 && !f.value.isEmpty())
                return f.value;
        return fallback;
    };
    words.replace("{layer}", QString::fromStdString(keyOf(print.layer)));
    words.replace("{name}", field("Title", "Board"));
    words.replace("{revision}", field("Revision", "-"));
    if (words.contains("{date}"))
        words.replace("{date}", field("Date", QDate::currentDate().toString(Qt::ISODate)));
    return words;
}
} // namespace

void setDay(Design& design, const QDateTime& made) {
    const QString day = (made.isValid() ? made : QDateTime::currentDateTime()).date().toString(Qt::ISODate);
    auto& title = design.drafting.title;
    const auto known = std::ranges::find_if(title, [](const auto& field) { return field.name.compare(QLatin1String("Date"), Qt::CaseInsensitive) == 0; });
    if (known == title.end()) {
        title.push_back({.name = QStringLiteral("Date"), .value = day});
    } else if (known->value.isEmpty()) {
        known->value = day;
    }
}

Print filledIn(const Design& d, Print print) {
    resolve(d, print);
    return print;
}

Length lineMinimum(const Design& d, Layer l) {
    const auto rule = l.kind == LayerKind::Silkscreen ? Rule::SilkWidth
                      : l.kind == LayerKind::Mask     ? Rule::MaskBridge
                                                      : Rule::TrackMin;
    if (l.kind == LayerKind::Notes)
        return 0;
    auto minimum = d.rules.find(rule, {.layer = l});
    return minimum ? minimum->value : 0;
}

void outlineDimensions(Design& d, Point at, Length height, Length width) {
    require(d.form.shape && !d.form.shape->board.empty(),
            QObject::tr("Give the board a closed outline first."));
    for (const auto& field : {QStringLiteral("{width}"), QStringLiteral("{depth}")})
        putMark(d, {{LayerKind::Notes}, PrintText{at, field, height, width, 0, kPen}});
}

void resolveMarks(Design& d) {
    auto& all = d.layout.drawings;
    const auto before = all;
    for (const auto& item : before) {
        const auto* text = std::get_if<PrintText>(&item.print.shape);
        if (!text || text->font.isEmpty() || (!text->text.contains('{') && text->displayed.isNull()))
            continue;
        auto next = item;
        resolve(d, next.print);
        if (next != item)
            all.put(std::move(next));
    }
}

QUuid putMark(Design& d, Print print, bool negative, Length ring) {
    const auto l = print.layer;
    require(l.kind == LayerKind::Mask || l.kind == LayerKind::Silkscreen || l.kind == LayerKind::Notes ||
                (l.kind == LayerKind::Copper && copperIndex(d.layout.stack, l) >= 0),
            QObject::tr("Choose a copper, mask, silkscreen or notes layer on this board."));
    require(!negative || l.kind == LayerKind::Copper,
            QObject::tr("Choose a copper layer to cut a mark out of its filled areas."));
    if (auto* t = std::get_if<PrintText>(&print.shape)) {
        require(
            t->height >= 2 && t->height <= kBoardLimit && t->width >= 2 &&
                (t->width <= t->height || (!t->font.isEmpty() && t->font != kPen)) &&
                std::isfinite(t->angle) && !t->text.trimmed().isEmpty() && t->text.size() <= 4096,
            QObject::tr("Enter a short text, a positive height and a thickness no larger than the height."));
        t->angle = turnOf(t->angle);
        if (t->font.isEmpty())
            t->font = kPen;
        require((t->text != "{width}" && t->text != "{depth}") ||
                    (d.form.shape && !d.form.shape->board.empty()),
                QObject::tr("Give the board a closed outline first."));
        if (t->text.contains('{'))
            resolve(d, print);
    }
    const auto* label = std::get_if<PrintText>(&print.shape);
    const auto bounds = (label ? textInk(*label, l.bottom) : areaOf(print)).bounds();
    require(!bounds.empty() && bounds.low.x >= -kBoardLimit && bounds.low.y >= -kBoardLimit &&
                bounds.high.x <= kBoardLimit && bounds.high.y <= kBoardLimit,
            QObject::tr("Check the mark's size and position inside the board workspace."));
    Drawing drawing{QUuid::createUuid(), std::move(print), false, negative, ring};
    d.layout.drawings.put(drawing);
    return drawing.id;
}

void toolingHole(BoardDocument& board, Point at, Length diameter) {
    const auto& shape = board.design().form.shape;
    require(shape && !shape->board.empty() && diameter >= 2 && diameter <= kBoardLimit,
            QObject::tr("Draw a closed board outline and give the tool a positive diameter."));
    const auto cut = planar::Area::circle(at, diameter / 2);
    require(cut.subtract(shape->board).empty(), QObject::tr("Put the whole tooling hole inside the board."));
    for (const auto& h : shape->holes)
        require(cut.distance(planar::Area::track(h.from, h.to, h.size / 2)) > 0,
                QObject::tr("Move the tooling hole away from the other holes."));
    QString reason;
    const bool ok = board.form().edit(
        QObject::tr("Tooling Hole"),
        [&](doc::PartModel& sketches, Design& d) {
            auto* s = sketches.sketch(d.form.outline);
            if (!s)
                return false;
            s->sketch.addCircle(toMm(at.x), toMm(at.y), toMm(diameter) / 2);
            return true;
        },
        &reason);
    require(ok, reason.isEmpty() ? QObject::tr("Choose a board with an outline sketch.") : reason);
}

Drawing alignmentDot(Point at, Length diameter, Length ring, bool bottom) {
    require(diameter >= 2 && diameter <= kBoardLimit && ring > 0 && ring <= kBoardLimit,
            QObject::tr("An alignment mark needs a diameter and a free ring."));
    return {QUuid::createUuid(), {{LayerKind::Copper, bottom}, PrintLine{at, at, diameter}}, false, false, ring};
}

void checkDot(const Check& check, const Design& d, const Drawing& dot) {
    const auto& line = std::get<PrintLine>(dot.print.shape);
    const auto disc = planar::Area::circle(line.from, line.width / 2 + dot.freeRing);
    require(!d.form.shape || d.form.shape->board.empty() || disc.subtract(d.form.shape->board).empty(),
            QObject::tr("The mark and its free ring have to be wholly on the board."));
    require(check.of(dot).empty(), QObject::tr("Something else is in the free ring of the mark, or too near to it."));
}

void alignmentDots(Design& d, const QList<Point>& centres, Length diameter, Length ring, bool bottom) {
    require(centres.size() == 3, QObject::tr("Give three places."));
    const auto a = centres[1] - centres[0], b = centres[2] - centres[0];
    require(double(a.x) * double(b.y) != double(a.y) * double(b.x), QObject::tr("The three marks must not stand in a line."));
    Design next = d;
    Check check;
    for (const Point at : centres) {
        const Drawing dot = alignmentDot(at, diameter, ring, bottom);
        check.follow(next);
        checkDot(check, next, dot);
        next.layout.drawings.put(dot);
    }
    d.layout = std::move(next.layout);
}

} // namespace bl::board
