#include "board/PageEdit.h"

#include <QObject>

#include <algorithm>

namespace bl::board {

electrical::PinsOf pinsIn(const Design& design) {
    return [&design](const electrical::PlacedSymbol& s) {
        const Component* c = component(design.circuit, s.part);
        return c ? design.symbols->pins(c->symbol, s.unit) : std::span<const Pin>();
    };
}

namespace {

QSet<QUuid> partsOn(const Page& page) {
    QSet<QUuid> parts;
    for (const electrical::PlacedSymbol& s : page.symbols) {
        parts.insert(s.part);
    }
    return parts;
}

} // namespace

int pageAt(const Circuit& circuit, const QUuid& page) {
    const auto it = std::ranges::find(circuit.pages, page, &Page::id);
    return it == circuit.pages.end() ? -1 : static_cast<int>(it - circuit.pages.begin());
}

std::optional<SymbolText> textOf(const Design& design, const Page& page, const QUuid& id) {
    if (id.version() != QUuid::Sha1) { // things have random ones
        return {};
    }
    for (const electrical::PlacedSymbol& s : page.symbols) {
        const Component* c = component(design.circuit, s.part);
        const electrical::Symbol* symbol = c ? design.symbols->find(c->symbol) : nullptr;
        if (!symbol || s.unit > symbol->units.size()) {
            continue;
        }
        for (const electrical::SymbolField& field : symbol->units[s.unit - 1].fields) {
            if (electrical::textId(s.id, field.name) == id) {
                return SymbolText{s.id, field.name};
            }
        }
    }
    return {};
}

QSet<QUuid> withTexts(const Design& design, const Page& page, QSet<QUuid> ids) {
    for (const electrical::PlacedSymbol& s : page.symbols) {
        const Component* c = ids.contains(s.id) ? component(design.circuit, s.part) : nullptr;
        const electrical::Symbol* symbol = c ? design.symbols->find(c->symbol) : nullptr;
        if (symbol && s.unit <= symbol->units.size()) {
            for (const electrical::SymbolField& field : symbol->units[s.unit - 1].fields) {
                ids.insert(electrical::textId(s.id, field.name));
            }
        }
    }
    return ids;
}

electrical::WireSpace wireSpace(const Design& design, const Page& page) {
    electrical::WireSpace space;
    QHash<QUuid, const Component*> parts;
    for (const auto& c : design.circuit.components) parts.insert(c.id, &c);
    for (const auto& s : page.symbols) {
        const auto* c = parts.value(s.part);
        const auto* symbol = c ? design.symbols->find(c->symbol) : nullptr;
        if (!symbol || s.unit < 1 || s.unit > symbol->units.size()) continue;
        const auto& unit = symbol->units[s.unit - 1];
        for (const auto& p : unit.pins) space.pins.insert(s.pose.apply(p.at));
        const auto box = electrical::boxOf(unit, design.drafting.symbols);
        const auto a = s.pose.apply(Point{planar::fromMm(box.x0), planar::fromMm(box.y0)});
        const auto b = s.pose.apply(Point{planar::fromMm(box.x1), planar::fromMm(box.y1)});
        space.boxes.push_back({{std::min(a.x,b.x), std::min(a.y,b.y)}, {std::max(a.x,b.x), std::max(a.y,b.y)}});
    }
    for (const auto& s : page.supplies) space.pins.insert(s.pose.at);
    for (const auto& j : page.junctions) space.pins.insert(j.at);
    for (const auto& b : page.uses) {
        space.boxes.push_back({b.at,b.at+b.size});
        for (const auto& p : b.pins) space.pins.insert(b.at+p.at);
    }
    for (const auto& l : page.labels)
        if (!electrical::isBus(l.text) && space.pins.insert(l.at).second) space.names.insert(l.at);
    return space;
}

bool onlyNames(const Page& page, const QSet<QUuid>& ids) {
    qsizetype count = 0;
    for (const electrical::Label& l : page.labels) {
        count += ids.contains(l.id);
    }
    for (const electrical::OpenMark& m : page.openMarks) {
        count += ids.contains(m.id);
    }
    return count > 0 && count == ids.size();
}

bool moveWired(Design& design, const QUuid& page, const QSet<QUuid>& ids, const electrical::Pose& by,
               electrical::Stretched& how, std::optional<Point> grip) {
    how = {};
    const int number = pageAt(design.circuit, page);
    if (number < 0) return false;
    const Page before = design.circuit.pages.at(number);
    if (!transform(design, page, ids, by)) return false;
    Page& on = design.circuit.pages[number];
    if (onlyNames(before, ids)) { // taken off their wires, or to another place on them
        return true;
    }
    how = electrical::stretchLines(on, before, pinsIn(design), wireSpace(design, on), ids, by, grip);
    if (how.problem.isEmpty()) return true;
    on = before;
    return false;
}

bool transform(Design& design, const QUuid& page, const QSet<QUuid>& ids, const electrical::Pose& by) {
    const int number = pageAt(design.circuit, page);
    if (number < 0) {
        return false;
    }
    Page& on = design.circuit.pages[number];
    std::vector<std::pair<SymbolText, QUuid>> texts;
    for (const QUuid& id : ids) {
        if (const auto text = textOf(design, on, id); text && !ids.contains(text->symbol)) {
            texts.emplace_back(*text, id);
        }
    }
    bool any = electrical::transform(on, ids, by);
    if (texts.empty() || by.at == Point{} || by.turns || by.mirrored) {
        return any;
    }
    const drawing::P2 way{planar::toMm(by.at.x), planar::toMm(by.at.y)};
    for (const auto& [text, id] : texts) {
        const auto s = std::ranges::find(on.symbols, text.symbol, &electrical::PlacedSymbol::id);
        const electrical::SymbolUnit& unit = design.symbols->find(component(design.circuit, s->part)->symbol)->units[s->unit - 1];
        Page alone = electrical::only(on, {s->id});
        for (const drawing::Item& item : itemsOf(design, alone, design.drafting.symbols)) {
            if (const auto* label = std::get_if<drawing::Label>(&item.shape); label && item.owner == id) {
                drawing::Label moved = *label;
                moved.at = moved.at + way;
                const auto kept = electrical::movedText(unit, design.drafting.symbols, s->pose, text.field, moved);
                if (const auto was = std::ranges::find(s->texts, text.field, &electrical::MovedText::field); was != s->texts.end()) {
                    *was = kept;
                } else {
                    s->texts.append(kept);
                }
                any = true;
            }
        }
    }
    return any;
}

Point middleOf(const Design& design, const QUuid& page, const QSet<QUuid>& ids) {
    const int number = pageAt(design.circuit, page);
    return number < 0 ? Point{} : electrical::middleOf(design.circuit.pages.at(number), ids, pinsIn(design));
}

bool erase(Design& design, const QUuid& page, const QSet<QUuid>& ids) {
    const int number = pageAt(design.circuit, page);
    if (number < 0) {
        return false;
    }
    Page& on = design.circuit.pages[number];
    bool any = false;
    for (const QUuid& id : ids) {
        if (const auto text = textOf(design, on, id); text && !ids.contains(text->symbol)) {
            const auto s = std::ranges::find(on.symbols, text->symbol, &electrical::PlacedSymbol::id);
            any |= s->texts.removeIf([&](const electrical::MovedText& t) { return t.field == text->field; }) > 0;
        }
    }
    const QSet<QUuid> before = partsOn(on);
    if (!electrical::remove(on, ids)) {
        return any;
    }
    QSet<QUuid> gone = before;
    for (const Page& p : std::as_const(design.circuit.pages)) {
        gone -= partsOn(p);
    }
    if (!gone.isEmpty()) {
        design.circuit.components.removeIf([&](const Component& c) { return gone.contains(c.id); });
    }
    return true;
}

Design newDesign(const Units& units, drawing::DraftingStandard standard) {
    Design design;
    design.units = units;
    design.drafting = electrical::draftingBy(standard);
    addPage(design, QObject::tr("Page 1"));
    return design;
}

QUuid addPage(Design& design, const QString& name) {
    auto& pages = design.circuit.pages;
    Page page{.id = QUuid::createUuid(), .name = name, .paper = electrical::usualPaper(design.drafting.standard)};
    if (!pages.isEmpty()) {
        const Page& last = pages.constLast();
        page.paper = last.paper, page.portrait = last.portrait, page.format = last.format;
    }
    pages.append(page);
    return page.id;
}

bool movePage(Circuit& circuit, const QUuid& page, int to) {
    const int from = pageAt(circuit, page);
    if (from < 0 || to < 0 || to >= circuit.pages.size() || from == to) {
        return false;
    }
    circuit.pages.move(from, to);
    return true;
}

} // namespace bl::board
