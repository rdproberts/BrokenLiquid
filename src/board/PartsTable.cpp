#include "board/PartsTable.h"

#include "board/PageEdit.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace bl::board {
namespace {

using drawing::Box2;
using drawing::Item;
using drawing::Layer;
using drawing::P2;
using drawing::TextAlign;

constexpr double kText = 2.5, kLine = 1.45 * kText, kAir = 0.4 * kText, kSide = 0.8 * kText; // mm: beside a text
constexpr double kBeside = 6.0;  // between two halves of a table
constexpr double kBorder = 3.0;  // kept free along the border
constexpr double kNarrowest = 12.0;

double widthOf(const QString& text) { return drawing::textWidth(text, kText); }

} // namespace

// The list as texts: a row for the headings, then one for each kind of part.
struct TextTable {
    std::vector<QStringList> rows;
    std::vector<bool> middle; // columns of numbers
    std::vector<double> widths; // of the columns, in mm, as far as they are not too wide
    qsizetype references = -1;  // which column has them
};

std::shared_ptr<const TextTable> textsOf(const Design& design) {
    const std::vector<PartsRow> parts = partsOf(design, design.list.notFitted);
    QStringList columns = design.list.columns;
    if (!columns.contains(column::kDoNotFit)) {
        columns << column::kDoNotFit;
    }
    std::vector<QStringList> filled;
    QStringList shown;
    for (const QString& key : std::as_const(columns)) { // those nobody filled in take no room
        QStringList cells{titleOf(key).toUpper()};
        bool any = parts.empty() && key != column::kDoNotFit;
        for (const PartsRow& row : parts) {
            cells << cellOf(design, row, key);
            any = any || !cells.constLast().isEmpty();
        }
        if (any) {
            filled.push_back(std::move(cells));
            shown << key;
        }
    }
    TextTable sheet;
    sheet.references = shown.indexOf(column::kReferences);
    for (const QString& key : std::as_const(shown)) {
        sheet.middle.push_back(key == column::kQuantity);
    }
    for (qsizetype r = 0; r <= static_cast<qsizetype>(parts.size()); ++r) {
        QStringList row;
        for (const QStringList& cells : filled) {
            row << cells.at(r);
        }
        sheet.rows.push_back(std::move(row));
    }
    constexpr double wide = 70.0; // a long list of references is easier to read in lines
    for (const QStringList& cells : filled) {
        double width = 0.0;
        for (const QString& cell : cells) {
            for (qsizetype from = 0; from <= cell.size() && width < wide;) { // each line of it
                const qsizetype to = cell.indexOf(u'\n', from);
                width = std::max(width, widthOf(cell.sliced(from, (to < 0 ? cell.size() : to) - from)) + 2 * kSide);
                from = to < 0 ? cell.size() + 1 : to + 1;
            }
        }
        sheet.widths.push_back(std::min(width, wide));
    }
    return std::make_shared<const TextTable>(std::move(sheet));
}

