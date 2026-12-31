#include "board/Component.h"
#include "board/PageEdit.h"
#include "board/PageLook.h"
#include "board/PageMarks.h"
#include "board/PartsTable.h"

#include "core/NameOrder.h"
#include "doc/Thumbnail.h"
#include "drawing/Output.h"

#include <QPainter>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace bl::board {

using drawing::P2;

void Design::keep(electrical::Symbol symbol) {
    auto all = std::make_shared<electrical::SymbolSet>(*symbols);
    all->add(std::move(symbol));
    symbols = std::move(all);
}

void Design::keep(Footprint footprint) {
    const QString name = footprint.name;
    footprints.insert(name, std::make_shared<const Footprint>(std::move(footprint)));
}

const FootprintChoice* Design::choiceOf(const Component& component) const {
    const auto part = component.part.isEmpty() ? parts.cend() : parts.constFind(component.part);
    return part == parts.cend() ? nullptr : (*part)->choice(component.footprint);
}

bool sameCircuit(const Design& a, const Design& b) {
    const auto symbols = [&] {
        const QStringList names = a.symbols->names();
        return names == b.symbols->names() && std::ranges::all_of(names, [&](const QString& name) {
                   const electrical::Symbol *one = a.symbols->find(name), *other = b.symbols->find(name);
                   return one == other || electrical::fileOf(*one) == electrical::fileOf(*other);
               });
    };
    return a.circuit.components == b.circuit.components && a.circuit.blocks == b.circuit.blocks && a.circuit.pages == b.circuit.pages &&
           (a.symbols == b.symbols || symbols());
}

bool sameInput(const Design& a, const Design& b) {
    const auto same = [](const auto& all, const auto& others) {
        return std::equal(all.keyValueBegin(), all.keyValueEnd(), others.keyValueBegin(), others.keyValueEnd(), [](const auto& one, const auto& other) {
            return one.first == other.first && (one.second == other.second || *one.second == *other.second);
        });
    };
    return a.units == b.units && a.drafting == b.drafting && a.layout == b.layout && a.form == b.form && a.rules == b.rules && a.circuit.classes == b.circuit.classes &&
           a.circuit.numbering == b.circuit.numbering && a.list == b.list &&
           sameCircuit(a, b) && same(a.footprints, b.footprints) && same(a.parts, b.parts) && a.models == b.models;
}

namespace {

void takeAlong(Layout& layout, const Circuit& circuit, const QHash<QUuid, QUuid>& replaced) {
    if (!layout.placements.isEmpty()) {
        QSet<PinRef> there; // without a number
        for (const PartUse& use : usesOf(circuit)) {
            there.insert({use.path, use.component->id, {}});
        }
        layout.placements.removeIf([&](const Placement& p) { return !there.contains({p.path, p.component, {}}); });
    }
    if (!replaced.isEmpty()) {
        const auto of = [&](const auto& copper) { return !copper.net.isNull() && replaced.contains(copper.net); };
        const auto follow = [&](auto& copper) { copper.net = replaced.value(copper.net); };
        layout.tracks.editIf(of, follow);
        layout.vias.editIf(of, follow);
        layout.areas.editIf(of, follow);
    }
}

} // namespace

Drawn settle(Design& design) {
    Connections made = connect(design.circuit, *design.symbols);
    // Nets that are as they were stay the same object, or every step of the undo history would have all pins again.
    QHash<QUuid, const Net*> before;
    for (const Net& net : std::as_const(design.circuit.nets)) {
        before.insert(net.id, &net);
    }
    for (Net& net : made.nets) {
        if (const Net* was = before.value(net.id); was && *was == net) {
            net = *was;
        }
    }
    if (made.nets != design.circuit.nets) {
        design.circuit.nets = std::move(made.nets);
    }
    design.circuit.classes.follow(made.replaced);
    takeAlong(design.layout, design.circuit, made.replaced);
    followForm(design);
    return {std::move(made.open), std::move(made.replaced), std::move(made.findings), std::move(made.wireNets)};
}

bool deletePage(Circuit& circuit, const QUuid& page) {
    if (circuit.pages.size() < 2) {
        return false;
    }
    QSet<QUuid> here, elsewhere;
    for (const Page& p : std::as_const(circuit.pages)) {
        for (const electrical::PlacedSymbol& s : p.symbols) {
            (p.id == page ? here : elsewhere).insert(s.part);
        }
    }
    here -= elsewhere;
    circuit.components.removeIf([&](const Component& c) { return here.contains(c.id); });
    circuit.numbering.pages.remove(page);
    return circuit.pages.removeIf([&](const Page& p) { return p.id == page; }) > 0;
}

QList<NamedNet> netsByName(const Circuit& circuit) {
    QList<NamedNet> all;
    all.reserve(circuit.nets.size());
    for (const Net& net : circuit.nets) {
        all.append({net.name, static_cast<int>(net.pins.size()), net.id});
    }
    std::ranges::stable_sort(all, [](const NamedNet& a, const NamedNet& b) { return compareNames(a.name, b.name) < 0; });
    return all;
}

