#include "board/StepBoard.h"

#include "kernel/ShapeInfo.h"
#include "kernel/StepAssembly.h"

#include <BRep_Builder.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Wire.hxx>

#include <QCryptographicHash>
#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <unordered_map>

namespace bl::board {
using doc::BoardShape;
using planar::fromMm;
using planar::toMm;
using std::string;

bool isStepBoard(const QString& file) {
    return kernel::importFormatFor(file.toStdWString()) == kernel::ImportFormat::Step;
}

ChoosePlate::ChoosePlate(const QStringList& candidates)
    : std::runtime_error(QObject::tr("Choose the plate by solid number (plate=…). Candidates are %1.")
                             .arg(candidates.join(", ")).toStdString()), choices(candidates) {}

namespace {
struct Solid { // or all the solids of one component
    string name, kind;
    TopoDS_Shape shape;
    gp_Dir x;
};

struct Plate {
    size_t index;
    gp_Dir normal;
    double bottom, thickness, area;
    TopoDS_Face face, opposite;
    int supports = 0;
};

struct Flat {
    gp_Dir normal;
    double offset, area;
    TopoDS_Face face;
};

std::array<double, 6> bounds(const TopoDS_Shape& shape) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    const auto low = box.CornerMin(), high = box.CornerMax();
    return {low.X(), low.Y(), low.Z(), high.X(), high.Y(), high.Z()};
}

// Align the plate to XY, keeping the file's X direction when possible.
// Put its lower face at zero without moving the in-plane origin.
gp_Trsf axes(const Plate& p, bool flip) {
    const gp_Dir up = flip ? p.normal.Reversed() : p.normal;
    auto x = std::abs(up.X()) < 0.99 ? gp::DX() : gp::DY();
    gp_Trsf tr;
    const auto at = p.bottom + (flip ? p.thickness : 0);
    tr.SetTransformation(gp_Ax3(gp_Pnt(p.normal.XYZ() * at), up, x));
    return tr;
}

// These ratios are recognition heuristics. The dimensions all come from the solid.
// Keep a broad opposing pair even if other parts are fused to one of its faces.
std::optional<Plate> candidate(const Solid& body, size_t index) {
    std::vector<Flat> flats;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        auto face = TopoDS::Face(it.Current());
        auto plane = kernel::planeOfFace(face);
        if (!plane) continue;
        auto n = plane->Axis().Direction();
        flats.push_back({n, n.XYZ().Dot(plane->Location().XYZ()), kernel::shapeArea(face), face});
    }
    std::ranges::sort(flats, std::greater{}, &Flat::area);
    std::optional<Plate> best;
    for (size_t i = 0; i < flats.size(); ++i) {
        const auto& a = flats[i];
        if (a.area < 0.2 * flats.front().area) break;
        for (size_t j = i + 1; j < flats.size(); ++j) {
            const auto& b = flats[j];
            if (b.area < 0.25 * a.area || (best && b.area <= best->area)) break;
            if (a.normal.Dot(b.normal) > -1 + 1e-9) continue;
            const auto thickness = a.offset + b.offset;
            if (thickness < 1e-6 || b.area < 10 * thickness * thickness) continue;
            auto n = a.normal;
            int axis = 1;
            for (int k : {2, 3})
                if (std::abs(n.Coord(k)) > std::abs(n.Coord(axis))) axis = k;
            const bool positive = n.Coord(axis) >= 0;
            if (!positive) n.Reverse();
            Plate trial{index, n, positive ? -b.offset : -a.offset, thickness, b.area, a.face, b.face};
            const auto ext = bounds(a.face.Moved(TopLoc_Location(axes(trial, false))));
            if (std::min(ext[3] - ext[0], ext[4] - ext[1]) >= 2.5 * thickness) best = trial;
        }
    }
    return best;
}

