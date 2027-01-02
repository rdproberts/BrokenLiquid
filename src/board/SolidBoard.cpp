#include "board/SolidBoard.h"

#include "board/Connectors.h"

#include "board/BodyModel.h"
#include "board/Component.h"
#include "board/DesignFile.h"
#include "board/PackageForm.h"
#include "board/PartsList.h"
#include "board/SolidPrint.h"
#include "board/Taken.h"
#include "core/NameOrder.h"
#include "doc/Archive.h"
#include "doc/PartModel.h"
#include "doc/Rebuild.h"
#include "doc/Rendering.h"
#include "kernel/ShapeInfo.h"
#include "planar/BoxIndex.h"

#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QFile>
#include <QObject>
#include <QSet>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace bl::board {
namespace {

using doc::BoardShape;
using planar::toMm;

QColor colorOf(const kernel::Rgb& c) { return QColor::fromRgbF(float(c[0]), float(c[1]), float(c[2])); }

const QColor kPlain(0x3c, 0x41, 0x49);              // a body that says nothing about its colour

// One solid of pieces that may touch, with a name of its own for every face: those that share one are numbered, so that a mate
// finds the very same face when the part has moved. The colour most faces have is that of the whole.
class BodyMaker {
public:
    BodyMaker() { BRep_Builder().MakeCompound(m_all); }

    void addPiece(const TopoDS_Shape& piece) { BRep_Builder().Add(m_all, piece); }
    void addFace(const TopoDS_Face& face, const std::string& name, const std::optional<QColor>& color) {
        const int count = ++m_names[name];
        m_faces.push_back({face, count == 1 ? name : name + "." + std::to_string(count), color});
    }

