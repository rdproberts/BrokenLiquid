#include "doc/Fitting.h"

#include "doc/Connection.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>

#include <QObject>

#include <cmath>
#include <numbers>

namespace bl::doc {
namespace {

TopoDS_Shape box(double x, double y, double z, double width, double depth, double height) {
    return BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), width, depth, height).Shape();
}

TopoDS_Shape round(double diameter, double length, double z = 0, double x = 0, double y = 0) {
    return BRepPrimAPI_MakeCylinder(gp_Ax2({x, y, z}, gp::DZ()), diameter / 2, length).Shape();
}

TopoDS_Shape hex(double flats, double z, double height) {
    BRepBuilderAPI_MakePolygon polygon;
    for (int i = 0; i < 6; ++i) {
        double a = i * std::numbers::pi / 3;
        double r = flats / std::sqrt(3.);
        polygon.Add(gp_Pnt(r * std::cos(a), r * std::sin(a), z));
    }
    polygon.Close();
    return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(polygon.Wire()), gp_Vec(0, 0, height)).Shape();
}

// A row of separate pins or holes is a single tool. Each keeps its own name.
struct Tool {
    BRep_Builder builder;
    TopoDS_Compound compound;
    kernel::NamedShape named;

    Tool() { builder.MakeCompound(compound); }
    void add(const TopoDS_Shape& shape, const std::string& key) {
        builder.Add(compound, shape);
        const auto part = kernel::namedImport(shape, key);
        named.faces.insert(named.faces.end(), part.faces.begin(), part.faces.end());
        named.shape = compound;
    }
};

struct Maker {
    const Fitting& p;
    std::string key;
    ConnectionParams connection;
    kernel::NamedShape body;

    double operator[](const char* k) const { return p.sizes.value(k); }
    void add(const TopoDS_Shape& s, const std::string& name) {
        auto part = kernel::namedImport(s, key + name);
        body = body.isNull() ? part : kernel::fuse(body, part);
        if (body.isNull()) throw std::runtime_error("The pieces could not be joined.");
    }
    void cut(const TopoDS_Shape& s, const std::string& name) {
        body = kernel::cut(body, kernel::namedImport(s, key + name));
        if (body.isNull()) throw std::runtime_error("The opening could not be made.");
    }

    QString strip() {
        const auto& s = p.sizes;
        const bool socket = p.kind == "socket", block = p.kind == "block";
        const double pitch = s["Pitch"], pin = s["Pin"], h = s["Height"], tail = s["Tail"];
        const double depth = block ? s["Depth"] : pitch * p.rows;
        const double wall = block ? h : socket ? s["Wall"] : s["Body"];
        const double x0 = -pitch / 2, y0 = block ? 0 : -pitch / 2;
        const double top = socket || block ? h : h + wall;
        const double base = p.angled ? depth : 0;
        if (pin >= pitch || (socket && (2 * wall >= pitch || wall >= h)) ||
            (block && (s["Entry"] >= std::min(h, pitch) || s["Screw"] >= std::min(depth, pitch)))) {
            return QObject::tr("Leave space around each pin and opening.");
        }
        add(box(x0, y0, base, pitch * p.count, depth, socket ? h : wall), "Housing");
        Tool pins, tails, sockets, entries, screws;
        for (int col = 0; col < p.count; ++col) {
            for (int row = 0; row < p.rows; ++row) {
                const double x = col * pitch, y = block ? depth / 2 : row * pitch;
                const auto id = key + "Pin" + std::to_string(1 + col * p.rows + row) + "/";
                const double bottom = p.angled ? depth - pitch * (row + .5) : -tail;
                const double end = base + (socket || block ? 0 : top);
                pins.add(box(x - pin / 2, y - pin / 2, bottom, pin, pin, end - bottom), id + "Post");
                if (p.angled) {
                    tails.add(box(x - pin / 2, y0 - tail, bottom, pin, y - pin / 2 - y0 + tail, pin), id + "Tail");
                }
                if (socket) {
                    const double a = pitch - 2 * wall;
                    sockets.add(box(x - a / 2, y - a / 2, base + wall, a, a, h), id + "Socket");
                }
                if (block) {
                    entries.add(BRepPrimAPI_MakeCylinder(gp_Ax2({x, -1, h * .4}, gp::DY()), s["Entry"] / 2,
                                                         depth * .7 + 1).Shape(), id + "Entry");
                    screws.add(round(s["Screw"], h * .25 + 1, h * .75, x, y), id + "Screw");
                }
            }
        }
        body = kernel::fuse(body, pins.named);
        if (p.angled && !body.isNull()) body = kernel::fuse(body, tails.named);
        if (body.isNull()) return QObject::tr("The pins could not be joined to the housing.");
        if (socket) body = kernel::cut(body, sockets.named);
        if (block) {
            body = kernel::cut(body, entries.named);
            if (!body.isNull()) body = kernel::cut(body, screws.named);
        }
        auto& c = connection;
        c.perRow = p.count;
        c.rows = p.rows;
        c.order = PinOrder::Zigzag;
        c.at.z = block ? h * .4 : base + top;
        c.corner.x = (p.count - 1) * pitch;
        c.corner.y = (p.rows - 1) * pitch;
        c.corner.z = c.at.z;
        if (block) {
            c.out.along = {0, -1, 0};
            c.up.along = {0, 0, 1};
        }
        return {};
    }

