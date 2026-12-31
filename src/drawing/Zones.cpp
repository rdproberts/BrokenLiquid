#include "drawing/Zones.h"

#include "drawing/Display.h"

#include <QSet>

#include <algorithm>
#include <cmath>

namespace bl::drawing {
namespace {

struct Mark {
    double at = 0.0;
    QString name;
};

// "4", "B" or "AA"; whatever else stands outside the border names no field.
bool isName(const QString& text) {
    return !text.isEmpty() && text.size() <= 3 && std::ranges::all_of(text, [](QChar c) { return c.isLetterOrNumber(); });
}

// The marks of one side in their order; none unless each name is there once.
std::vector<Mark> sorted(std::vector<Mark> side) {
    std::ranges::sort(side, {}, &Mark::at);
    QSet<QString> names;
    for (const Mark& m : side) {
        names.insert(m.name);
    }
    return side.size() > 1 && names.size() == static_cast<qsizetype>(side.size()) ? side : std::vector<Mark>();
}

} // namespace

QString Zones::Strip::at(double place) const {
    if (names.isEmpty()) {
        return {};
    }
    return names.at(std::ranges::upper_bound(ends, place) - ends.begin());
}

Zones::Zones(const SheetFormat& format) {
    const Box2& area = format.area;
    if (area.isEmpty()) {
        return;
    }
    std::vector<Mark> above, below, left, right;
    for (const FormatText& t : format.texts) {
        const QString name = t.text.trimmed();
        if (!isName(name)) {
            continue;
        }
        const P2 at = Label{t.at, name, t.height, 0.0, t.align, t.width}.box().middle();
        const bool across = at.x > area.x0 && at.x < area.x1, along = at.y > area.y0 && at.y < area.y1;
        if (across && !along) {
            (at.y > area.y1 ? above : below).push_back({at.x, name});
        } else if (along && !across) {
            (at.x < area.x0 ? left : right).push_back({at.y, name});
        }
    }
    // A strip ends where its tick stands: the outer ones are not as wide as the others, so half way between two letters is
    // beside it. Lines inside the border are not asked, they belong to the title block.
    const auto strip = [&](std::vector<Mark> one, std::vector<Mark> other, bool across) {
        one = sorted(std::move(one)), other = sorted(std::move(other));
        const std::vector<Mark>& side = one.size() >= other.size() ? one : other;
        Strip out;
        for (std::size_t i = 0; i < side.size(); ++i) {
            out.names << side[i].name;
            if (i == 0) {
                continue;
            }
            const double middle = 0.5 * (side[i - 1].at + side[i].at);
            double end = middle, off = 0.5 * (side[i].at - side[i - 1].at);
            for (const FormatLine& l : format.lines) {
                const double a = across ? l.a.x : l.a.y, b = across ? l.b.x : l.b.y;
                const double from = across ? std::min(l.a.y, l.b.y) : std::min(l.a.x, l.b.x),
                             to = across ? std::max(l.a.y, l.b.y) : std::max(l.a.x, l.b.x);
                const bool outside = across ? to <= area.y0 + 0.01 || from >= area.y1 - 0.01 : to <= area.x0 + 0.01 || from >= area.x1 - 0.01;
                if (outside && to - from > 0.5 && std::abs(a - b) < 0.01 && std::abs(a - middle) < off) {
                    end = a, off = std::abs(a - middle);
                }
            }
            out.ends.push_back(end);
        }
        return out;
    };
    m_columns = strip(std::move(above), std::move(below), true);
    m_rows = strip(std::move(left), std::move(right), false);
}

QString Zones::at(P2 p) const {
    const QString row = m_rows.at(p.y), column = m_columns.at(p.x);
    return !row.isEmpty() && row.front().isDigit() && !column.isEmpty() && column.front().isLetter() ? column + row : row + column;
}

} // namespace bl::drawing