namespace {

// The text in lines no wider than this. Lines break at a space, a longer word after a stroke or a dash, or else anywhere.
QStringList wrapped(const QString& text, double width) {
    QStringList out;
    for (const QString& paragraph : text.split(u'\n')) {
        QString line = paragraph.trimmed();
        while (widthOf(line) > width && line.size() > 1) {
            qsizetype fits = 1;
            while (fits < line.size() && widthOf(line.first(fits + 1).trimmed()) <= width) {
                ++fits;
            }
            // The text goes on at a space if there is one: "Left/C3" is one name.
            const bool whole = line.at(fits) == u' ';
            qsizetype at = whole ? fits : line.lastIndexOf(u' ', fits - 1) + 1;
            for (qsizetype i = fits; at <= 0 && i > 1; --i) {
                const QChar before = line.at(i - 1);
                at = before == u';' || before == u'/' || before == u'-' ? i : 0;
            }
            at = at > 0 ? at : fits;
            out << line.first(at).trimmed();
            line = line.sliced(at).trimmed();
        }
        out << line;
    }
    return out;
}

// Widths of the columns that together take no more than `most`, if that can be: the widest give way first.
std::vector<double> columnsOf(const TextTable& sheet, double most) {
    std::vector<double> widths = sheet.widths;
    double all = std::accumulate(widths.begin(), widths.end(), 0.0);
    while (all > most) {
        const auto widest = std::ranges::max_element(widths);
        if (widest == widths.end() || *widest <= kNarrowest) {
            break;
        }
        const double less = std::min({all - most, 2.0, *widest - kNarrowest});
        *widest -= less;
        all -= less;
    }
    return widths;
}

struct Paper {
    Box2 area, title;
};
Paper paperOf(const Design& design, const Page& page) {
    const drawing::SheetFormat format = electrical::formatOf(page, design.drafting.standard);
    return {format.area, format.title};
}

class TablePen {
public:
    TablePen(const QUuid& owner, std::vector<Item>& items) : m_owner(owner), m_items(items) {}
    void line(P2 a, P2 b) { m_items.push_back({Layer::Table, m_owner, -1, drawing::Curve2::line(a, b)}); }
    void text(P2 at, const QString& words, TextAlign align) {
        if (!words.isEmpty()) {
            m_items.push_back({Layer::Table, m_owner, -1, drawing::Label{at, words, kText, 0.0, align}});
        }
    }

private:
    QUuid m_owner;
    std::vector<Item>& m_items;
};

// Rows from `from` on, as far as they fit under and beside `at`. `spare`: room kept for a line below them.
LaidTable laid(const TextTable& sheet, const Paper& paper, const electrical::PageTable& table, int from, bool spare) {
    LaidTable out{.id = table.id, .first = from};
    TablePen pen(table.id, out.items);
    const P2 corner{planar::toMm(table.at.x), planar::toMm(table.at.y)};
    const std::vector<double> widths = columnsOf(sheet, std::max(40.0, paper.area.x1 - corner.x));
    const double width = std::accumulate(widths.begin(), widths.end(), 0.0);
    std::vector<std::vector<QStringList>> cells;
    std::vector<double> heights;
    const auto measure = [&](std::size_t r) {
        while (cells.size() <= r) {
            std::vector<QStringList> row;
            qsizetype lines = 1;
            for (std::size_t c = 0; c < widths.size(); ++c) {
                row.push_back(wrapped(sheet.rows[cells.size()].at(static_cast<qsizetype>(c)), widths[c] - 2 * kSide));
                lines = std::max(lines, row.back().size());
            }
            heights.push_back(kLine * static_cast<double>(lines) + 2 * kAir);
            cells.push_back(std::move(row));
        }
        return heights[r];
    };
    const auto draw = [&](std::size_t r, P2 at) {
        double x = at.x;
        for (std::size_t c = 0; c < widths.size(); ++c) {
            const bool middle = r == 0 || sheet.middle[c];
            double y = at.y - kAir - 0.5 * (kLine + kText);
            for (const QString& line : cells[r][c]) {
                if (r > 0 && static_cast<qsizetype>(c) == sheet.references && !line.isEmpty()) {
                    out.references.push_back(out.items.size());
                }
                pen.text({middle ? x + 0.5 * widths[c] : x + kSide, y}, line, middle ? TextAlign::Centre : TextAlign::Left);
                y -= kLine;
            }
            x += widths[c];
        }
        pen.line({at.x, at.y - heights[r]}, {at.x + width, at.y - heights[r]});
    };
    const int count = static_cast<int>(sheet.rows.size()) - 1;
    const double keep = spare ? kLine + 2 * kAir : 0.0;
    int next = from;
    for (double x = corner.x;; x += width + kBeside) {
        const bool overTitle = x + width > paper.title.x0 && x < paper.title.x1 && corner.y > paper.title.y1;
        const double low = (overTitle ? paper.title.y1 : paper.area.y0) + kBorder + keep;
        double y = corner.y - measure(0);
        const bool first = x == corner.x;
        if (!first && next < count && y - measure(static_cast<std::size_t>(next) + 1) < low) {
            break; // no room for one row above the title block
        }
        draw(0, {x, corner.y});
        for (; next < count; ++next) {
            const double high = measure(static_cast<std::size_t>(next) + 1);
            if (y - high < low && !(first && next == from)) { // one row at least, wherever somebody puts it
                break;
            }
            draw(static_cast<std::size_t>(next) + 1, {x, y});
            y -= high;
        }
        pen.line({x, corner.y}, {x + width, corner.y});
        double at = x;
        pen.line({at, corner.y}, {at, y});
        for (const double w : widths) {
            at += w;
            pen.line({at, corner.y}, {at, y});
        }
        out.box.add(P2{x, corner.y});
        out.box.add(P2{x + width, y});
        if (next >= count || x + 2 * width + kBeside > paper.area.x1) {
            break;
        }
    }
    out.rows = next - from;
    out.left = count - next;
    return out;
}

void note(LaidTable& table, const QString& words) {
    TablePen pen(table.id, table.items);
    pen.text({table.box.x0 + kSide, table.box.y0 - kAir - 0.5 * (kLine + kText)}, words, TextAlign::Left);
    table.box.add(P2{table.box.x0, table.box.y0 - kLine - 2 * kAir});
}

} // namespace

