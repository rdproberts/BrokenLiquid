#pragma once

// Which of a page's lines run through a place, found by their row or column: a page has thousands of both.

#include "electrical/Page.h"

#include <algorithm>
#include <unordered_map>
#include <vector>

namespace bl::electrical {

class LineIndex {
public:
    // Those that are buses, or those that are wires. They are named by their place in the list.
    LineIndex(const QList<Line>& lines, bool buses) : m_lines(lines) {
        for (int i = 0; i < static_cast<int>(m_lines.size()); ++i) {
            const Line& l = m_lines[i];
            if (l.bus != buses) {
                continue;
            }
            if (l.from.y == l.to.y) {
                m_rows[l.from.y].push_back(i);
            } else if (l.from.x == l.to.x) {
                m_columns[l.from.x].push_back(i);
            } else {
                m_slanted.push_back(i);
            }
        }
    }

    template <class F> void through(Point p, F&& visit) const {
        const auto look = [&](const std::vector<int>& some) {
            for (const int i : some) {
                if (on(m_lines[i], p)) {
                    visit(i);
                }
            }
        };
        if (const auto it = m_rows.find(p.y); it != m_rows.end()) {
            look(it->second);
        }
        if (const auto it = m_columns.find(p.x); it != m_columns.end()) {
            look(it->second);
        }
        look(m_slanted);
    }
    int at(Point p) const { // one of them, or -1
        int found = -1;
        through(p, [&](int i) { found = i; });
        return found;
    }

    static bool on(const Line& l, Point p) {
        const Point along = l.to - l.from, there = p - l.from;
        return std::min(l.from.x, l.to.x) <= p.x && p.x <= std::max(l.from.x, l.to.x) && std::min(l.from.y, l.to.y) <= p.y &&
               p.y <= std::max(l.from.y, l.to.y) && along.x * there.y == along.y * there.x;
    }

private:
    const QList<Line> m_lines; // shared with the page
    std::unordered_map<std::int64_t, std::vector<int>> m_rows, m_columns;
    std::vector<int> m_slanted;
};

} // namespace bl::electrical