    QString terminal() {
        const auto& s = p.sizes;
        const double bore = s["Bore"], grip = s["Grip"], length = s["Length"];
        const double barrel = s["Barrel"], width = s["Width"], t = s["Thickness"], hole = s["Hole"];
        connection.out.along = {0, 0, -1};
        if (p.kind == "ferrule") {
            const double wall = s["Wall"], collar = s["Collar"];
            if (collar <= bore || wall >= grip) return QObject::tr("Make the collar wider than the sleeve bore.");
            add(round(collar + 2 * wall, grip), "Collar");
            add(round(bore + 2 * wall, length, grip), "Sleeve");
            cut(round(collar, grip - wall + 1, -1), "Mouth");
            cut(round(bore, grip + length + 2, -1), "Bore");
            return {};
        }
        if (grip >= length || bore >= barrel) return QObject::tr("Shorten the grip or reduce the bore.");
        add(round(barrel, grip), "Barrel");
        if (p.kind == "contact") {
            if (s["Pin"] >= barrel) return QObject::tr("Choose a pin narrower than the barrel.");
            add(round(s["Pin"], length - grip, grip), "Contact");
        } else {
            const double l = length - grip;
            if (hole && (hole >= width || width >= l)) return QObject::tr("Leave material around the stud hole.");
            add(box(-width / 2, -t / 2, grip, width, t, l - (p.kind == "ring" ? width / 2 : 0)), "Tongue");
            const gp_Ax2 axis({0, -t / 2 - 1, length - width / 2}, gp::DY());
            if (p.kind == "ring") {
                add(BRepPrimAPI_MakeCylinder(gp_Ax2({0, -t / 2, length - width / 2}, gp::DY()), width / 2, t).Shape(), "Eye");
            }
            if (hole) cut(BRepPrimAPI_MakeCylinder(axis, hole / 2, t + 2).Shape(), "Stud");
            if (p.kind == "fork") cut(box(-hole / 2, -t, length - width / 2, hole, 2 * t, width), "Slot");
        }
        cut(round(bore, grip * .85 + 1, -1), "Bore");
        return {};
    }