Plate choose(const std::vector<Solid>& bodies, int requested) {
    std::vector<Plate> choices;
    for (size_t i = 0; i < bodies.size(); ++i) {
        if (requested && int(i + 1) != requested) continue;
        if (auto p = candidate(bodies[i], i)) choices.push_back(*p);
    }
    if (choices.empty())
        throw std::runtime_error(QObject::tr("No board plate found. Choose a STEP file with a thin solid and two broad parallel faces.").toStdString());
    if (choices.size() == 1) return choices.front();
    std::vector<std::array<double, 6>> boxes;
    for (const auto& b : bodies) boxes.push_back(bounds(b.shape));
    for (auto& p : choices) {
        const auto toBoard = axes(p, false);
        const auto box = bounds(p.face.Moved(TopLoc_Location(toBoard)));
        for (size_t i = 0; i < boxes.size(); ++i) {
            if (i == p.index) continue;
            const auto& b = boxes[i];
            gp_Pnt mid((b[0] + b[3]) / 2, (b[1] + b[4]) / 2, (b[2] + b[5]) / 2);
            mid.Transform(toBoard);
            if (mid.X() < box[0] || mid.X() > box[3] || mid.Y() < box[1] || mid.Y() > box[4]) continue;
            const double dz = (std::abs(p.normal.X()) * (b[3] - b[0]) +
                               std::abs(p.normal.Y()) * (b[4] - b[1]) +
                               std::abs(p.normal.Z()) * (b[5] - b[2])) / 2;
            if (mid.Z() - dz <= 2 * p.thickness && mid.Z() + dz >= -p.thickness) ++p.supports;
        }
    }
    std::ranges::sort(choices, [](const auto& a, const auto& b) {
        return std::tie(a.supports, a.area) > std::tie(b.supports, b.area);
    });
    const auto& first = choices.front();
    if (first.supports > choices[1].supports || first.area > 1.5 * choices[1].area) return first;
    QStringList lines;
    for (const auto& p : choices)
        lines << QObject::tr("%1. %2 (%3 mm thick, %4 mm²)").arg(p.index + 1)
                     .arg(QString::fromStdString(bodies[p.index].name)).arg(p.thickness).arg(p.area);
    throw ChoosePlate(lines);
}

planar::Point xy(const gp_Pnt& p) { return {fromMm(p.X()), fromMm(p.Y())}; }

using Walls = std::unordered_map<TopoDS_Shape, string, TopTools_ShapeMapHasher, TopTools_ShapeMapHasher>;

// STEP writers can start a wire on any edge and walk it in either direction.
// Identify a wall by the curve on the plate, independent of that order.
string edgeId(const BRepAdaptor_Curve& curve, double a, double b) {
    auto start = xy(curve.Value(a)), end = xy(curve.Value(b));
    if (end < start) std::swap(start, end);
    QByteArray data;
    for (auto p : {start, xy(curve.Value((a + b) / 2)), end}) {
        data.append(QByteArray::number(p.x)).append(',').append(QByteArray::number(p.y)).append(';');
    }
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().left(24).toStdString();
}

BoardShape::Loop contour(const TopoDS_Wire& wire, const TopoDS_Face& face, Walls& walls) {
    BoardShape::Loop loop;
    for (BRepTools_WireExplorer it(wire, face); it.More(); it.Next()) {
        const auto edge = it.Current();
        if (BRep_Tool::Degenerated(edge)) continue;
        BRepAdaptor_Curve curve(edge);
        double a = curve.FirstParameter(), b = curve.LastParameter();
        if (edge.Orientation() == TopAbs_REVERSED) std::swap(a, b);
        const bool circle = curve.GetType() == GeomAbs_Circle;
        // The solid itself stays exact. The editable line/arc outline takes
        // chords for other curves and two semicircles for a circular border.
        const int n = circle ? (xy(curve.Value(a)) == xy(curve.Value(b)) ? 2 : 1) :
                      curve.GetType() == GeomAbs_Line ? 1 : 64;
        const auto name = edgeId(curve, a, b);
        walls.emplace(edge, "outline." + name);
        for (int j = 0; j < n; ++j) {
            const auto sample = [&](double k) { return xy(curve.Value(a + k * (b - a) / n)); };
            auto start = sample(j), end = sample(j + 1);
            if (start == end) continue;
            BoardShape::Edge segment{j == 0 ? name : name + "." + std::to_string(j), start, end};
            if (circle) segment.via = sample(j + 0.5);
            loop.push_back(segment);
        }
    }
    return loop;
}

