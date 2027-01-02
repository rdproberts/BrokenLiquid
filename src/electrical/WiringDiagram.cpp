#include "electrical/WiringDiagram.h"

#include "core/NameOrder.h"
#include "electrical/ConnectionTable.h"
#include "electrical/PageSheet.h"
#include "electrical/PageWires.h"

#include <QObject>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace bl::electrical {
namespace {
using drawing::Box2;
using drawing::Curve2;
using drawing::Layer;
using drawing::P2;

// Paper millimetres. Two facing banks leave space for 36 separate bends
// on either side of the wire labels, above the A2 title block.
constexpr int rows = 36;
constexpr double pitch = 9, top = 388;
double yOf(int row) {
    return top - pitch * row;
}
double across(int side, double x) {
    return side ? 594 - x : x;
}
Point point(P2 at) {
    return {planar::fromMm(at.x), planar::fromMm(at.y)};
}

struct Box {
    QUuid id, device;
    QString title;
    QList<const DevicePin*> pins;
    bool splice = false;
    int height() const { return splice ? 1 : 1 + std::max(1, int(pins.size())); }
};

struct Arrangement {
    QList<Box> boxes;
    DiagramLayout layout;
    int pages = 1;
};

// Give a connected pair opposite banks. Visit the neighbours of a device
// before starting another group. Keep cable cores in their printed order.
Arrangement place(const Project& project) {
    Arrangement result;
    const auto& old = project.diagram ? *project.diagram : result.layout;
    const auto keep = [&](QUuid id, DiagramPlace at) {
        at.fresh = project.diagram && (!old.contains(id) || old.value(id).fresh);
        result.layout.insert(id, at);
    };
    QHash<QUuid, const Wire*> wires;
    for (const auto& w : project.wires)
        wires.insert(w.id, &w);
    QList<const Wire*> order;
    QHash<QUuid, int> rank;
    const auto take = [&](const Wire* w) {
        if (!w || rank.contains(w->id))
            return;
        for (const auto& id : {w->from, w->to, w->id})
            if (!rank.contains(id))
                rank.insert(id, int(order.size()));
        order.append(w);
    };
    for (const auto& cable : project.cables)
        for (const auto& id : cable.cores)
            take(wires.value(id));
    auto rest = wires.values();
    std::sort(rest.begin(), rest.end(), [](auto a, auto b) {
        const int byName = compareNames(a->number, b->number);
        return byName ? byName < 0 : a->id < b->id;
    });
    for (auto w : rest)
        take(w);

    // New pins can extend the box down to the next heading without disturbing a neighbour.
    QHash<int, quint64> headings;
    const auto remember = [&](const QUuid& id) {
        if (old.contains(id)) {
            const auto at = old.value(id);
            headings[2 * at.page + at.column] |= quint64(1) << at.row;
        }
    };
    for (const auto& device : project.devices) {
        remember(device.id);
        for (const auto& pin : device.pins)
            remember(old.value(pin.id).box);
    }
    for (const auto& splice : project.splices)
        remember(splice.id);
    const auto room = [&](const Box& box) {
        if (!old.contains(box.id))
            return rows - 1;
        const auto at = old.value(box.id);
        const auto taken = headings.value(2 * at.page + at.column);
        int end = at.row + 1;
        while (end < rows && !(taken & (quint64(1) << end)))
            ++end;
        return end - at.row - 1;
    };
    QHash<QUuid, QUuid> owner;
    for (const auto& d : project.devices) {
        QString title = d.tag;
        if (!d.board.id.isNull())
            title += QObject::tr("  Board");
        if (!d.partNumber.isEmpty())
            title += "   " + d.partNumber;
        QList<const DevicePin*> pins;
        for (const auto& pin : d.pins)
            pins.append(&pin);
        std::stable_sort(pins.begin(), pins.end(), [&](auto a, auto b) {
            return rank.value(a->id, INT_MAX) < rank.value(b->id, INT_MAX);
        });
        // Keep existing sections even when a newly inserted pin sorts before them.
        QList<Box> sections{{d.id, d.id, title}};
        QHash<QUuid, int> known{{d.id, 0}};
        QList<const DevicePin*> added;
        for (auto pin : pins) {
            const auto group = old.value(pin->id).box;
            if (group.isNull() || (group != d.id && old.value(group).box != d.id)) {
                added.append(pin);
                continue;
            }
            if (!known.contains(group)) {
                known.insert(group, int(sections.size()));
                sections.append(Box{group, d.id, title});
            }
            auto& section = sections[known.value(group)];
            if (section.pins.size() < rows - 1)
                section.pins.append(pin);
            else
                added.append(pin);
        }
        int index = 0;
        for (auto pin : added) {
            auto& last = sections.last();
            if (last.pins.size() >= room(last)) {
                QUuid id;
                do {
                    id = textId(d.id, QStringLiteral("section%1").arg(++index));
                } while (known.contains(id) || old.contains(id));
                known.insert(id, int(sections.size()));
                sections.append(Box{id, d.id, title});
            }
            sections.last().pins.append(pin);
        }
        for (int i = 0; i < sections.size(); ++i) {
            auto& section = sections[i];
            if (sections.size() > 1)
                section.title += QObject::tr("  (%1/%2)").arg(i + 1).arg(sections.size());
            for (auto pin : section.pins)
                owner.insert(pin->id, section.id);
            result.boxes.append(section);
        }
    }
    for (const auto& s : project.splices) {
        result.boxes.append(Box{s.id, {}, s.tag, {}, true});
        owner.insert(s.id, s.id);
    }
    QHash<QUuid, QList<QUuid>> neighbours;
    for (const auto* w : order) {
        const auto a = owner.value(w->from), b = owner.value(w->to);
        if (!a.isNull() && !b.isNull() && a != b) {
            neighbours[a].append(b);
            neighbours[b].append(a);
        }
    }
    // Reserve old rows before placing anything new. The third bank is the
    // wire list. It can fill up independently of the two device banks.
    QHash<int, std::array<quint64, 3>> occupied;
    const auto reserve = [&](DiagramPlace at, int bank, int count) {
        if (at.row < 0 || at.row + count > rows || at.page < 0 || at.column < 0 || at.column > 1)
            return false;
        const auto mask = ((quint64(1) << count) - 1) << at.row;
        auto& used = occupied[at.page][bank];
        if (used & mask)
            return false;
        used |= mask;
        result.pages = std::max(result.pages, at.page + 1);
        return true;
    };
    QHash<QUuid, int> byId;
    for (int i = 0; i < result.boxes.size(); ++i) {
        const auto& box = result.boxes[i];
        byId.insert(box.id, i);
        const auto at = old.value(box.id);
        if (old.contains(box.id) && reserve(at, at.column, box.height()))
            keep(box.id, at);
    }
    QSet<QUuid> queued;
    int start = 0;
    for (const auto& first : std::as_const(result.boxes)) {
        if (queued.contains(first.id))
            continue;
        QList<QUuid> queue{first.id};
        queued.insert(first.id);
        while (!queue.empty()) {
            const auto id = queue.takeFirst();
            const auto& box = result.boxes.at(byId.value(id));
            int page = start, column = 0;
            bool anchored = false;
            for (const auto& neighbour : neighbours.value(id)) {
                if (!queued.contains(neighbour)) {
                    queue.append(neighbour);
                    queued.insert(neighbour);
                }
                if (!anchored && result.layout.contains(neighbour)) {
                    const auto at = result.layout.value(neighbour);
                    page = at.page;
                    column = 1 - at.column;
                    anchored = true;
                }
            }
            if (!result.layout.contains(id)) {
                DiagramPlace pos;
                pos.box = box.device == id ? QUuid{} : box.device;
                for (int p = page;; ++p) {
                    pos.page = p;
                    bool found = false;
                    for (int r = 0; !found && r + box.height() <= rows; ++r) {
                        pos.row = r;
                        for (int c : {column, 1 - column}) {
                            pos.column = c;
                            if (reserve(pos, c, box.height())) {
                                found = true;
                                break;
                            }
                        }
                    }
                    if (found)
                        break;
                }
                keep(id, pos);
                if (!anchored)
                    start = pos.page;
            }
            const auto pos = result.layout.value(id);
            QSet<int> taken;
            for (auto pin : box.pins) {
                auto at = old.value(pin->id);
                if (at.box == id && at.row > 0 && at.row <= box.pins.size() && !taken.contains(at.row)) {
                    at.page = pos.page;
                    keep(pin->id, at);
                    taken.insert(at.row);
                }
            }
            int row = 1;
            for (auto pin : box.pins)
                if (!result.layout.contains(pin->id)) {
                    while (taken.contains(row))
                        ++row;
                    keep(pin->id, {pos.page, 1 - pos.column, row++, id});
                }
        }
    }
    for (const auto* w : order) {
        auto at = old.value(w->id);
        if (old.contains(w->id) && reserve(at, 2, 1))
            keep(w->id, at);
    }
    for (const auto* w : order) {
        if (result.layout.contains(w->id))
            continue;
        const auto terminal = owner.contains(w->from) ? w->from : w->to;
        auto at = result.layout.value(owner.value(terminal));
        if (terminal != owner.value(terminal))
            at.row += result.layout.value(terminal).row;
        DiagramPlace pos;
        for (int p = at.page;; ++p) {
            pos.page = p;
            bool found = false;
            for (int r = 0; r < rows && !found; ++r) {
                pos.row = (at.row + r) % rows;
                found = reserve(pos, 2, 1);
            }
            if (found)
                break;
        }
        keep(w->id, pos);
    }
    return result;
}
} // namespace