std::vector<LaidTable> partsTables(const Design& design, const Page* only, std::shared_ptr<const TextTable> texts) {
    struct At {
        const Page* page;
        int number;
        const electrical::PageTable* table;
    };
    std::vector<At> all;
    bool there = false;
    for (int i = 0; i < design.circuit.pages.size(); ++i) {
        const Page* page = &design.circuit.pages.at(i);
        if (only && only->id == page->id) {
            page = only;
            there = true;
        }
        for (const electrical::PageTable& table : page->tables) {
            all.push_back({page, i, &table});
        }
    }
    if (only && !there) {
        for (const electrical::PageTable& table : only->tables) {
            all.push_back({only, 0, &table});
        }
    }
    std::vector<LaidTable> out;
    if (all.empty()) {
        return out;
    }
    if (!texts) {
        texts = textsOf(design);
    }
    const TextTable& sheet = *texts;
    const int count = static_cast<int>(sheet.rows.size()) - 1;
    int from = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Paper paper = paperOf(design, *all[i].page);
        LaidTable table = laid(sheet, paper, *all[i].table, from, false);
        if (table.left > 0) { // a line below says where the others are
            table = laid(sheet, paper, *all[i].table, from, true);
            note(table, i + 1 < all.size() ? QObject::tr("Continued on %1").arg(all[i + 1].page->name)
                                           : QObject::tr("Rows that do not fit here: %1. Put the parts list on another page as well.").arg(table.left));
        } else if (from >= count && i > 0) {
            note(table, QObject::tr("The whole list is on the pages before"));
        } else if (count == 0) {
            note(table, QObject::tr("The circuit has no parts yet"));
        }
        table.page = all[i].number;
        from += table.rows;
        out.push_back(std::move(table));
    }
    return out;
}

Point tableCorner(const Design& design, const Page& page) {
    const Paper paper = paperOf(design, page);
    const auto grid = [](double mm) { return static_cast<std::int64_t>(planar::fromMm(mm) / electrical::kGrid) * electrical::kGrid; };
    return {grid(paper.area.x0 + kBorder + 2.54), grid(paper.area.y1 - kBorder)};
}

QList<QUuid> addTablePages(Design& design) {
    QList<QUuid> made;
    constexpr int most = 100; // pages
    while (made.size() < most) {
        const std::vector<LaidTable> tables = partsTables(design);
        if (!tables.empty() && tables.back().left == 0) {
            break;
        }
        const QUuid id = addPage(design, made.isEmpty() ? QObject::tr("Parts List") : QObject::tr("Parts List %1").arg(made.size() + 1));
        Page& page = design.circuit.pages.back();
        page.tables.append({QUuid::createUuid(), tableCorner(design, page)});
        made << id;
    }
    return made;
}

} // namespace bl::board