std::optional<BoardShape::Hole> roundHole(const TopoDS_Wire& wire) {
    std::optional<BoardShape::Hole> hole;
    double turn = 0;
    for (TopExp_Explorer it(wire, TopAbs_EDGE); it.More(); it.Next()) {
        BRepAdaptor_Curve edge(TopoDS::Edge(it.Current()));
        if (edge.GetType() != GeomAbs_Circle) return {};
        auto circle = edge.Circle();
        const auto at = xy(circle.Location());
        const auto diameter = fromMm(2 * circle.Radius());
        if (!hole) hole = BoardShape::Hole{"", at, diameter};
        if (hole->at != at || hole->diameter != diameter) return {};
        turn += std::abs(edge.LastParameter() - edge.FirstParameter());
    }
    return std::abs(turn - 2 * std::numbers::pi) < 1e-6 ? hole : std::nullopt;
}

void readPlate(BoardShape& board, const Solid& source, const Plate& choice, const gp_Trsf& transform) {
    const TopLoc_Location location(transform);
    const auto solid = source.shape.Moved(location);
    board.models.emplace("plate", solid);
    board.thickness = fromMm(choice.thickness);
    const auto face = TopoDS::Face(choice.face.Moved(location));
    const auto rim = BRepTools::OuterWire(face);
    const auto other = TopoDS::Face(choice.opposite.Moved(location));
    const auto otherRim = BRepTools::OuterWire(other);
    std::vector<planar::Point> openings;
    for (TopExp_Explorer it(other, TopAbs_WIRE); it.More(); it.Next()) {
        if (it.Current().IsSame(otherRim)) continue;
        if (auto hole = roundHole(TopoDS::Wire(it.Current()))) openings.push_back(hole->at);
    }
    Walls walls;
    board.outline = contour(rim, face, walls);
    if (board.outline.empty()) throw std::runtime_error(QObject::tr("The board has no outer edge.").toStdString());
    for (TopExp_Explorer it(face, TopAbs_WIRE); it.More(); it.Next()) {
        if (it.Current().IsSame(rim)) continue;
        const auto wire = TopoDS::Wire(it.Current());
        auto hole = roundHole(wire);
        if (hole && std::ranges::find(openings, hole->at) != openings.end()) {
            const auto name = "H" + std::to_string(board.holes.size() + 1);
            hole->reference = hole->name = name;
            hole->sourceId = name;
            for (TopExp_Explorer e(wire, TopAbs_EDGE); e.More(); e.Next())
                walls.emplace(e.Current(), "hole:" + std::to_string(board.holes.size()));
            board.holes.push_back(*hole);
        } else {
            board.cutouts.push_back(contour(wire, face, walls));
        }
    }
    for (TopExp_Explorer it(solid, TopAbs_FACE); it.More(); it.Next()) {
        const auto surface = TopoDS::Face(it.Current());
        string role;
        if (auto plane = kernel::planeOfFace(surface)) {
            const auto z = plane->Location().Z();
            if (std::abs(plane->Axis().Direction().Z()) > 1 - 1e-8) {
                if (std::abs(z) < 1e-6) role = "bottom";
                else if (std::abs(z - choice.thickness) < 1e-6) role = "top";
            }
        }
        if (role.empty()) {
            for (TopExp_Explorer e(surface, TopAbs_EDGE); e.More() && role.empty(); e.Next()) {
                auto found = walls.find(e.Current());
                if (found != walls.end()) role = found->second;
            }
        }
        if (role.empty()) role = "detail." + std::to_string(board.plateFaces.size());
        board.plateFaces.push_back(role);
    }
}