DiagramLayout arrangeDiagram(const Project& project) {
    return place(project).layout;
}
int diagramRow(double y) {
    return int(std::round((top - y) / pitch));
}
namespace {
struct End {
    int page = -1, column = 0;
    P2 tip{};
    double above = 0;
    QString name;
    bool outside = false;
};
struct CableMark {
    QString text;
    bool shield = false, twist = false, pairShield = false;
    const WireType* core = nullptr;
};
QHash<QUuid, CableMark> cablesOf(const Project& p) {
    QHash<QUuid, CableMark> marks;
    for (const auto& c : p.cables) {
        auto* type = p.types.cable(c.type);
        if (!type)
            type = standardWires().cable(c.type);
        for (int i = 0; i < c.cores.size(); ++i) {
            auto& m = marks[c.cores[i]];
            m.text = c.tag;
            if (!type)
                continue;
            m.shield = type->shield != Shield::None;
            m.pairShield = type->twistShield != Shield::None;
            if (i < type->cores.size()) {
                const auto& core = type->cores[i];
                m.core = &core.wire;
                if (core.twist) {
                    m.twist = true;
                    m.text += QObject::tr("  Pair %1").arg(core.twist);
                }
            }
            if (m.shield || m.pairShield)
                m.text += QObject::tr("  Shield");
        }
    }
    return marks;
}

drawing::Label label(P2 at, const QString& text, double width, double size = 3.15) {
    return {at, text, size, 0, drawing::TextAlign::Centre, width};
}

// A dark edge keeps white and pale insulation visible. The stripe runs
// down the middle, and has the same colour on screen and on paper.
void stroke(Page& page, drawing::Display& sheet, QUuid id, const std::vector<P2>& path, WireColour colour) {
    Page run;
    std::vector<Point> corners;
    for (auto p : path)
        if (corners.empty() || corners.back() != point(p))
            corners.push_back(point(p));
    addWire(run, corners);
    for (auto& segment : run.lines) {
        segment.id = id;
        page.lines.append(segment);
    }
    std::vector<P2> clean;
    for (const auto& at : path) {
        if (clean.empty() || sketch::length(clean.back() - at) > 1.e-7)
            clean.push_back(at);
    }
    const auto curve = Curve2::polyline(std::move(clean));
    if (qGray(rgbOf(colour.main)) > 165) {
        for (double dx : {-0.34, 0.34})
            for (double dy : {-0.34, 0.34})
                sheet.items.push_back({Layer::Wire, id, -1, curve.placed(1, {dx, dy})});
    }
    sheet.items.push_back({Layer::Bus, id, int(colour.main), curve});
    if (colour.second)
        sheet.items.push_back({Layer::Wire, id, int(*colour.second), curve});
}

QString marked(const DiagramPlace& at, const QString& text) {
    return at.fresh ? QObject::tr("NEW  %1").arg(text) : text;
}
} // namespace

