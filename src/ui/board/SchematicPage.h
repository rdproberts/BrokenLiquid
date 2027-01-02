#pragma once

// One page of a circuit at a time, for the canvas. Usable without a window.

#include "board/BoardDocument.h"
#include "board/Chosen.h"
#include "board/NetEdit.h"
#include "board/Numbering.h"
#include "board/PageEdit.h"
#include "board/PartsTable.h"
#include "ui/board/PageJumps.h"
#include "ui/electrical/CanvasPage.h"

#include <QCoreApplication>
#include <QPointer>

#include <functional>
#include <utility>

namespace bl::ui {

class SchematicPage : public SheetOwner {
    Q_DECLARE_TR_FUNCTIONS(SchematicPage)
public:
    // `update` paints items in another place, as SheetCanvas::updateItems does.
    SchematicPage(board::BoardDocument* document, const CanvasPage& canvas, std::function<void(std::span<const SheetChange>)> update)
        : m_document(document), m_canvas(canvas), m_update(std::move(update)) {
        find();
    }

    mutable PageJumps jumps; // from the page as it was drawn last

    board::BoardDocument* document() const { return m_document; }
    QUuid shown() const { return m_page; }
    void show(const QUuid& page) {
        m_page = page;
        look();
    }
    // After a change of the design. False: the page is gone, and another one is shown.
    bool find() {
        m_moving.clear();
        m_group.clear();
        m_preview.reset();
        m_lit.clear();
        m_pinned.clear();
        m_how = {};
        if (!m_followed.isEmpty()) { // some of it may be gone, or a net may be another one now
            board::Chosen now = m_document->choice().chosen();
            if (m_followed.parts.isEmpty()) {
                now.parts.clear(); // they are selected
            }
            follow(now);
        }
        const auto& pages = m_document->circuit().pages;
        if (board::pageAt(m_document->circuit(), m_page) >= 0) {
            return true;
        }
        m_page = pages.isEmpty() ? QUuid() : pages.front().id;
        return false;
    }

    bool available() const override { return m_document && !m_document->circuit().pages.isEmpty(); }

    QStringList pageNames() const override {
        QStringList names;
        for (const board::Page& page : m_document->circuit().pages) {
            names << page.name;
        }
        return names;
    }

    int pageIndex() const override { return std::max(0, board::pageAt(m_document->circuit(), m_page)); }
    void activatePage(int index) override { show(m_document->circuit().pages.at(index).id); }

    SheetPage page() const override {
        const board::Design& design = m_document->design();
        const board::Page& page = here();
        SheetPage out;
        jumps.setMarks(board::SignalPlaces(design).marksOn(pageIndex()));
        out.display = board::displayOf(design, pageIndex(), m_document->title(), jumps.marks());
        const QSet<QUuid> ids = electrical::idsOn(page);
        out.ids = {ids.begin(), ids.end()};
        // A symbol can be picked anywhere inside it, not only on its lines.
        const auto inside = [&](const electrical::Symbol* symbol, int unit, const electrical::Pose& pose, const QUuid& id) {
            if (symbol && unit <= symbol->units.size()) {
                out.interiors.emplace_back(id, roomOf(*symbol, unit, pose));
            }
        };
        QHash<QUuid, const board::Component*> parts;
        for (const board::Component& c : design.circuit.components) {
            parts.insert(c.id, &c);
        }
        const QHash<QUuid, QString> wrong = board::referenceProblems(design.circuit);
        for (const electrical::PlacedSymbol& s : page.symbols) {
            if (wrong.contains(s.part)) { // another part is called the same
                out.marked.insert(electrical::textId(s.id, QStringLiteral("reference")), QColor(214, 58, 42));
            }
        }
        if (!page.tables.isEmpty()) {
            for (const board::LaidTable& table : board::partsTables(design, &page)) {
                if (table.page == pageIndex()) {
                    out.interiors.emplace_back(table.id, table.box);
                }
            }
        }
        for (const electrical::BlockUse& u : page.uses) {
            drawing::Box2 box;
            box.add(mm(u.at));
            box.add(mm(u.at + u.size));
            out.interiors.emplace_back(u.id, box);
        }
        for (const electrical::PlacedSymbol& s : page.symbols) {
            const board::Component* c = parts.value(s.part);
            inside(c ? design.symbols->find(c->symbol) : nullptr, s.unit, s.pose, s.id);
        }
        for (const electrical::Supply& s : page.supplies) {
            inside(design.symbols->find(s.symbol), 1, s.pose, s.id);
        }
        return out;
    }

