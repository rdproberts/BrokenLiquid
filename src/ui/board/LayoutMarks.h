#pragma once

// What is wrong with the outline and the keep-outs of a board, what is not wholly on it, and where copper that was drawn with
// the rules switched off breaks one, marked over its layout.
// Usable without a window, like the layout page.

#include "board/BoardDocument.h"
#include "ui/electrical/CanvasPage.h"

#include <QPainter>

#include <algorithm>
#include <vector>

namespace bl::ui {

class LayoutMarks {
public:
    void follow(const board::BoardDocument& document, const board::Parts& parts);
    void paint(QPainter& painter, const SheetWindow& window, const QColor& alarm) const;
    bool isEmpty() const { return m_faults.empty() && m_outside.empty() && m_broken.empty(); }

private:
    struct Around { // a line round something, or along it
        std::vector<planar::Point> points;
        bool closed = false;
        planar::Bounds box;
        planar::Length width = 0; // of a track
    };
    static constexpr std::size_t kMost = 4000; // painted at once: with more of them in sight, some say as much as all

    std::vector<board::Fault> m_faults;
    std::vector<Around> m_outside;
    std::vector<planar::Point> m_broken;
};

inline void LayoutMarks::follow(const board::BoardDocument& document, const board::Parts& parts) {
    const board::Design& design = document.design();
    const QList<board::Fault> faults = board::faultsOf(design.form);
    m_faults.assign(faults.begin(), faults.end());
    std::erase_if(m_faults, [](const board::Fault& f) { return f.kind == board::Fault::Kind::Empty; }); // it is nowhere
    m_outside.clear();
    for (const QUuid& id : document.outside()) {
        Around mark;
        if (const board::Placement* p = design.layout.placements.find(id)) {
            const QList<planar::Point> courtyard = parts.courtyard(*p);
            mark.points.assign(courtyard.begin(), courtyard.end());
            mark.closed = true;
            if (mark.points.size() < 3) { // round its pads
                planar::Bounds box;
                box.add(p->place.at);
                for (const board::PlacedPad& pad : parts.pads(*p)) {
                    const planar::Length half = std::max(pad.pad.size.x, pad.pad.size.y) / 2;
                    box.add(pad.pad.at - planar::Point{half, half});
                    box.add(pad.pad.at + planar::Point{half, half});
                }
                mark.points = {box.low, {box.high.x, box.low.y}, box.high, {box.low.x, box.high.y}};
            }
        } else if (const board::Track* t = design.layout.tracks.find(id)) {
            mark.points = board::along(*t);
            mark.width = t->width;
        } else if (const board::Via* v = design.layout.vias.find(id)) {
            mark.points = board::arcPoints(v->at, v->at + planar::Point{v->size / 2, 0}, v->at + planar::Point{v->size / 2, 0});
            mark.closed = true;
        } else if (const board::Drawing* d = design.layout.drawings.find(id)) {
            const planar::Bounds box = board::areaOf(d->print).bounds();
            mark.points = {box.low, {box.high.x, box.low.y}, box.high, {box.low.x, box.high.y}};
            mark.closed = true;
        }
        for (const planar::Point p : mark.points) {
            mark.box.add(p);
        }
        m_outside.push_back(std::move(mark));
    }
    m_broken.clear();
    const auto look = [&](const QUuid& id, planar::Point middle) {
        if (const auto breaches = document.check().at(id); !breaches.empty()) { // it may have been put right since
            m_broken.push_back(breaches.front().other ? breaches.front().found.first : middle);
        }
    };
    for (const board::Track& t : design.layout.tracks) {
        if (t.overrideRule) {
            look(t.id, t.over.value_or(planar::Point{(t.from.x + t.to.x) / 2, (t.from.y + t.to.y) / 2}));
        }
    }
    for (const board::Via& v : design.layout.vias) {
        if (v.overrideRule) {
            look(v.id, v.at);
        }
    }
}

inline void LayoutMarks::paint(QPainter& painter, const SheetWindow& window, const QColor& alarm) const {
    if (isEmpty()) {
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    const auto pixel = [&](planar::Point p) { return window.pixel({planar::toMm(p.x), planar::toMm(p.y)}); };
    planar::Bounds seen;
    seen.add({planar::fromMm(window.seen.x0), planar::fromMm(window.seen.y0)});
    seen.add({planar::fromMm(window.seen.x1), planar::fromMm(window.seen.y1)});
    std::size_t count = 0;
    for (const Around& mark : m_outside) {
        if (mark.box.low.x > seen.high.x || mark.box.high.x < seen.low.x || mark.box.low.y > seen.high.y || mark.box.high.y < seen.low.y) {
            continue;
        }
        if (++count > kMost) {
            break;
        }
        QPolygonF line;
        for (const planar::Point p : mark.points) {
            line << pixel(p);
        }
        if (mark.closed) {
            painter.setPen(QPen(alarm, 2.0));
            painter.drawPolygon(line);
        } else { // a dashed line along the middle: the track itself is still to be seen
            painter.setPen(QPen(alarm, std::clamp(0.4 * planar::toMm(mark.width) * window.scale, 1.5, 6.0), Qt::DashLine, Qt::FlatCap));
            painter.drawPolyline(line);
        }
    }
    painter.setPen(QPen(alarm, 2.4));
    for (const planar::Point p : m_broken) {
        const QPointF at = pixel(p);
        painter.drawLine(at - QPointF(6, 6), at + QPointF(6, 6));
        painter.drawLine(at - QPointF(6, -6), at + QPointF(6, -6));
    }
    QFont font = painter.font();
    font.setPixelSize(13);
    font.setBold(true);
    painter.setFont(font);
    const auto flag = [&](QPointF at) {
        painter.setPen(QPen(alarm, 2.0));
        painter.setBrush(QColor(20, 26, 34, 200));
        painter.drawEllipse(at, 9.0, 9.0);
        painter.drawText(QRectF(at - QPointF(9, 9), QSizeF(18, 18)), Qt::AlignCenter, QStringLiteral("!"));
        painter.setBrush(Qt::NoBrush);
    };
    for (const board::Fault& fault : m_faults) {
        const QPointF at = pixel(fault.at);
        if (fault.kind == board::Fault::Kind::Gap && fault.to != fault.at) {
            const QPointF to = pixel(fault.to);
            painter.setPen(QPen(alarm, 1.6, Qt::DashLine));
            painter.drawLine(at, to);
            if (QLineF(at, to).length() > 20.0) {
                flag(to);
            }
        }
        flag(at);
    }
    painter.restore();
}

} // namespace bl::ui