WiringDiagram wiringDiagram(const Project& project) {
    auto plan = place(project);
    WiringDiagram diagram;
    diagram.layout = std::move(plan.layout);
    auto& sheets = diagram.sheets;
    sheets.title = QObject::tr("Wiring diagram");
    drawing::PdfExtras pdf;
    QList<drawing::Display> displays;
    for (int i = 0; i < plan.pages; ++i) {
        auto& page = diagram.pages.emplaceBack();
        page.name = QObject::tr("Wiring %1").arg(i + 1);
        page.id = textId(project.id, page.name);
        page.paper = drawing::Paper::A2;
        sheets.names.append(page.name);
        pdf.bookmarks.push_back({page.name, i});
        displays.append(drawing::Display{594, 420});
    }
    const auto nets = signalsOf(project);
    QHash<QUuid, QString> tags;
    for (const auto& device : project.devices)
        tags.insert(device.id, device.tag);
    QHash<QUuid, End> ends;
    QHash<QUuid, QList<std::pair<QString, DiagramPlace>>> elsewhere;
    for (const auto& wire : project.wires) {
        const auto at = diagram.layout.value(wire.id);
        for (const auto& id : {wire.from, wire.to}) {
            if (!id.isNull() && diagram.layout.value(id).page != at.page) {
                elsewhere[id].emplaceBack(QObject::tr("%1 p.%2").arg(wire.number).arg(at.page + 1), at);
            }
        }
    }
    // Put the return link on each printed address. Several wires may share a pin.
    const auto terminalLabel = [&](QUuid id, int page, QString name, P2 at) {
        const auto following = elsewhere.value(id);
        auto text = name.trimmed();
        for (const auto& [address, target] : following)
            text += "    " + address;
        auto printed = label(at, text, 85);
        if (!following.empty()) {
            auto area = printed.box();
            const double scale = area.width() / drawing::textWidth(text, printed.height);
            for (auto it = following.crbegin(); it != following.crend(); ++it) {
                area.x0 = area.x1 - drawing::textWidth(it->first, printed.height) * scale;
                pdf.links.push_back({page, area, it->second.page, P2{297, yOf(it->second.row)}});
                area.x1 = area.x0 - drawing::textWidth("    ", printed.height) * scale;
            }
        }
        return printed;
    };
    for (const auto& box : std::as_const(plan.boxes)) {
        const auto pos = diagram.layout.value(box.id);
        auto& page = diagram.pages[pos.page];
        auto& out = displays[pos.page].items;
        const double x = across(pos.column, 102), y = yOf(pos.row);
        const double halfWidth = box.splice ? 52 : 45;
        const Box2 area{x - halfWidth, yOf(pos.row + box.height() - 1) - 3.6, x + halfWidth, y + 3.6};
        const auto caption = marked(pos, box.title);
        diagram.parts.append({box.splice ? DiagramKind::Splice : DiagramKind::Device, box.id, box.title, area,
                              pos, box.device});
        if (box.splice) {
            const P2 tip{across(pos.column, 152), y};
            ends.insert(box.id, End{pos.page, pos.column, tip, y + 4.5, box.title});
            page.junctions.append({box.id, point(tip)});
            std::vector<P2> dot;
            for (int k = 0; k < 24; ++k)
                dot.push_back(tip +
                              P2{std::cos(k * std::numbers::pi / 12), std::sin(k * std::numbers::pi / 12)} *
                                  1.35);
            out.push_back({Layer::Symbol, box.id, -1, std::move(dot)});
            out.push_back(
                {Layer::Symbol, box.id, -1, terminalLabel(box.id, pos.page, caption, {x, y - 1.5})});
            continue;
        }
        Symbol symbol;
        auto& unit = symbol.units.emplaceBack();
        unit.pinNames = unit.pinNumbers = false;
        const double low = area.y0 - y;
        unit.iec.push_back({Curve2::polyline({{-45, low}, {45, low}, {45, 3.6}, {-45, 3.6}, {-45, low}})});
        unit.iec.push_back({Curve2::line({-45, -4}, {45, -4})});
        unit.iec.push_back({label({0, -1.75}, caption, 85, 3.6)});
        const Pose pose{point({x, y})};
        page.symbols.append({box.id, box.device, 1, pose});
        for (const auto* pin : box.pins) {
            auto place = diagram.layout.value(pin->id);
            const double py = yOf(pos.row + place.row);
            const P2 tip{x + (place.column ? 50 : -50), py};
            const auto* net = nets.of(pin->id);
            auto name = pin->number + "   " + pin->name + "   " +
                        (pin->signal.isEmpty() && net ? net->name : pin->signal);
            const auto shortName = tags.value(box.device) + "." + pin->number;
            ends.insert(pin->id,
                        {pos.page, pos.column, tip, area.y1 + 0.9, shortName, place.column == pos.column});
            unit.pins.append({pin->number, pin->name, pin->kind, point({tip.x - x, py - y}),
                              place.column ? Side::Right : Side::Left, 5 * planar::kPerMm});
            auto description = terminalLabel(pin->id, pos.page, marked(place, name), {x, py - 1.55});
            description.at = description.at - P2{x, y};
            unit.iec.push_back({description});
            diagram.parts.append({DiagramKind::Pin,
                                  pin->id,
                                  shortName,
                                  {x - 51, py - 3.3, x + 51, py + 3.3},
                                  place,
                                  box.device});
        }
        auto items = itemsOf(symbol, 1, SymbolStyle::Iec, pose, {}, box.id);
        out.insert(out.end(), items.begin(), items.end());
    }
    const auto cables = cablesOf(project);
    const auto labels = table::rowsOf(project);
    QMap<std::pair<int, int>, QString> sleeves;
    for (int i = 0; i < project.wires.size(); ++i) {
        const auto& w = project.wires[i];
        const auto& cells = labels[i];
        const auto pos = diagram.layout.value(w.id);
        auto& sheet = displays[pos.page];
        auto& page = diagram.pages[pos.page];
        const auto cable = cables.value(w.id);
        auto* type = project.types.wire(w.type);
        if (!type)
            type = standardWires().wire(w.type);
        if (!type)
            type = cable.core;
        const auto colour = !w.colour && type ? type->colour : w.colour;
        const auto size = type ? textOf(type->size) : cells[table::Size];
        auto caption = marked(pos, w.number);
        if (!size.isEmpty())
            caption += "   " + size;
        if (colour)
            caption += "   " + codeOf(*colour);
        if (!cable.text.isEmpty()) {
            caption += "     " + cable.text + "  " + w.core;
            sleeves.insert({pos.page, pos.row}, cells[table::CableTag]);
        }
        if (!cells[table::Loom].isEmpty())
            caption += "     " + cells[table::Loom];
        const auto y = yOf(pos.row);
        diagram.parts.append({DiagramKind::Wire, w.id, w.number, {210, y - 3, 384, y + 3.7}, pos});
        auto a = ends.value(w.from), b = ends.value(w.to);
        const bool local = a.page == pos.page && b.page == pos.page;
        sheet.items.push_back({Layer::Symbol, w.id, -1, label({297, y + 1}, caption, local ? 148 : 76, 3)});
        const bool same = a.page == pos.page && b.page == pos.page && a.column == b.column;
        if ((a.page == pos.page && a.column == 1) || (b.page == pos.page && b.column == 0 && !same))
            std::swap(a, b);
        // A bent run has its own level between pin rows. Otherwise an unrelated
        // wire leaving a pin at that height could appear joined to this one.
        const bool straight = local && !same && a.tip.y == y && b.tip.y == y && !a.outside && !b.outside;
        const double run = straight ? y : y - 1.2;
        const auto arm = [&](End end, int side) {
            std::vector<P2> path;
            if (end.page != pos.page) {
                const auto target = end.page < 0 ? QObject::tr("Open")
                                                 : QObject::tr("%1  p.%2").arg(end.name).arg(end.page + 1);
                const auto text = label({across(side, 237), y + 1}, target, 38, 2.75);
                sheet.items.push_back({Layer::Symbol, w.id, -1, text});
                if (end.page >= 0) {
                    pdf.links.push_back({pos.page, text.box().grown(0.5), end.page, end.tip});
                }
                path.push_back({across(side, 218), run});
            } else {
                path.push_back(end.tip);
                const double x = across(end.column, 156 + 1.32 * pos.row + 0.6 * side);
                double level = end.tip.y;
                if (end.outside) {
                    const double outer = across(end.column, 49 - 0.58 * pos.row);
                    level = end.above;
                    path.push_back({outer, end.tip.y});
                    path.push_back({outer, level});
                }
                path.push_back({x, level});
                path.push_back({x, same && side ? y - 2.7 : run});
            }
            return path;
        };
        auto path = arm(a, 0), end = arm(b, 1);
        if (same) {
            const double turn = across(a.column, 390);
            path.push_back({turn, run});
            path.push_back({turn, y - 2.7});
        }
        path.insert(path.end(), end.rbegin(), end.rend());
        stroke(page, sheet, w.id, path, colour.value_or(WireColour{}));
        if (cable.twist) {
            for (double sign : {1., -1.})
                sheet.items.push_back({Layer::Symbol, w.id, -1,
                                       Curve2::line({214, run + sign * 1.5}, {220, run - sign * 1.5})});
        }
        if (cable.shield || cable.pairShield)
            sheet.items.push_back({Layer::Hidden, w.id, -1, Curve2::line({222, y - 3.1}, {377, y - 3.1})});
    }
    for (auto it = sleeves.cbegin(); it != sleeves.cend(); ++it) {
        auto [p, r] = it.key();
        if (sleeves.value({p, r - 1}) == it.value())
            continue;
        int last = r;
        while (last + 1 < rows && sleeves.value({p, last + 1}) == it.value())
            ++last;
        const double high = yOf(r) + 4.9, low = yOf(last) - 3.5;
        displays[p].items.push_back(
            {Layer::Symbol,
             {},
             -1,
             Curve2::polyline({{211, low}, {383, low}, {383, high}, {211, high}, {211, low}})});
    }
    sheets.color = [](const drawing::Item& item) {
        return (item.layer == Layer::Wire || item.layer == Layer::Bus) && item.line >= 0
                   ? QColor::fromRgb(rgbOf(Colour(item.line)))
                   : QColor();
    };
    sheets.extras = [pdf] { return pdf; };
    sheets.sheet = [pages = diagram.pages, displays, units = project.units](int i) {
        auto paper = paperOf(pages, i, {}, units, QObject::tr("Wiring diagram"));
        const auto& items = displays[i].items;
        paper.items.insert(paper.items.end(), items.begin(), items.end());
        return paper;
    };
    return diagram;
}

