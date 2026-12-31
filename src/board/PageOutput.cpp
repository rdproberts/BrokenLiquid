#include "board/PageOutput.h"

#include "board/PageLook.h"
#include "board/PageMarks.h"
#include "board/PartsTable.h"

#include <QFileInfo>
#include <QObject>
#include <QSet>

#include <algorithm>

namespace bl::board {

using drawing::Box2;
using drawing::Item;
using drawing::P2;

namespace {

// Dark enough to be read on white paper, and apart from each other when printed in grey.
const QColor kSymbolColor(0x8a, 0x1c, 0x1c), kWireColor(0x00, 0x6b, 0x2d), kBusColor(0x12, 0x3f, 0xa8), kNameColor(0x6a, 0x3d, 0x9a);

P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

// What stays the same while the pages are written one after the other, and the links found on them.
struct Book {
    explicit Book(const Design& d, const PagesWanted& wanted) : design(d), places(design), pages(wanted.pages) {
        if (pages.isEmpty()) {
            for (int i = 0; i < design.circuit.pages.size(); ++i) {
                pages << i;
            }
        }
        for (int i = 0; i < pages.size(); ++i) {
            sheets.insert(pages.at(i), i);
        }
        QSet<QUuid> known; // components with a symbol on these pages
        for (const int page : std::as_const(pages)) {
            for (const electrical::PlacedSymbol& s : design.circuit.pages.at(page).symbols) {
                pieces[s.part].append({page, s.id, mm(s.pose.at)});
                known.insert(s.part);
            }
            for (const electrical::Label& l : design.circuit.pages.at(page).labels) {
                names.insert(l.id);
            }
        }
        for (const PartUse& use : usesOf(design.circuit)) {
            if (known.contains(use.component->id)) {
                parts.insert(referenceOf(design.circuit, *use.component, use.path), use.component->id);
            }
        }
        for (const LaidTable& table : partsTables(design)) {
            if (!sheets.contains(table.page)) {
                continue;
            }
            for (const std::size_t i : table.references) {
                const auto& line = std::get<drawing::Label>(table.items[i].shape);
                for (const auto& [part, box] : referencesIn(line)) {
                    listed[table.page].push_back({part, box});
                    if (!rows.contains(part)) {
                        rows.insert(part, {table.page, {}, P2{box.x0, box.y1}});
                    }
                }
            }
        }
    }

    // The references in a line of the parts list whose symbols are there, and where they stand.
    std::vector<std::pair<QUuid, Box2>> referencesIn(const drawing::Label& line) const {
        std::vector<std::pair<QUuid, Box2>> out;
        for (qsizetype from = 0; from < line.text.size();) {
            const qsizetype comma = line.text.indexOf(u',', from), to = comma < 0 ? line.text.size() : comma;
            const QString one = line.text.sliced(from, to - from), name = one.trimmed();
            if (const auto part = parts.constFind(name); part != parts.cend()) {
                drawing::Label label = line;
                label.at.x += drawing::textWidth(line.text.first(from + one.indexOf(name)), line.height);
                label.text = name;
                out.emplace_back(*part, label.box());
            }
            from = to + 1;
        }
        return out;
    }

    void link(int page, const Box2& area, int to, std::optional<P2> at) {
        if (const auto sheet = sheets.constFind(to); sheet != sheets.cend()) {
            extras.links.push_back({sheets.value(page), area, *sheet, at});
        }
    }
    void link(int page, const Box2& area, const SignalPlace& to) {
        link(page, area, to.page, to.item.isNull() ? std::nullopt : std::optional(mm(to.at)));
    }

    drawing::Display sheet(int number, const QString& title) {
        const int page = pages.at(number);
        const Page& on = design.circuit.pages.at(page);
        const std::vector<PageMark> marks = places.marksOn(page);
        drawing::Display display = displayOf(design, page, title, marks);
        // What lies on top comes last: the reader takes that one.
        for (const electrical::BlockUse& box : on.uses) {
            const auto inside = places.inside(box);
            if (!inside) {
                continue;
            }
            Box2 area;
            area.add(mm(box.at));
            area.add(mm(box.at + box.size));
            link(page, area, *inside);
            for (const electrical::BlockPin& pin : box.pins) {
                if (const auto port = places.inside(box, pin.name)) {
                    link(page, nameOf(box, pin).box(), *port);
                }
            }
        }
        for (const PageMark& mark : marks) {
            if (mark.to) {
                link(page, mark.text.box().grown(0.3), *mark.to);
            }
        }
        for (const auto& [part, box] : listed.value(page)) {
            const Piece& piece = pieces.value(part).front();
            link(page, box, piece.page, piece.at);
        }
        QHash<QUuid, std::pair<QUuid, QUuid>> references; // the symbol and its component, by the text
        for (const electrical::PlacedSymbol& s : on.symbols) {
            references.insert(electrical::textId(s.id, QStringLiteral("reference")), {s.id, s.part});
        }
        for (const Item& item : display.items) {
            const auto it = item.layer == drawing::Layer::Symbol ? references.constFind(item.owner) : references.cend();
            if (it == references.cend()) {
                continue;
            }
            const auto& [symbol, part] = *it;
            const QList<Piece> all = pieces.value(part);
            if (all.size() > 1) {
                const qsizetype own = std::ranges::find(all, symbol, &Piece::symbol) - all.begin();
                const Piece& next = all.at((own + 1) % all.size());
                link(page, item.box(), next.page, next.at);
            } else if (const auto row = rows.constFind(part); row != rows.cend()) {
                link(page, item.box(), row->page, row->at);
            }
        }
        return display;
    }