// Look at the instance before the shared definition. A package number
// after a colon is a value, not part of the reference.
string reference(const Solid& body) {
    static const QRegularExpression ref(QStringLiteral(R"((?:^|[^a-zA-Z0-9])([A-Za-z]{1,8}[0-9]+[A-Za-z]?)(?=$|[^A-Za-z0-9]))"));
    for (const auto& raw : {body.name, body.kind}) {
        const auto text = QString::fromStdString(raw).trimmed();
        if (text.contains("translator", Qt::CaseInsensitive)) continue;
        const auto match = ref.match(text);
        if (!match.hasMatch()) continue;
        const auto name = match.captured(1);
        if (name.startsWith("Part", Qt::CaseInsensitive) || name.startsWith("Solid", Qt::CaseInsensitive)) continue;
        return name.toStdString();
    }
    return {};
}

// This key is only a hint for matching. Two different solids never share a
// stored model merely because their dimensions or volume happen to agree.
string fingerprint(const TopoDS_Shape& shape) {
    QByteArray data;
    const auto add = [&](double value) {
        data.append(QByteArray::number(std::llround(value * 100000))).append(',');
    };
    for (auto d : bounds(shape)) add(d);
    add(kernel::shapeVolume(shape));
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto f = TopoDS::Face(it.Current());
        add(int(BRepAdaptor_Surface(f).GetType()));
        add(kernel::shapeArea(f));
        for (auto d : bounds(f)) add(d);
    }
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().toStdString();
}

void place(BoardShape& board, const Solid& body, const gp_Trsf& transform, std::set<string>& used,
           std::map<string, std::vector<string>>& models) {
    auto solid = body.shape.Moved(TopLoc_Location(transform));
    const auto b = bounds(solid);
    BoardShape::Placement p;
    p.bottom = b[2] + b[5] < toMm(board.thickness);
    p.height = fromMm(p.bottom ? -b[2] : b[5] - toMm(board.thickness));
    if (p.height < board.link->options.minimumHeight && board.link->options.minimumHeight > 0) return;
    p.height = std::max<int64_t>(0, p.height);
    p.at = {fromMm((b[0] + b[3]) / 2), fromMm((b[1] + b[4]) / 2)};
    const auto x = body.x.Transformed(transform);
    const auto radians = std::atan2(x.Y(), x.X());
    p.angle = radians * 180 / std::numbers::pi;
    gp_Trsf pose;
    pose.SetRotation(gp::OZ(), radians);
    if (p.bottom) {
        gp_Trsf flip;
        flip.SetRotation(gp::OX(), std::numbers::pi);
        pose.Multiply(flip);
    }
    pose.SetTranslationPart(gp_Vec(toMm(p.at.x), toMm(p.at.y), p.bottom ? 0 : toMm(board.thickness)));
    auto local = solid.Moved(TopLoc_Location(pose.Inverted()));
    const auto box = bounds(local);
    p.low = {fromMm(box[0]), fromMm(box[1])};
    p.high = {fromMm(box[3]), fromMm(box[4])};
    const auto signature = fingerprint(local);
    // Share repeats of the same definition only in the same local position.
    auto& same = models[signature];
    for (const auto& key : same) {
        const auto& other = board.models.at(key);
        if (!local.IsPartner(other)) continue;
        const auto delta = local.Location().Transformation().Inverted() * other.Location().Transformation();
        bool identical = true;
        for (int i = 1; i <= 3; ++i)
            for (int j = 1; j <= 4; ++j)
                identical &= std::abs(delta.Value(i, j) - (i == j ? 1 : 0)) < 1e-9;
        if (identical) p.body = key;
    }
    if (p.body.empty()) {
        p.body = signature + "." + std::to_string(same.size());
        same.push_back(p.body);
        board.models.emplace(p.body, local);
    }
    p.reference = reference(body);
    p.kind = body.kind;
    if (p.kind.find("translator") != string::npos) p.kind.clear();
    if (p.reference.empty() || used.contains(p.reference)) {
        p.guessed = true;
        auto label = QStringLiteral("Part %1 x %2 at %3,%4")
                         .arg(box[3] - box[0], 0, 'g', 5).arg(box[4] - box[1], 0, 'g', 5)
                         .arg(toMm(p.at.x)).arg(toMm(p.at.y));
        p.reference = label.toStdString();
    }
    p.reference = p.key = distinctName(used, p.reference);
    p.sourceId = p.key;
    board.placements.push_back(std::move(p));
}
// The components of the board. One is often a body and all its pins, so that it is as many solids or
// even an assembly of its own: it stays one part with one name.
class Components {
public:
    Components(const kernel::StepAssembly& data, size_t plate) : m_data(data), m_plate(plate), m_groups(data.groups.size()) {
        walk(data.groups.back(), {});
    }
    std::vector<Solid> found;

private:
    size_t leaves(const kernel::StepGroup& group) const {
        size_t n = 0;
        for (const auto& use : group.uses) n += use.group ? leaves(m_data.groups[use.index]) : 1;
        return n;
    }