    BoardShape::Body finish(const FootprintBody* place) && {
        std::map<QRgb, int> count;
        for (const Face& f : m_faces) {
            ++count[f.color.value_or(kPlain).rgb()];
        }
        BoardShape::Body body;
        const auto most = std::ranges::max_element(count, {}, [](const auto& c) { return c.second; });
        body.color = most == count.end() ? kPlain : QColor(most->first);
        const TopLoc_Location at(place ? poseOf(*place) : gp_Trsf()); // one object: what is moved by it still counts as shared
        body.shape.shape = at.IsIdentity() ? TopoDS_Shape(m_all) : m_all.Moved(at);
        for (const Face& f : m_faces) {
            body.shape.add(at.IsIdentity() ? f.face : TopoDS::Face(f.face.Moved(at)), f.name);
            if (const QColor color = f.color.value_or(kPlain); color.rgb() != body.color->rgb()) {
                body.faces.emplace_back(f.name, color);
            }
        }
        return body;
    }

private:
    struct Face {
        TopoDS_Face face;
        std::string name;
        std::optional<QColor> color;
    };
    TopoDS_Compound m_all;
    std::vector<Face> m_faces;
    std::map<std::string, int> m_names;
};

BoardShape::Body packageSolid(const Package& package, const FootprintBody& place) {
    const kernel::PackageBody made = kernel::packageBody(formOf(package, BodySize::Usual));
    const auto colors = doc::packageColors();
    BodyMaker maker;
    std::size_t next = 0; // the faces are named piece by piece
    for (const kernel::PackageBody::Piece& piece : made.pieces) {
        maker.addPiece(piece.solid);
        for (TopExp_Explorer it(piece.solid, TopAbs_FACE); it.More(); it.Next()) {
            const auto& [face, name] = made.shape.faces.at(next++);
            maker.addFace(face, "/" + name, colorOf(colors[static_cast<std::size_t>(piece.material)]));
        }
    }
    return std::move(maker).finish(&place);
}

BoardShape::Body modelSolid(const QString& name, const QByteArray& content, const FootprintBody& place) {
    BodyMaker maker;
    auto points = std::make_shared<std::vector<doc::BuiltConnection>>();
    for (const ModelPiece& piece : modelPieces(name, content, points.get())) {
        maker.addPiece(piece.shape);
        for (TopExp_Explorer it(piece.shape, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face face = TopoDS::Face(it.Current());
            const auto own = std::ranges::find_if(piece.colors.faces, [&](const auto& f) { return f.first.IsSame(face); });
            maker.addFace(face, "/model/Face", own != piece.colors.faces.end() ? std::optional(colorOf(own->second))
                                               : piece.colors.all             ? std::optional(colorOf(*piece.colors.all))
                                                                              : std::nullopt);
        }
    }
    auto solid = std::move(maker).finish(&place);
    if (!points->empty()) {
        const auto pose = poseOf(place);
        for (auto& point : *points) {
            point.axes.Transform(pose);
            for (auto& pin : point.pins) pin.at.Transform(pose);
        }
        solid.connections = std::move(points);
    }
    return solid;
}

// Something that lies on the board but is no part: a test point, a mark for the machine, a hole for a screw.
bool isNoPart(const Footprint& footprint) {
    if (!footprint.body.name.isEmpty() || footprint.body.height > 0.0) {
        return false;
    }
    QSet<QString> numbers;
    for (const Pad& pad : footprint.pads) {
        if (!pad.number.isEmpty()) {
            numbers.insert(pad.number);
        }
    }
    return numbers.size() <= 1;
}

// The room for a block in place of a body nobody has given: a little inside the courtyard, or over the pads.
planar::Bounds roomOf(const Footprint& footprint) {
    constexpr Length kInside = 250'000;
    planar::Bounds room;
    for (const Point p : footprint.courtyard) {
        room.add(p);
    }
    if (!room.empty() && room.high.x - room.low.x > 4 * kInside && room.high.y - room.low.y > 4 * kInside) {
        return {room.low + Point{kInside, kInside}, room.high - Point{kInside, kInside}};
    }
    room = {};
    for (const Pad& pad : footprint.pads) {
        const planar::Bounds box = copperOf(pad).bounds();
        if (!box.empty()) {
            room.add(box.low), room.add(box.high);
        }
    }
    return room;
}

// The openings of the parts, as far as the board can have them: those that lie beside it, or wholly inside another opening,
// would cut nothing.
class Drills {
public:
    Drills(BoardShape& out, const planar::Area& board) : m_out(out), m_board(board) {
        for (const BoardShape::Hole& hole : out.holes) {
            m_names.insert(hole.name);
            keep(hole.at, hole.diameter);
        }
    }

    void add(const Pad& pad, const std::string& wish, const std::string& reference, const std::string& owner) {
        const Hole& hole = *pad.hole;
        const Length across = std::min(hole.width, hole.height);
        if (across <= 0) {
            return;
        }
        std::string name = wish;
        for (int i = 2; !m_names.insert(name).second; ++i) {
            name = wish + "." + std::to_string(i);
        }
        BoardShape::Hole made{name, pad.at, across, hole.plated, name, reference, owner};
        if (hole.width == hole.height) {
            m_round.push_back(std::move(made));
        } else {
            m_slots.push_back({std::move(made), pad});
        }
    }

    void finish() {
        // The large ones first: a small one in a large one goes with it.
        std::ranges::stable_sort(m_round, std::greater{}, &BoardShape::Hole::diameter);
        for (BoardShape::Hole& hole : m_round) {
            const bool inOther = std::ranges::any_of(near(hole.at, hole.diameter), [&](const Circle& c) {
                return distance(c.at, hole.at) + 0.5 * static_cast<double>(hole.diameter) <= 0.5 * static_cast<double>(c.across) + 1.0;
            });
            if (inOther || (!m_board.contains(hole.at) && m_board.distance(planar::Area::circle(hole.at, hole.diameter / 2)) > 0.0)) {
                continue;
            }
            keep(hole.at, hole.diameter);
            m_out.holes.push_back(std::move(hole));
        }
        QStringList left;
        for (const Slot& slot : m_slots) {
            const planar::Area opening = holeOf(slot.pad);
            const planar::Bounds box = opening.bounds();
            const Point middle{(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2};
            const auto meets = [&](const Circle& c) { return opening.distance(planar::Area::circle(c.at, c.across / 2)) <= 1'000.0; };
            const bool beside = m_board.distance(opening) > 0.0;
            if (!beside && opening.subtract(m_board).empty() &&
                std::ranges::none_of(near(middle, 2 * std::max(box.high.x - box.low.x, box.high.y - box.low.y)), meets) &&
                std::ranges::none_of(m_cut, [&](const planar::Area& other) { return other.distance(opening) <= 1'000.0; })) {
                cut(slot);
                m_cut.push_back(opening);
            } else if (!beside) {
                left << QString::fromStdString(slot.hole.reference);
            }
        }
        if (!left.isEmpty()) {
            m_out.notes.push_back(QObject::tr("Slots that reach over the edge or into another opening are not cut: %1").arg(left.join(QStringLiteral(", "))).toStdString());
        }
    }

private:
    struct Circle {
        Point at;
        Length across = 0;
    };
    struct Slot {
        BoardShape::Hole hole;
        Pad pad;
    };

    static double distance(Point a, Point b) { return std::hypot(static_cast<double>(a.x - b.x), static_cast<double>(a.y - b.y)); }
    static planar::Bounds boxOf(Point at, Length across) { return {at - Point{across / 2, across / 2}, at + Point{across / 2, across / 2}}; }
    void keep(Point at, Length across) {
        m_index.put(static_cast<int>(m_kept.size()), boxOf(at, across));
        m_kept.push_back({at, across});
    }
    std::vector<Circle> near(Point at, Length across) const {
        std::vector<Circle> out;
        for (const int i : m_index.meeting(boxOf(at, across))) {
            out.push_back(m_kept[static_cast<std::size_t>(i)]);
        }
        return out;
    }
    void cut(const Slot& slot) {
        const Hole& hole = *slot.pad.hole;
        const Length r = std::min(hole.width, hole.height) / 2, half = (std::max(hole.width, hole.height) - 2 * r) / 2;
        const double angle = slot.pad.angle + (hole.height > hole.width ? 90.0 : 0.0);
        const auto at = [&](Length x, Length y) { return slot.pad.at + planar::turned({x, y}, angle); };
        const std::string key = (slot.hole.owner.empty() ? "opening." : "slot.") + slot.hole.name; // a slot is for the leads of a part
        m_out.cutouts.push_back({{key + ".1", at(-half, -r), at(half, -r), {}},
                                 {key + ".2", at(half, -r), at(half, r), at(half + r, 0)},
                                 {key + ".3", at(half, r), at(-half, r), {}},
                                 {key + ".4", at(-half, r), at(-half, -r), at(-half - r, 0)}});
    }

    BoardShape& m_out;
    const planar::Area& m_board;
    std::set<std::string> m_names;
    planar::BoxIndex m_index;
    std::vector<Circle> m_kept;
    std::vector<BoardShape::Hole> m_round;
    std::vector<Slot> m_slots;
    std::vector<planar::Area> m_cut;
};

std::vector<BoardShape::Item> itemsOf(const Design& design) {
    std::vector<BoardShape::Item> items;
    for (const PartsRow& row : partsOf(design, false)) {
        const auto cell = [&](const QString& column) { return cellOf(design, row, column).toStdString(); };
        BoardShape::Item& item = items.emplace_back();
        item.number = cell(column::kPartNumber), item.value = cell(column::kValue), item.kind = cell(column::kFootprint);
        item.description = cell(column::kDescription), item.maker = cell(column::kMaker);
        for (const QString& reference : row.references) {
            item.references.push_back(reference.toStdString());
        }
    }
    return items;
}

bool sameBoard(const BoardShape& a, const BoardShape& b) {
    return a.thickness == b.thickness && a.outline == b.outline && a.cutouts == b.cutouts && a.holes == b.holes &&
           a.placements == b.placements && a.areas == b.areas && a.bodies == b.bodies && a.finish == b.finish && a.items == b.items &&
           a.notes == b.notes && a.remark == b.remark && a.withoutPlate == b.withoutPlate && a.connectors == b.connectors;
}

// Whether copper, mask and print look the same. What the layout shows of a part comes from its component and its footprint.
bool samePrint(const Design& a, const Design& b) {
    const auto shared = [](const auto& x, const auto& y) { return x.constData() == y.constData() || x == y; };
    return a.layout == b.layout && shared(a.circuit.components, b.circuit.components) && a.footprints == b.footprints && a.fillings == b.fillings;
}

std::shared_ptr<doc::PartModel> partOf(const Design& design, std::shared_ptr<const BoardShape> shape, const doc::PartModel* before) {
    auto part = std::make_shared<doc::PartModel>();
    part->fileId = design.fileId;
    part->units = design.units;
    part->boardCount = 1;
    doc::Feature& f = part->features.emplace_back();
    f.id = solidFeature();
    f.type = doc::FeatureType::Board;
    f.name = QObject::tr("Board");
    f.body = solidPlate();
    f.board = std::move(shape);
    doc::rebuild(*part, before);
    part->stored = true; // whoever takes a copy need not build it again
    return part;
}

} // namespace

const QUuid& solidFeature() {
    static const QUuid id(QStringLiteral("{b0a2d001-5f0e-4a5c-9b1d-3c6e8f7a2001}"));
    return id;
}
const QUuid& solidPlate() {
    static const QUuid id(QStringLiteral("{b0a2d002-5f0e-4a5c-9b1d-3c6e8f7a2002}"));
    return id;
}

std::string solidKey(const Path& path, const QUuid& component) {
    std::string key;
    for (const QUuid& step : path) {
        key += step.toString(QUuid::WithoutBraces).toStdString() + ".";
    }
    return key + component.toString(QUuid::WithoutBraces).toStdString();
}

std::optional<PinRef> partOfFace(const std::string& role) {
    const QString name = QString::fromStdString(role);
    PinRef part;
    for (const QString& step : name.section(QLatin1Char('/'), 0, 0).remove(QLatin1Char('+')).split(QLatin1Char('.'))) {
        part.path << QUuid::fromString(step);
    }
    part.component = part.path.takeLast();
    if (part.component.isNull()) {
        return std::nullopt;
    }
    if (const QString lead = name.section(QLatin1Char('/'), 1, 1); lead.startsWith(QLatin1String("Pin(")) && lead.endsWith(QLatin1Char(')'))) {
        part.number = lead.sliced(4).chopped(1);
    }
    return part;
}

// --- bodies --------------------------------------------------------------------------------------------

const SolidKinds::Kind& SolidKinds::of(const Design& design, const Component* component, const TakenPart& as) {
    static const Kind nothing;
    const std::shared_ptr<const Footprint>& footprint = as.shape;
    std::shared_ptr<const LibraryPart> part = component ? design.parts.value(component->part) : nullptr;
    const FootprintChoice* choice = part ? part->choice(as.footprint) : nullptr;
    if (!choice && (!component || component->footprint != as.footprint)) { // the board has not followed yet: as others with this footprint
        for (const std::shared_ptr<const LibraryPart>& other : design.parts) {
            if (const FootprintChoice* same = other->choice(as.footprint)) {
                part = other, choice = same;
                break;
            }
        }
    }
    FootprintChoice standalone;
    if (!choice && footprint && footprint->seat) {
        standalone.model = footprint->seat->file;
        choice = &standalone;
    }
    if (!choice || !footprint || (!choice->package && choice->model.isEmpty())) {
        return nothing;
    }
    const QByteArray content = choice->package ? QByteArray() : design.models.value(choice->model);
    Known& known = m_known[{part.get(), footprint.get()}];
    if (known.kind && known.part == part && known.footprint == footprint && known.model == content) {
        return *known.kind;
    }
    const FootprintBody& body = footprint->body;
    Source source{choice->package, choice->package ? QString() : choice->model, content,
                  {body.offset[0], body.offset[1], body.offset[2], body.turn[0], body.turn[1], body.turn[2]}};
    if (source.package) {
        source.package->name.clear(); // two that differ in nothing else look the same
    }
    auto found = std::ranges::find(m_kinds, source, &decltype(m_kinds)::value_type::first);
    if (found == m_kinds.end()) {
        auto kind = std::make_unique<Kind>();
        try {
            if (!choice->package && content.isEmpty()) {
                throw std::runtime_error(QObject::tr("The board has no copy of the model %1.").arg(choice->model).toStdString());
            }
            auto made = std::make_shared<BoardShape::Body>(choice->package ? packageSolid(*choice->package, body)
                                                                          : modelSolid(choice->model, content, body));
            const std::array<double, 6> box = kernel::shapeBounds(made->shape.shape);
            kind->low = {planar::fromMm(box[0]), planar::fromMm(box[1])};
            kind->high = {planar::fromMm(box[3]), planar::fromMm(box[4])};
            kind->height = planar::fromMm(box[5]);
            kind->body = std::move(made);
            kind->name = "kind" + std::to_string(m_kinds.size() + 1);
        } catch (const std::exception& e) {
            kind->fault = QString::fromUtf8(e.what());
            spdlog::warn("no 3D body for {}: {}", as.reference.toStdString(), e.what());
        }
        found = m_kinds.insert(m_kinds.end(), {std::move(source), std::move(kind)});
    }
    known = {part, footprint, content, found->second.get()};
    return *known.kind;
}

// --- the board -----------------------------------------------------------------------------------------

SolidBoard::SolidBoard()
    : m_print(std::make_shared<SolidPrint>()), m_shape(std::make_shared<BoardShape>()), m_part(std::make_shared<doc::PartModel>()) {}

namespace {

// Keep the same snapshot for the view and for exporting copper, even after the view has drawn it.
struct DesignPrint final : doc::BoardPrint {
    DesignPrint(std::shared_ptr<SolidPrint> print, const Design& snapshot)
        : BoardPrint([this, print] { return print->layersOf(design); }), design(snapshot) {}
    Design design;
};

} // namespace

const Design* designOf(const doc::PartModel& part) {
    if (part.prints.size() == 1 && part.feature(solidFeature())) {
        if (auto* print = dynamic_cast<const DesignPrint*>(part.prints.front().print.get())) {
            return &print->design;
        }
    }
    return nullptr;
}

void SolidBoard::printOn(doc::PartModel& part) const {
    part.prints = {{std::make_shared<DesignPrint>(m_print, m_parts.design()), {}}};
}

std::shared_ptr<const BoardShape> SolidBoard::shapeOf() {
    const Design& design = m_parts.design();
    auto out = std::make_shared<BoardShape>(boardShapeOf(design));
    const Stack& stack = design.layout.stack;
    out->finish = BoardShape::Finish{stack.topMask > 0 ? stack.maskColor : kLaminate, stack.bottomMask > 0 ? stack.maskColor : kLaminate, kLaminate, kFinishedCopper};
    out->withoutPlate = out->outline.empty();
    if (out->withoutPlate) {
        out->remark = QObject::tr("The board has no outline that closes yet, so only its parts are shown. Draw it in the board's Outline sketch.").toStdString();
    }
    const planar::Area none;
    Drills drills(*out, out->withoutPlate ? none : design.form.shape->board);

    struct Placed { // as the board has it: what the circuit says is something else until the layout is brought up to date
        TakenPart as;
        const Placement* placement;
        const Component* component; // null: gone from the circuit
    };
    std::vector<Placed> placed;
    for (const Placement& p : design.layout.placements) {
        const Component* c = m_parts.component(p.component);
        if (p.taken || c) {
            placed.push_back({p.taken ? *p.taken : m_parts.now(p.path, *c), &p, c});
        }
    }
    std::ranges::sort(placed, [](const Placed& a, const Placed& b) {
        const int order = compareNames(a.as.reference, b.as.reference);
        return order != 0 ? order < 0 : a.placement->id < b.placement->id;
    });
    QHash<QUuid, QString> nets = netNames(design);
    for (const Net& net : design.circuit.nets) {
        if (!net.given) {
            nets.remove(net.id); // the number it has in its name changes with every edit
        }
    }
    std::set<std::string> keys;
    QStringList blocks, faults;
    for (const auto& [as, p, c] : placed) {
        if (!as.shape) {
            continue;
        }
        const QString& reference = as.reference;
        const Footprint& footprint = *as.shape;
        const SolidKinds::Kind& kind = m_kinds.of(design, c, as);
        BoardShape::Placement item;
        item.key = solidKey(p->path, p->component);
        while (!keys.insert(item.key).second) {
            item.key += "+"; // the same part twice: a damaged file, and still both are shown
        }
        item.sourceId = item.key;
        item.reference = reference.toStdString();
        const std::vector<PlacedPad> pads = m_parts.pads(*p);
        const bool fixing = !kind.body && isNoPart(footprint) && std::ranges::any_of(pads, [](const PlacedPad& pad) { return pad.pad.hole.has_value(); });
        if (!out->withoutPlate) {
            const PlacedPad* largest = nullptr; // the hole for the screw, whatever stands round it
            for (const PlacedPad& pad : pads) {
                if (pad.pad.hole && (!largest || std::max(pad.pad.hole->width, pad.pad.hole->height) > std::max(largest->pad.hole->width, largest->pad.hole->height))) {
                    largest = &pad;
                }
                if (pad.pad.hole && !fixing) {
                    const std::string number = pad.pad.number.isEmpty() ? "hole" : pad.pad.number.toStdString();
                    std::string name = item.key + "." + number;
                    std::ranges::replace_if(name, [](char ch) { return ch == '/' || ch == '^'; }, '_'); // these divide the names of faces
                    drills.add(pad.pad, name, item.reference + "." + number, item.key);
                }
            }
            if (fixing) {
                drills.add(largest->pad, item.key, item.reference, {});
            }
        }
        if ((c && c->doNotFit) || (!kind.body && isNoPart(footprint))) {
            continue; // nothing stands there
        }
        item.value = as.value.toStdString();
        item.kind = as.footprint.toStdString();
        item.at = p->place.at;
        item.bottom = p->place.bottom;
        // A board turns its parts over front to back, a layout left to right: half a turn lies between the two.
        item.angle = turnOf(p->place.bottom ? p->place.angle + 180.0 : p->place.angle);
        const QHash<QString, QString> names = c ? padNames(design, *c) : QHash<QString, QString>();
        if (const auto way = design.connectors.constFind(QString::fromStdString(item.key)); way != design.connectors.cend()) {
            out->connectors[item.key] = *way;
        } else if (c && isPlug(design, *c)) {
            out->connectors[item.key] = doc::BoardWay::Yes;
        }
        for (std::size_t i = 0; i < pads.size(); ++i) {
            if (!pads[i].pad.number.isEmpty()) {
                item.pins.push_back({pads[i].pad.number.toStdString(), nets.value(pads[i].net).toStdString(), footprint.pads[pads[i].index].at,
                                     names.value(pads[i].pad.number).toStdString()});
            }
        }
        if (kind.body) {
            item.body = kind.name;
            item.low = kind.low, item.high = kind.high;
            item.height = kind.height;
            out->bodies.emplace(kind.name, kind.body);
        } else {
            const planar::Bounds room = roomOf(footprint);
            if (room.empty() || room.low.x >= room.high.x || room.low.y >= room.high.y) {
                continue;
            }
            item.low = room.low, item.high = room.high;
            item.height = footprint.body.height > 0.0 ? planar::fromMm(footprint.body.height) : doc::BoardOptions{}.defaultHeight;
            item.guessed = true;
            (kind.fault.isEmpty() ? blocks : faults) << (kind.fault.isEmpty() ? reference : QStringLiteral("%1: %2").arg(reference, kind.fault));
        }
        out->placements.push_back(std::move(item));
    }
    if (!out->withoutPlate) {
        drills.finish();
    }
    if (!blocks.isEmpty()) {
        constexpr qsizetype kNamed = 12;
        QString names = blocks.mid(0, kNamed).join(QStringLiteral(", "));
        if (blocks.size() > kNamed) {
            names = QObject::tr("%1 and %n more", nullptr, static_cast<int>(blocks.size() - kNamed)).arg(names);
        }
        out->notes.push_back(QObject::tr("A block stands for what has no 3D body: %1").arg(names).toStdString());
    }
    for (const QString& fault : faults) {
        out->notes.push_back(fault.toStdString());
    }
    // Grouping the parts takes longer than the rest, and only an edit of the circuit changes it.
    const bool sameParts = m_listed && m_listed->first.constData() == design.circuit.components.constData() && m_listed->second == design.parts;
    out->items = sameParts ? m_shape->items : itemsOf(design);
    m_listed.emplace(design.circuit.components, design.parts);
    return out;
}

bool SolidBoard::follow(const Design& now) {
    const Design previous = m_parts.design();
    m_parts.follow(now);
    std::shared_ptr<const BoardShape> shape = shapeOf();
    const bool isFirst = m_part->features.empty();
    if (!isFirst && sameBoard(*m_wanted, *shape)) {
        const bool printed = samePrint(previous, now);
        if (printed && m_part->units == now.units && m_part->fileId == now.fileId) {
            return false;
        }
        auto part = std::make_shared<doc::PartModel>(*m_part);
        part->units = now.units;
        part->fileId = now.fileId;
        if (!printed) {
            printOn(*part);
        }
        m_part = std::move(part);
        return true;
    }
    m_wanted = shape;
    const doc::PartModel* before = isFirst ? nullptr : m_part.get();
    std::shared_ptr<doc::PartModel> part = partOf(now, shape, before);
    const auto failed = [&] { return part->features.front().state == doc::FeatureState::Error; };
    if (failed()) { // one odd opening must not take the whole board away
        auto plain = std::make_shared<BoardShape>(*shape);
        const QString why = part->features.front().message;
        std::erase_if(plain->holes, [](const BoardShape::Hole& hole) { return !hole.owner.empty(); });
        std::erase_if(plain->cutouts, [](const BoardShape::Loop& loop) { return loop.front().id.starts_with("slot."); });
        plain->remark = QObject::tr("The holes of the parts could not be cut into the board: %1").arg(why).toStdString();
        shape = plain;
        part = partOf(now, shape, before);
        if (failed()) {
            plain = std::make_shared<BoardShape>(*plain);
            plain->withoutPlate = true;
            plain->remark = QObject::tr("The board itself could not be made, so only its parts are shown: %1").arg(part->features.front().message).toStdString();
            shape = plain;
            part = partOf(now, shape, before);
        }
    }
    m_shape = std::move(shape);
    printOn(*part);
    m_part = std::move(part);
    return true;
}

std::shared_ptr<const doc::PartModel> solidOf(const Design& design) {
    SolidBoard board;
    board.follow(design);
    return board.part();
}

// Include the through vias which the interactive model leaves covered.
std::shared_ptr<const doc::PartModel> drilledPlate(const Design& design, const BoardShape& source, bool plated,
                                                   std::optional<Length> thickness) {
    auto shape = std::make_shared<BoardShape>(source);
    shape->thickness = thickness.value_or(shape->thickness);
    shape->placements.clear();
    shape->bodies.clear();
    Drills drills(*shape, design.form.shape->board);
    for (const Via& via : design.layout.vias) {
        Pad pad;
        pad.at = via.at;
        pad.hole = Hole{via.hole, via.hole, true};
        drills.add(pad, "via." + via.id.toString(QUuid::WithoutBraces).toStdString(), {}, "via");
    }
    drills.finish();
    if (!plated && shape->finish) {
        shape->finish->plated = shape->finish->edge;
    }
    return partOf(design, shape, nullptr);
}

LoadedSolid loadSolid(const QString& path) {
    LoadedDesign loaded = loadDesign(path);
    if (!loaded.ok) {
        return {nullptr, loaded.error};
    }
    settle(loaded.design);
    return {componentOf(loaded.design), {}};
}

QUuid designFileId(const QString& path) {
    try {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return {};
        }
        nlohmann::json settings;
        if (file.peek(64).trimmed().startsWith('{')) {
            const nlohmann::json all = nlohmann::json::parse(file.readAll().toStdString());
            settings = all.at("settings");
        } else {
            file.close();
            settings = nlohmann::json::parse(doc::readArchiveEntry(path, QStringLiteral("settings.json")).toStdString());
        }
        return QUuid::fromString(QString::fromStdString(settings.at("fileId").get<std::string>()));
    } catch (const std::exception&) {
        return {};
    }
}

} // namespace bl::board
