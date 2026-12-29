#include "doc/Board.h"

#include "doc/Rebuild.h"
#include "fabrication/read/Drill.h"
#include "fabrication/read/Gerber.h"

#include <QFile>
#include <QObject>
#include <QRegularExpression>

#include <cmath>
#include <stdexcept>
#include <vector>

namespace bl::doc {
namespace {

QString read(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
    QByteArray data = file.readAll();
    if (data.startsWith("\xEF\xBB\xBF")) { // a byte order mark, as some editors put before the text
        data.remove(0, 3);
    }
    return QString::fromUtf8(data);
}

void check(bool ok) {
    if (!ok) {
        throw std::runtime_error(QObject::tr("Check the board layer, drill tools, units and coordinate format.")
                                     .toStdString());
    }
}

using fabrication::read::Edge;
using fabrication::read::Shape;
using planar::toMm;

void outlineEdge(sketch::Sketch& sketch, const Edge& e) {
    if (!e.centre) {
        if (e.start == e.end) return; // a dot
        sketch.addLine(toMm(e.start.x), toMm(e.start.y), toMm(e.end.x), toMm(e.end.y));
        return;
    }
    const auto c = *e.centre;
    const auto radius = [&](planar::Point p) { return std::hypot(toMm(p.x - c.x), toMm(p.y - c.y)); };
    check(std::abs(radius(e.start) - radius(e.end)) < 0.01);
    if (e.start == e.end) {
        sketch.addCircle(toMm(c.x), toMm(c.y), radius(e.start));
    } else {
        const auto a = e.clockwise ? e.end : e.start, b = e.clockwise ? e.start : e.end;
        sketch.addArc(toMm(c.x), toMm(c.y), toMm(a.x), toMm(a.y), toMm(b.x), toMm(b.y));
    }
}

void outlineArea(sketch::Sketch& sketch, const planar::Area& area) {
    for (const auto& ring : area.rings()) {
        auto a = ring.back();
        for (auto b : ring) {
            outlineEdge(sketch, {a, b});
            a = b;
        }
    }
}

// A command nobody knows matters only when it has a place on the board.
void complete(const fabrication::read::Plot& plot) {
    for (const auto& command : plot.unknown) check(command.find_first_of("XY") == command.npos);
}

void profile(sketch::Sketch& sketch, const QString& data) {
    const auto plot = fabrication::read::gerber(data.toStdString());
    complete(plot);
    for (const auto& item : plot.shapes) {
        // A flashed block describes artwork. Its internal strokes need not be profile edges.
        if (item.fromBlock) {
            throw std::runtime_error(QObject::tr("The board outline is drawn with repeated blocks of apertures, which cannot be "
                                                 "read. Export the outline as plain lines and arcs.").toStdString());
        }
        if (item.kind == Shape::Stroke) {
            outlineEdge(sketch, item.edge);
        } else if (item.kind == Shape::Region) {
            for (const auto& contour : item.contours) {
                for (const auto& edge : contour) outlineEdge(sketch, edge);
            }
        } // a flash marks a spot, and is no edge
    }
    check(!sketch.curves().empty());
}

void slot(sketch::Sketch& sketch, planar::Point a, planar::Point b, planar::Length width) {
    const auto along = b - a;
    const double half = 0.5 * double(width) / std::hypot(double(along.x), double(along.y));
    const planar::Point side{std::llround(-double(along.y) * half), std::llround(double(along.x) * half)};
    outlineEdge(sketch, {a - side, b - side});
    outlineEdge(sketch, {b - side, b + side, b});
    outlineEdge(sketch, {b + side, a + side});
    outlineEdge(sketch, {a + side, a - side, a});
}

void holes(sketch::Sketch& sketch, const QString& data) {
    const auto plot = fabrication::read::drill(data.toStdString());
    complete(plot);
    const auto& items = plot.shapes;
    for (size_t i = 0, next = 0; i < items.size(); i = next) {
        const auto& item = items[i];
        next = i + 1;
        // Strokes that go on where the one before ended make one opening.
        while (next < items.size() && item.kind == Shape::Stroke && items[next].kind == Shape::Stroke &&
               items[next].edge.start == items[next - 1].edge.end) ++next;
        if (item.kind == Shape::Flash || (next == i + 1 && !item.edge.centre && item.edge.start == item.edge.end)) {
            sketch.addCircle(toMm(item.at.x), toMm(item.at.y), toMm(item.diameter) / 2);
        } else if (next == i + 1 && !item.edge.centre) {
            slot(sketch, item.edge.start, item.edge.end, item.diameter);
        } else {
            std::vector<planar::Area> parts;
            for (size_t k = i; k < next; ++k) parts.push_back(items[k].polygons());
            outlineArea(sketch, planar::Area::join(parts));
        }
    }
}

} // namespace

QString boardLayer(const QString& file) {
    const QRegularExpression attr(R"(TF\.FileFunction,([^*%]+))", QRegularExpression::CaseInsensitiveOption);
    return attr.match(read(file)).captured(1);
}

sketch::Sketch readBoard(const QString& outline, const QString& drills) {
    sketch::Sketch sketch;
    profile(sketch, read(outline));
    if (!drills.isEmpty()) holes(sketch, read(drills));
    return sketch;
}

QUuid insertBoard(PartModel& model, sketch::Sketch outline) {
    auto& s = model.sketches.emplace_back();
    s.sketch = std::move(outline);
    s.name = QStringLiteral("Sketch%1").arg(++model.sketchCount);
    s.planeName = QStringLiteral("Front Plane");
    s.plane = standardPlane(0);
    Feature entry;
    entry.id = s.id;
    entry.type = FeatureType::Sketch;
    if (model.rollback >= 0 && model.rollback <= int(model.features.size())) {
        model.features.insert(model.features.begin() + model.rollback, entry);
        ++model.rollback;
    } else {
        model.features.push_back(entry);
    }
    return s.id;
}

} // namespace bl::doc