    // Built once for each definition, so that repeated components share it.
    const TopoDS_Shape& part(size_t index) {
        auto& shape = m_parts[index];
        if (!shape.IsNull()) return shape;
        std::vector<TopoDS_Shape> solids;
        for (TopExp_Explorer it(m_data.parts[index].shape, TopAbs_SOLID); it.More(); it.Next()) solids.push_back(it.Current());
        return shape = together(solids);
    }
    const TopoDS_Shape& group(size_t index) {
        auto& shape = m_groups[index];
        if (!shape.IsNull()) return shape;
        std::vector<TopoDS_Shape> inside;
        for (const auto& use : m_data.groups[index].uses) {
            const auto& one = use.group ? group(use.index) : part(use.index);
            if (TopExp_Explorer(one, TopAbs_SOLID).More()) inside.push_back(one.Moved(TopLoc_Location(use.at)));
        }
        return shape = together(inside);
    }
    static TopoDS_Shape together(const std::vector<TopoDS_Shape>& shapes) {
        if (shapes.size() == 1) return shapes.front();
        TopoDS_Compound all;
        BRep_Builder builder;
        builder.MakeCompound(all);
        for (const auto& s : shapes) builder.Add(all, s);
        return all;
    }

    void walk(const kernel::StepGroup& in, const gp_Trsf& at) {
        for (const auto& use : in.uses) {
            const auto here = at * use.at;
            const auto add = [&](const string& kind, const TopoDS_Shape& shape) {
                if (TopExp_Explorer(shape, TopAbs_SOLID).More())
                    found.push_back({use.name, kind, shape.Moved(TopLoc_Location(here)), gp::DX().Transformed(here)});
            };
            if (!use.group) {
                if (m_leaf++ != m_plate) add(m_data.parts[use.index].name, part(use.index));
                continue;
            }
            const auto& inner = m_data.groups[use.index];
            const auto n = leaves(inner);
            static const QRegularExpression designator(QStringLiteral("^[A-Za-z]{1,3}[0-9]+[A-Za-z]?$"));
            const auto name = reference({use.name, inner.name, {}, {}});
            const bool plate = m_plate >= m_leaf && m_plate < m_leaf + n;
            if (!plate && designator.match(QString::fromStdString(name)).hasMatch()) {
                m_leaf += n;
                add(inner.name, group(use.index));
            } else {
                walk(inner, here);
            }
        }
    }

    const kernel::StepAssembly& m_data;
    const size_t m_plate; // which of the parts placed, in their order
    size_t m_leaf = 0;
    std::map<size_t, TopoDS_Shape> m_parts;
    std::vector<TopoDS_Shape> m_groups;
};
} // namespace