std::vector<drawing::Item> itemsOf(const Design& design, const Page& page, electrical::SymbolStyle style) {
    using drawing::Curve2;
    using drawing::Layer;
    const auto mm = [](Point p) { return P2{planar::toMm(p.x), planar::toMm(p.y)}; };
    std::vector<drawing::Item> out;
    const auto put = [&](Layer layer, const QUuid& owner, auto shape) { out.push_back({layer, owner, -1, std::move(shape)}); };
    const auto text = [&](const QUuid& owner, P2 at, const QString& words) {
        drawing::Label label;
        label.at = at;
        label.text = words;
        label.height = 1.8;
        put(Layer::Symbol, owner, std::move(label));
    };
    QHash<QUuid, const Component*> parts;
    for (const Component& c : design.circuit.components) {
        parts.insert(c.id, &c);
    }
    for (const electrical::PlacedSymbol& s : page.symbols) {
        const Component* part = parts.value(s.part);
        const electrical::Symbol* symbol = part ? design.symbols->find(part->symbol) : nullptr;
        if (!symbol) {
            continue;
        }
        QHash<QString, QString> texts{{QStringLiteral("reference"), part->reference}, {QStringLiteral("value"), part->value}};
        for (const Field& f : part->fields) {
            texts.insert(f.name, f.value);
        }
        for (drawing::Item& item : electrical::itemsOf(*symbol, s.unit, style, s.pose, texts, s.id, &s.texts)) {
            out.push_back(std::move(item));
        }
    }
    for (const electrical::Line& l : page.lines) {
        put(l.bus ? Layer::Bus : Layer::Wire, l.id, Curve2::line(mm(l.from), mm(l.to)));
    }
    for (const auto& [at, id] : electrical::wireDots(page, wireSpace(design, page))) {
        std::vector<P2> dot;
        for (int i = 0; i < 12; ++i) {
            const double angle = i * 0.5235987755982988;
            dot.push_back(mm(at) + P2{std::cos(angle), std::sin(angle)} * 0.5);
        }
        put(Layer::Wire, id, std::move(dot));
    }
    for (drawing::Item& item : labelsOf(page)) {
        out.push_back(std::move(item));
    }
    for (const electrical::Supply& s : page.supplies) {
        if (const electrical::Symbol* symbol = design.symbols->find(s.symbol)) {
            for (drawing::Item& item : electrical::itemsOf(*symbol, 1, style, s.pose, {{QStringLiteral("value"), s.name}}, s.id)) {
                out.push_back(std::move(item));
            }
        } else {
            text(s.id, mm(s.pose.at) + P2{0.4, 0.4}, s.name);
        }
    }
    for (const electrical::OpenMark& m : page.openMarks) {
        const P2 at = mm(m.at);
        put(Layer::Symbol, m.id, Curve2::line(at + P2{-0.8, -0.8}, at + P2{0.8, 0.8}));
        put(Layer::Symbol, m.id, Curve2::line(at + P2{-0.8, 0.8}, at + P2{0.8, -0.8}));
    }
    for (const electrical::BlockUse& u : page.uses) {
        const P2 low = mm(u.at), size = mm(u.size);
        put(Layer::Symbol, u.id, Curve2::polyline({low, low + P2{size.x, 0}, low + size, low + P2{0, size.y}, low}));
        text(u.id, low + P2{0.8, size.y - 2.6}, u.name);
        for (const electrical::BlockPin& pin : u.pins) {
            put(Layer::Symbol, u.id, nameOf(u, pin));
        }
    }
    if (!page.tables.isEmpty()) {
        for (LaidTable& table : partsTables(design, &page)) {
            if (std::ranges::find(page.tables, table.id, &electrical::PageTable::id) != page.tables.end()) {
                out.insert(out.end(), std::make_move_iterator(table.items.begin()), std::make_move_iterator(table.items.end()));
            }
        }
    }
    return out;
}

drawing::Display displayOf(const Design& design, int page, const QString& fileName) {
    return displayOf(design, page, fileName, SignalPlaces(design).marksOn(page));
}

drawing::Display displayOf(const Design& design, int page, const QString& fileName, const std::vector<PageMark>& marks) {
    drawing::Display display = electrical::paperOf(design.circuit.pages, page, design.drafting, design.units, fileName);
    std::vector<drawing::Item> items = itemsOf(design, design.circuit.pages.at(page), design.drafting.symbols);
    display.items.insert(display.items.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    items = itemsOf(marks);
    display.items.insert(display.items.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    return display;
}

QImage pictureOf(const Design& design, int pixels) {
    for (const Page& page : design.circuit.pages) {
        std::vector<drawing::Item> items = itemsOf(design, page, design.drafting.symbols);
        if (items.empty()) {
            continue;
        }
        drawing::Box2 box;
        for (const drawing::Item& item : items) {
            box.add(item.box());
        }
        box = box.grown(4.0);
        const double width = box.width(), height = box.height();
        const double scale = pixels / std::max(width, height);
        QImage image(qMax(1, qRound(width * scale)), qMax(1, qRound(height * scale)), QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(0, image.height());
        painter.scale(scale, -scale);
        painter.translate(-box.x0, -box.y0);
        drawing::PaintOptions options;
        options.minWidth = 2.0 / scale;
        drawing::paint(painter, items, options);
        return image;
    }
    return {};
}

QByteArray thumbnailOf(const Design& design) {
    const QImage image = pictureOf(design, 2 * doc::kThumbnailSize); // twice as large, for smooth lines
    return image.isNull() ? QByteArray() : doc::thumbnailOf(image);
}

} // namespace bl::board