    // Not the texts of symbols that are among them: these go along anyway.
    QList<QUuid> chosen(const QList<QUuid>& ids) const override {
        const QSet<QUuid> all(ids.begin(), ids.end());
        QList<QUuid> out;
        for (const QUuid& id : ids) {
            if (const auto text = board::textOf(m_document->design(), here(), id); !text || !all.contains(text->symbol)) {
                out << id;
            }
        }
        return out;
    }

    // Texts go anywhere; what wires meet stays on the grid.
    bool onGrid(const QList<QUuid>& ids) const override {
        return !std::ranges::all_of(ids, [&](const QUuid& id) { return board::textOf(m_document->design(), here(), id).has_value(); });
    }

    // Clicking holds the highlight while moving to another page tab.
    bool light(const QUuid& line, bool pin = false) {
        const bool said = !m_how.problem.isEmpty(); // of a move with the keys
        m_how = {};
        auto nets = m_document->drawn().wireNets.values(line);
        if (pin) m_pinned = nets;
        if (nets.isEmpty()) nets = m_pinned;
        if (nets == m_lit) return said;
        m_lit = nets;
        return true;
    }

    // Lights up what was picked elsewhere, or a pin or a net that was picked here. Nothing: all goes out. A box round what is on this page.
    planar::Bounds follow(const board::Chosen& chosen) {
        m_followed = chosen;
        m_lit = m_pinned = QList<QUuid>(chosen.nets.begin(), chosen.nets.end());
        look();
        return m_shows.box;
    }
    bool isFollowing() const { return !m_followed.isEmpty(); }
    const board::PageShows& shows() const { return m_shows; }
    const QString& told() const { return m_told; }

    void paintOver(QPainter& p, const SheetWindow& window) const override {
        if (!m_preview && m_how.problem.isEmpty() && m_lit.isEmpty() && m_said.isEmpty() && m_followed.isEmpty()) return;
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const auto pixel = [&](planar::Point at) { return window.pixel(mm(at)); };
        p.setPen(QPen(QColor(0, 143, 190), m_preview ? 2 : 3));
        QStringList names;
        if (m_preview) {
            if (!m_group.empty()) {
                p.save();
                p.translate(pixel(m_by));
                p.scale(window.scale, -window.scale);
                drawing::PaintOptions options;
                options.minWidth = 1.0/window.scale;
                options.color = [](const drawing::Item&) { return QColor(0, 113, 160); };
                drawing::paint(p, m_group, options);
                p.restore();
            }
            for (const bool bus : {true, false}) {
                p.setPen(QPen(QColor(0, 143, 190), bus ? std::max(3.0, 0.7 * window.scale) : 2.0));
                for (const auto& l : m_preview->lines)
                    if (l.bus == bus) p.drawLine(pixel(l.from), pixel(l.to));
            }
            p.setBrush(p.pen().color());
            for (const auto& [at, id] : m_dots) p.drawEllipse(pixel(at), 2., 2.);
        } else if (!m_lit.isEmpty()) {
            const auto& map = m_document->drawn().wireNets;
            for (const auto& l : here().lines)
                if (std::ranges::any_of(m_lit, [&](QUuid id) { return map.contains(l.id, id); }))
                    p.drawLine(pixel(l.from), pixel(l.to));
            for (const auto& net : m_document->circuit().nets)
                if (m_lit.contains(net.id)) names << net.name;
        }
        if (!m_preview && !m_followed.isEmpty()) {
            p.setPen(QPen(QColor(0, 143, 190), 2.5));
            p.setBrush(QColor(0, 143, 190, 40));
            for (const drawing::Box2& box : m_frames) {
                p.drawRoundedRect(QRectF(window.pixel({box.x0, box.y1}), window.pixel({box.x1, box.y0})).normalized().adjusted(-5, -5, 5, 5), 4, 4);
            }
            if (m_lit == m_pinned) { // and no other net is under the pointer
                p.setBrush(QColor(0, 143, 190));
                p.setPen(Qt::NoPen);
                for (const planar::Point& end : m_shows.ends) p.drawEllipse(pixel(end), 3.0, 3.0);
                names = QStringList{m_told};
            }
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(board::kChosenPin, 2.5));
            for (const planar::Point& pin : m_shows.pins) p.drawEllipse(pixel(pin), 7.0, 7.0);
        }
        const bool refused = !m_how.problem.isEmpty() || (!m_said.isEmpty() && m_warns);
        const auto text = !m_how.problem.isEmpty() ? m_how.problem : !m_said.isEmpty() ? m_said
                          : m_preview && m_how.joins ? tr("Connects here") : names.join(QStringLiteral(", "));
        if (!text.isEmpty()) {
            const auto box = p.fontMetrics().boundingRect(text).adjusted(-9,-5,9,5);
            const auto at = QRect(QPoint(12,12), box.size());
            p.fillRect(at, refused ? QColor(156,59,25) : QColor(18,71,101));
            p.setPen(Qt::white);
            p.drawText(at, Qt::AlignCenter, text);
        }
        p.restore();
    }