QString moveInDiagram(Project& project, const WiringDiagram& diagram, QUuid id, int page, int column,
                      int row) {
    const auto item = std::ranges::find(diagram.parts, id, &DiagramPart::id);
    if (item == diagram.parts.end())
        return QObject::tr("Choose a device, a pin or a wire in this diagram.");
    auto layout = diagram.layout;
    auto& here = layout[id];
    if (column < 0 || column > 1 || page < 0 || page > diagram.pages.size() || row < 0 || row >= rows)
        return QObject::tr("Choose a place on the diagram.");
    if (item->kind == DiagramKind::Pin) {
        here.column = column;
    } else {
        if (item->kind == DiagramKind::Wire) {
            for (const auto& part : diagram.parts) {
                if (part.kind == DiagramKind::Wire && part.place.page == page && part.place.row == row) {
                    layout[part.id].row = here.row;
                    layout[part.id].page = here.page;
                    break;
                }
            }
        } else {
            const int count = int(std::round((item->area.height() - 7.2) / pitch)) + 1;
            if (row + count > rows)
                return QObject::tr("Leave room for the pins above the title block.");
            for (const auto& part : diagram.parts) {
                if (part.id == id || part.place.page != page || part.place.column != column ||
                    (part.kind != DiagramKind::Device && part.kind != DiagramKind::Splice))
                    continue;
                if (part.area.y1 >= yOf(row + count - 1) - 3.6 && part.area.y0 <= yOf(row) + 3.6)
                    return QObject::tr("Another box is there. Choose free rows.");
            }
            for (const auto& part : diagram.parts)
                if (part.kind == DiagramKind::Pin && part.place.box == id) {
                    layout[part.id].page = page;
                    if (here.column != column)
                        layout[part.id].column = 1 - part.place.column;
                }
            here.column = column;
        }
        here.page = page;
        here.row = row;
    }
    here.fresh = false;
    project.diagram = std::move(layout);
    return {};
}