    QString clip() {
        const auto& s = p.sizes;
        auto& c = connection;
        c.kind = ConnectionKind::Clip;
        const double d = c.largest = s["Diameter"];
        const double wall = s["Wall"], w = s["Width"], h = s["Height"];
        const double r = d / 2 + wall;
        if (p.kind == "grommet") {
            const double panel = s["Panel"], mount = s["Mount"], flange = s["Flange"];
            if (panel >= h || mount <= d || flange <= mount) {
                return QObject::tr("Leave a lip on each side of the panel and material around the bore.");
            }
            add(round(mount, panel, -panel / 2), "Seat");
            add(round(flange, (h - panel) / 2, -h / 2), "Lower");
            add(round(flange, (h - panel) / 2, panel / 2), "Upper");
            cut(round(d, h + 2, -h / 2 - 1), "Bore");
            c.straight = h / 2;
            return {};
        }
        if (p.kind == "gland") {
            const double flats = s["Flats"], thread = s["Thread"], tail = s["Tail"];
            if (s["Minimum"] > d || d >= thread || thread >= flats) {
                return QObject::tr("Check the cable range. The thread must fit between the bore and flats.");
            }
            add(round(thread, tail, -tail), "Thread");
            add(hex(flats, 0, h * .25), "Shoulder");
            add(round(thread, h * .3, h * .25), "Neck");
            add(hex(flats, h * .55, h * .32), "Nut");
            add(round(thread, h * .13, h * .87), "Seal");
            cut(round(d, h + tail + 2, -tail - 1), "Bore");
            c.at.z = (h - tail) / 2;
            c.straight = (h + tail) / 2;
            return {};
        }
        c.straight = w / 2;
        add(round(2 * r, w, -w / 2), "Band");
        if (p.kind == "tie") {
            const double head = s["Head"];
            add(box(r - wall / 2, -head / 2, -head / 2, head, head, head), "Lock");
        } else if (p.kind == "pclip") {
            const double centres = s["Centres"], hole = s["Hole"];
            if (hole >= w || centres <= r + hole / 2) return QObject::tr("Leave room for the fixing hole.");
            add(box(0, -r, -w / 2, centres + w / 2, 2 * wall, w), "Foot");
            cut(BRepPrimAPI_MakeCylinder(gp_Ax2({centres, -r - 1, 0}, gp::DY()), hole / 2, 2 * wall + 2).Shape(), "Fixing");
        } else {
            const double pad = s["Pad"], base = s["Base"], depth = s["Depth"];
            if (depth < w || base < d) return QObject::tr("Make the adhesive base wider than the clip.");
            add(box(-base / 2, -r - pad, -depth / 2, base, pad + wall / 2, depth), "Base");
            cut(box(-d * .22, 0, -w, d * .44, 2 * r, 2 * w), "Opening");
        }
        cut(round(d, w + 2, -w / 2 - 1), "Bore");
        return {};
    }
};

} // namespace

void buildFitting(Feature& f, BuildState& state) {
    const auto fail = [&](const QString& why) {
        f.state = FeatureState::Error;
        f.message = why;
    };
    const auto* family = f.fitting ? fittingFamily(f.fitting->kind) : nullptr;
    if (!family) return fail(QObject::tr("Choose an electrical part from the list."));
    const auto& p = *f.fitting;
    const auto& s = p.sizes;
    if (s.keys() != family->choices.front().sizes.keys()) return fail(QObject::tr("Check the dimension names."));
    for (double value : s) {
        if (!(value >= .001 && value <= 10000)) return fail(QObject::tr("Give sizes between 0.001 and 10000."));
    }
    if (s["WireMin"] > s["WireMax"]) return fail(QObject::tr("The minimum wire size exceeds the maximum."));
    const bool strip = p.kind == "header" || p.kind == "socket";
    if ((!strip && (p.angled || p.rows != 1)) || (!s.contains("Pitch") && p.count != 1)) {
        return fail(QObject::tr("Only headers and sockets take several rows or angled pins."));
    }
    if (p.rows < 1 || p.count < 1 || static_cast<long long>(p.rows) * p.count > 500) {
        return fail(QObject::tr("Choose between 1 and 500 pins in all."));
    }
    Maker maker{p, namingKey(f.id) + "/Fitting/"};
    QString why = s.contains("Pitch") ? maker.strip() : s.contains("Diameter") ? maker.clip() : maker.terminal();
    if (!why.isEmpty()) return fail(why);
    auto& body = maker.body;
    if (body.isNull() || !kernel::isValid(body.shape)) return fail(QObject::tr("The sizes do not make a valid body."));
    TopExp_Explorer solids(body.shape, TopAbs_SOLID);
    if (!solids.More()) return fail(QObject::tr("The body has no solid."));
    const auto solid = solids.Current();
    solids.Next();
    if (solids.More()) return fail(QObject::tr("The pieces must join into one body."));
    body.shape = solid;
    maker.connection.straight = s.contains("Diameter") ? maker.connection.straight : 0;
    auto built = connectionOf(maker.connection, state, &why);
    if (!built) return fail(why);
    built->id = f.id;
    state.connections.push_back(std::move(*built));
    state.bodies.push_back({f.body, f.id, std::move(body)});
}

} // namespace bl::doc