    // A line at the top of the page: what a tool would do there, or a name that is dragged. True: it is another one.
    bool say(const QString& text, bool warns = false) {
        const bool other = text != m_said || warns != m_warns;
        m_said = text;
        m_warns = warns;
        return other;
    }

    void previewMove(const QList<QUuid>& ids, const SheetHit& hit, drawing::P2 by) override {
        const planar::Point to{planar::fromMm(by.x), planar::fromMm(by.y)};
        if (to == m_by) return;
        const QSet<QUuid> moving(ids.begin(), ids.end());
        const auto& design = m_document->design();
        if (m_moving.empty()) {
            auto all = board::withTexts(design, here(), moving);
            for (const auto& l : here().lines) all.insert(l.id);
            for (const auto& j : here().junctions) all.insert(j.id);
            m_moving = m_canvas.itemsOf(all);
            m_grip = {planar::fromMm(hit.at.x), planar::fromMm(hit.at.y)};
        }
        const bool starting = m_by == planar::Point{};
        m_by = to;
        m_how = {};
        m_preview.reset();
        if (to != planar::Point{} && onGrid(ids)) {
            auto draft = design;
            board::moveWired(draft, m_page, moving, {to}, m_how, m_grip);
            m_preview = draft.circuit.pages.at(pageIndex());
            m_dots = electrical::wireDots(*m_preview, board::wireSpace(draft, *m_preview));
            if (board::onlyNames(here(), moving)) tell(draft, moving);
        }
        // Repair the background once, then paint the moving group above
        // it. Repainting every stationary symbol between them costs more.
        if (m_preview && !here().lines.isEmpty()) {
            if (starting) {
                auto blank = m_moving;
                for (auto& change : blank) {
                    if (!isLine(change.item)) m_group.push_back(change.item);
                    change.item.shape = std::vector<drawing::P2>{};
                }
                m_update(blank);
            } else {
                m_update({});
            }
            return;
        }
        m_group.clear();
        auto now = m_moving;
        for (auto& change : now) {
            if (!isLine(change.item))
                change.item = drawing::moved(std::move(change.item), by);
        }
        m_update(now);
    }

    void finishMove(const QList<QUuid>& ids, const SheetHit&, bool keep) override {
        const auto before = std::exchange(m_moving, {});
        m_group.clear();
        const auto by = std::exchange(m_by, planar::Point{});
        m_preview.reset();
        const bool allowed = m_how.problem.isEmpty();
        m_how = {};
        m_known.clear();
        say({});
        if (by != planar::Point{} && (!keep || !allowed || !move(ids, by, m_grip))) m_update(before);
    }

    // The canvas asks for a millimetre, or for ten with Shift.
    void nudge(const QList<QUuid>& ids, drawing::P2 by) override {
        const std::int64_t step = (std::abs(by.x + by.y) > 5.0 ? 10 : 1) * (onGrid(ids) ? electrical::kGrid : electrical::kGrid / 4);
        const auto way = [step](double v) { return v > 0.0 ? step : v < 0.0 ? -step : std::int64_t{0}; };
        move(ids, {way(by.x), way(by.y)});
    }

private:
    static bool isLine(const drawing::Item& item) { return item.layer == drawing::Layer::Wire || item.layer == drawing::Layer::Bus; }
    static drawing::P2 mm(planar::Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }
    const board::Page& here() const { return m_document->circuit().pages.at(pageIndex()); }