void readStepBoard(BoardShape& board, Progress progress) {
    const auto& options = board.link->options;
    auto imported = kernel::importStep(QString::fromStdString(board.link->path).toStdWString());
    if (!imported.ok) throw std::runtime_error(imported.error);
    const auto data = kernel::assemblyOf(imported);
    std::vector<Solid> bodies;
    std::vector<size_t> owners;
    for (const auto& instance : data.instances) {
        const auto& part = data.parts.at(instance.part);
        const auto at = TopLoc_Location(instance.at);
        for (TopExp_Explorer it(part.shape, TopAbs_SOLID); it.More(); it.Next()) {
            bodies.push_back({instance.name, part.name, it.Current().Moved(at), gp::DX().Transformed(instance.at)});
            owners.push_back(size_t(&instance - data.instances.data()));
        }
    }
    const auto plate = choose(bodies, options.plate);
    const auto transform = axes(plate, options.bottomUp);
    readPlate(board, bodies.at(plate.index), plate, transform);
    std::set<string> used{"top", "bottom"};
    for (const auto& h : board.holes) used.insert(h.name);
    std::map<string, std::vector<string>> models;
    if (options.withParts) {
        const auto home = owners[plate.index];
        auto parts = Components(data, home).found;
        for (size_t i = 0; i < bodies.size(); ++i) { // beside the plate in one definition: its name is not theirs
            if (owners[i] == home && i != plate.index) parts.push_back({{}, {}, bodies[i].shape, bodies[i].x});
        }
        for (size_t i = 0; i < parts.size(); ++i) {
            if (progress) progress(int(i), int(parts.size()));
            place(board, parts[i], transform, used, models);
        }
        if (progress) progress(int(parts.size()), int(parts.size()));
    }
    if (bodies.size() == 1)
        board.link->messages.push_back(QObject::tr("One solid. Any joined parts stay on the plate and cannot be selected separately.").toStdString());
}

void matchStepBoard(const BoardShape& before, BoardShape& after, QStringList& messages) {
    // Keep the names of the fixing holes already present. A new hole in an
    // earlier position in the STEP tree must never steal an existing mate.
    std::set<string> names;
    for (const auto& h : before.holes) names.insert(h.name);
    for (const auto& p : after.placements) names.insert(p.reference);
    size_t next = 1;
    for (auto& hole : after.holes) {
        const auto old = std::ranges::find_if(before.holes, [&](const auto& h) { // to a micrometre: programs round
            return std::abs(h.at.x - hole.at.x) <= 1000 && std::abs(h.at.y - hole.at.y) <= 1000;
        });
        if (old != before.holes.end()) hole.reference = old->reference;
        else {
            do { hole.reference = "H" + std::to_string(next++); } while (names.contains(hole.reference));
            names.insert(hole.reference);
        }
        hole.name = hole.sourceId = hole.reference;
    }
    using Part = BoardShape::Placement;
    std::set<const Part*> paired;
    std::set<Part*> matched;
    std::set<string> keys;
    for (const auto& old : before.placements) keys.insert(old.sourceId);
    const auto pair = [&](const Part& old, Part& now, bool guessed) {
        if (guessed) {
            messages << QObject::tr("Guessed match for %1 at (%2, %3) mm by shape and position.")
                            .arg(QString::fromStdString(old.reference)).arg(toMm(now.at.x)).arg(toMm(now.at.y));
            if (now.guessed && !old.guessed) now.reference = old.reference;
        }
        now.sourceId = old.sourceId;
        paired.insert(&old);
        matched.insert(&now);
    };
    for (auto& now : after.placements) {
        if (now.guessed) continue;
        auto old = std::ranges::find(before.placements, now.reference, &Part::reference);
        if (old != before.placements.end() && !old->guessed) pair(*old, now, false);
    }
    struct Choice {
        double distance;
        const Part* old;
        Part* now;
    };
    std::vector<Choice> choices;
    for (auto& now : after.placements) {
        if (matched.contains(&now)) continue;
        for (const auto& old : before.placements) {
            if (paired.contains(&old) || old.bottom != now.bottom ||
                old.body.substr(0, 64) != now.body.substr(0, 64)) continue;
            const auto d = old.at - now.at;
            choices.push_back({std::hypot(double(d.x), double(d.y)), &old, &now});
        }
    }
    std::ranges::stable_sort(choices, {}, &Choice::distance);
    for (const auto& c : choices)
        if (!paired.contains(c.old) && !matched.contains(c.now)) pair(*c.old, *c.now, true);
    for (auto& now : after.placements)
        if (!matched.contains(&now)) now.sourceId = distinctName(keys, now.reference);
}
} // namespace bl::board