QString moveToPage(Project& project, const WiringDiagram& diagram, QUuid id, int page) {
    const auto at = diagram.layout.value(id);
    QString why;
    for (int r = 0; r < rows; ++r) {
        for (const int column : {at.column, 1 - at.column}) {
            // A wire would change places with the one that is there.
            const int row = (at.row + r) % rows;
            const bool taken = std::ranges::any_of(diagram.parts, [&](const DiagramPart& part) {
                return part.kind == DiagramKind::Wire && part.id != id && part.place.page == page && part.place.row == row;
            });
            const auto item = std::ranges::find(diagram.parts, id, &DiagramPart::id);
            if (item != diagram.parts.end() && item->kind == DiagramKind::Wire && taken)
                continue;
            why = moveInDiagram(project, diagram, id, page, column, row);
            if (why.isEmpty())
                return {};
        }
    }
    return why.isEmpty() ? QObject::tr("That page is full.") : why;
}

QStringList exportDiagram(const WiringDiagram& diagram, const QString& path, QString* error) {
    if (!path.endsWith(".pdf", Qt::CaseInsensitive) && !path.endsWith(".svg", Qt::CaseInsensitive) &&
        !path.endsWith(".dxf", Qt::CaseInsensitive)) {
        if (error)
            *error = QObject::tr("Choose a PDF, SVG or DXF file.");
        return {};
    }
    return drawing::exportSheets(diagram.sheets, path, error);
}
} // namespace bl::electrical