    struct Piece {
        int page = 0;
        QUuid symbol;
        P2 at;
    };
    Design design;
    SignalPlaces places;
    QList<int> pages;
    QHash<int, int> sheets; // where each page is in the file
    QHash<QUuid, QList<Piece>> pieces;
    QHash<QString, QUuid> parts; // by reference
    QHash<int, std::vector<std::pair<QUuid, Box2>>> listed; // references in tables, by page
    QHash<QUuid, Piece> rows;                               // of the parts list
    QSet<QUuid> names;
    drawing::PdfExtras extras;
};

} // namespace

drawing::SheetSet sheetsFor(const Design& design, const QString& title, const PagesWanted& wanted) {
    const auto book = std::make_shared<Book>(design, wanted);
    drawing::SheetSet set{.title = title};
    const QList<Page>& pages = book->design.circuit.pages;
    bool inOrder = true;
    for (int i = 0; i < book->pages.size(); ++i) {
        const int number = book->pages.at(i);
        const Page& page = pages.at(number);
        set.names << page.name;
        const auto block = std::ranges::find(book->design.circuit.blocks, page.block, &Block::id);
        const QString plain = QObject::tr("Page %1").arg(number + 1); // as new pages are called
        QString name = page.name == plain ? plain : QStringLiteral("%1: %2").arg(number + 1).arg(page.name);
        if (block != book->design.circuit.blocks.end()) {
            name += QStringLiteral(" (%1)").arg(block->name);
        }
        book->extras.bookmarks.push_back({name, i});
        book->extras.numbers.push_back(number + 1);
        inOrder = inOrder && number == i;
    }
    if (inOrder) {
        book->extras.numbers.clear();
    }
    set.sheet = [book, title](int i) { return book->sheet(i, title); };
    set.extras = [book] { return book->extras; };
    set.plainLetters = true;
    if (wanted.color) {
        set.color = [book](const Item& item) {
            return item.layer == drawing::Layer::Wire           ? kWireColor
                   : item.layer == drawing::Layer::Bus          ? kBusColor
                   : item.layer != drawing::Layer::Symbol       ? QColor()
                   : book->names.contains(item.owner) ? kNameColor
                                                       : kSymbolColor;
        };
    }
    return set;
}

QStringList exportPages(const Design& design, const QString& title, const QString& path, const PagesWanted& wanted, QString* error) {
    const QString format = QFileInfo(path).suffix().toLower();
    if (!QStringList{QStringLiteral("pdf"), QStringLiteral("svg"), QStringLiteral("dxf"), QStringLiteral("png")}.contains(format)) {
        if (error) {
            *error = QObject::tr("Pages are exported as PDF, SVG, DXF or PNG.");
        }
        return {};
    }
    return drawing::exportSheets(sheetsFor(design, title, wanted), path, error);
}

QList<int> pagesOffPaper(const Design& design, const QList<int>& pages) {
    QList<int> out;
    for (const int number : pages) {
        const Page& page = design.circuit.pages.at(number);
        const drawing::PaperSize& size = drawing::sizeOf(page.paper);
        constexpr double kLeast = 1.0; // mm: how wide a text is drawn is not known better than that
        Box2 paper;
        paper.add(P2{-kLeast, -kLeast});
        paper.add(page.portrait ? P2{size.height + kLeast, size.width + kLeast} : P2{size.width + kLeast, size.height + kLeast});
        if (!std::ranges::all_of(itemsOf(design, page, design.drafting.symbols), [&](const Item& item) { return paper.contains(item.box()); })) {
            out << number;
        }
    }
    return out;
}

QList<int> pagesFrom(const QString& text, int count, QString* error) {
    const auto fail = [&](const QString& why) {
        if (error) {
            *error = why;
        }
        return QList<int>();
    };
    QList<int> pages;
    if (text.trimmed().isEmpty()) {
        for (int i = 0; i < count; ++i) {
            pages << i;
        }
        return pages;
    }
    for (const QString& piece : text.split(u',', Qt::SkipEmptyParts)) {
        const QStringList ends = piece.split(u'-');
        bool isFirst = false, isLast = false;
        const int first = ends.front().trimmed().toInt(&isFirst), last = ends.back().trimmed().toInt(&isLast);
        if (!isFirst || !isLast || ends.size() > 2 || first > last) {
            return fail(QObject::tr("\"%1\" names no pages. Write them as 1-3, 5.").arg(piece.trimmed()));
        }
        if (first < 1 || last > count) {
            return fail(count == 1 ? QObject::tr("There is one page only.") : QObject::tr("There are pages 1 to %1.").arg(count));
        }
        for (int i = first; i <= last; ++i) {
            if (!pages.contains(i - 1)) {
                pages << i - 1;
            }
        }
    }
    return pages.isEmpty() ? fail(QObject::tr("No page is chosen.")) : pages;
}

} // namespace bl::board