    drawing::Box2 roomOf(const electrical::Symbol& symbol, int unit, const electrical::Pose& pose) const { // round its body
        const drawing::Box2 own = electrical::boxOf(symbol.units[unit - 1], m_document->design().drafting.symbols);
        drawing::Box2 box;
        for (const drawing::P2 corner : {drawing::P2{own.x0, own.y0}, drawing::P2{own.x1, own.y1}}) {
            box.add(mm(pose.apply(planar::Point{planar::fromMm(corner.x), planar::fromMm(corner.y)})));
        }
        return box;
    }

    // What of the followed choice is on the page that is shown.
    void look() {
        m_shows = {};
        m_frames.clear();
        m_told.clear();
        if (m_followed.isEmpty() || !available()) {
            return;
        }
        const board::Design& design = m_document->design();
        m_shows = board::shownOn(design, m_document->drawn(), here(), m_followed);
        m_told = board::nameOf(design, m_followed);
        if (m_shows.isEmpty()) {
            if (const int page = board::pageAt(design.circuit, board::pageFor(design, m_document->drawn(), m_followed)); page >= 0) {
                m_told = tr("%1 is on %2").arg(m_told, design.circuit.pages.at(page).name);
            }
            return;
        }
        QHash<QUuid, const electrical::Symbol*> symbols; // by component
        for (const board::Component& c : design.circuit.components) {
            symbols.insert(c.id, m_shows.symbols.isEmpty() ? nullptr : design.symbols->find(c.symbol));
        }
        for (const electrical::PlacedSymbol& s : here().symbols) {
            if (const auto* symbol = symbols.value(s.part); symbol && m_shows.symbols.contains(s.id) && s.unit <= symbol->units.size()) {
                m_frames.push_back(roomOf(*symbol, s.unit, s.pose));
            }
        }
        for (const electrical::BlockUse& u : here().uses) {
            if (m_shows.boxes.contains(u.id)) {
                drawing::Box2 box;
                box.add(mm(u.at));
                box.add(mm(u.at + u.size));
                m_frames.push_back(box);
            }
        }
    }

    bool move(const QList<QUuid>& ids, planar::Point by, std::optional<planar::Point> grip = {}) {
        const QUuid page = m_page; // a change of the design may end with another one shown
        return m_document->transact(tr("Move"), [&](board::Design& design) {
            return board::moveWired(design, page, {ids.begin(), ids.end()}, {by}, m_how, grip);
        });
    }

    // What becomes of the nets when names are put there. Only worked out anew where they come to something else.
    void tell(const board::Design& draft, const QSet<QUuid>& moving) {
        QStringList places;
        const board::Page& page = draft.circuit.pages.at(pageIndex());
        const auto meet = [&](planar::Point at) {
            const auto there = board::meetingAt(m_document->design(), m_document->drawn(), m_page, at);
            places << there.line.toString() + there.pin;
            return there;
        };
        board::Meeting last;
        for (const auto& l : page.labels) if (moving.contains(l.id)) last = meet(l.at);
        for (const auto& m : page.openMarks) if (moving.contains(m.id)) last = meet(m.at);
        const QString key = places.join(QLatin1Char('|')) + QLatin1Char('.');
        if (key == m_known) return;
        m_known = key;
        auto next = draft;
        settle(next);
        const auto effect = board::effectOf(m_document->circuit(), next.circuit);
        say(!effect.empty() ? effect.text() : last.empty() ? tr("On nothing here") : last.name.isEmpty() ? QString() : tr("On %1").arg(last.name),
            !effect.empty());
    }

    QPointer<board::BoardDocument> m_document;
    const CanvasPage& m_canvas;
    std::function<void(std::span<const SheetChange>)> m_update;
    QUuid m_page;
    std::vector<SheetChange> m_moving; // while things are dragged: as they were
    planar::Point m_by, m_grip;
    std::optional<board::Page> m_preview;
    std::vector<drawing::Item> m_group;
    std::map<planar::Point, QUuid> m_dots;
    QList<QUuid> m_lit, m_pinned;
    board::Chosen m_followed;
    board::PageShows m_shows; // of that, on this page
    std::vector<drawing::Box2> m_frames;
    QString m_told;
    electrical::Stretched m_how; // the last move
    QString m_said, m_known;
    bool m_warns = false;
};

} // namespace bl::ui
