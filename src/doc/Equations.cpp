#include "doc/Equations.h"
#include "doc/Configurations.h"
#include "doc/Connection.h"

#include "core/Expression.h"
#include "core/Units.h"
#include "sketch/Solver.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::doc {
namespace {

constexpr double kDegree = std::numbers::pi / 180.0;

QString tr(const char* text) { return QCoreApplication::translate("Equations", text); }
QString q(const std::string& s) { return QString::fromStdString(s); }

// A value of the model an equation can set, with where it lives.
struct Slot {
    enum class Range { Positive, NonNegative, Any };
    QString name;
    ModelValue::Kind kind = ModelValue::Kind::Length;
    Range range = Range::Positive;
    double* d = nullptr;  // the stored value ...
    int* i = nullptr;     // ... or count
    bool degrees = false; // *d is in degrees (feature angles); sketch angles are radians
    SketchFeature* sketch = nullptr;
    sketch::Id constraint = 0; // a dimension of the sketch ...
    sketch::Id pattern = 0;    // ... or a size of one of its patterns

    // In mm, radians or a count.
    double get() const { return i ? *i : degrees ? *d * kDegree : *d; }
    void set(double v) {
        if (i) {
            *i = static_cast<int>(std::lround(v));
        } else {
            *d = degrees ? v / kDegree : v;
        }
    }
};

std::vector<Slot> slotsOf(PartModel& m) {
    using Kind = ModelValue::Kind;
    std::vector<Slot> out;
    for (Feature& f : m.features) {
        const QString owner = m.featureName(f);
        auto add = [&](const char* part, Kind kind, double* d, Slot::Range range = Slot::Range::Positive) {
            Slot s;
            s.name = owner + QLatin1Char('.') + QLatin1String(part);
            s.kind = kind;
            s.range = range;
            s.d = d;
            s.degrees = kind == Kind::Angle;
            out.push_back(s);
        };
        auto count = [&](const char* part, int* i) {
            Slot s;
            s.name = owner + QLatin1Char('.') + QLatin1String(part);
            s.kind = Kind::Count;
            s.i = i;
            out.push_back(s);
        };
        switch (f.type) {
        case FeatureType::Sketch:
            if (SketchFeature* sk = m.sketch(f.id)) {
                for (sketch::Constraint& c : sk->sketch.constraints()) {
                    if (!sketch::isDimension(c.type) || !c.driving || c.with) {
                        continue;
                    }
                    Slot s;
                    s.name = owner + QStringLiteral(".D%1").arg(c.number);
                    s.kind = c.type == sketch::ConstraintType::Angle ? Kind::Angle : Kind::Length;
                    s.d = &c.value;
                    s.sketch = sk;
                    s.constraint = c.id;
                    out.push_back(s);
                }
                for (sketch::Pattern& p : sk->sketch.patterns()) {
                    const bool linear = p.kind == sketch::PatternKind::Linear;
                    const auto of = [&](const char* part, Kind kind, double* d, int* i) {
                        Slot s;
                        s.name = owner + QLatin1Char('.') + q(sk->sketch.name(p.id)) + QLatin1Char('.') + QLatin1String(part);
                        s.kind = kind;
                        s.range = d && (*d < 0.0 || kind == Kind::Angle) ? Slot::Range::Any : Slot::Range::Positive;
                        s.d = d;
                        s.i = i;
                        s.sketch = sk;
                        s.pattern = p.id;
                        out.push_back(s);
                    };
                    of("Count", Kind::Count, nullptr, &p.count);
                    if (!linear) {
                        of("Angle", Kind::Angle, &p.sweep, nullptr);
                        continue;
                    }
                    of("Spacing", Kind::Length, &p.spacing, nullptr);
                    if (!p.along) {
                        of("Angle", Kind::Angle, &p.angle, nullptr);
                    }
                    of("Count2", Kind::Count, nullptr, &p.count2);
                    of("Spacing2", Kind::Length, &p.spacing2, nullptr);
                    if (!p.along2) {
                        of("Angle2", Kind::Angle, &p.angle2, nullptr);
                    }
                }
            }
            break;
        case FeatureType::Rib:
            add("Thickness", Kind::Length, &f.rib.thickness);
            add("Draft", Kind::Angle, &f.rib.draft, Slot::Range::Any);
            break;
        case FeatureType::Dome: add("Height", Kind::Length, &f.dome.height, Slot::Range::Any); break;
        case FeatureType::Joint:
            count("Fingers", &f.joint.fingers);
            add("Clearance", Kind::Length, &f.joint.clearance, Slot::Range::NonNegative);
            break;
        case FeatureType::Dogbone: add("ToolDiameter", Kind::Length, &f.dogbone.toolDiameter); break;
        case FeatureType::Emboss:
            add(f.emboss.engrave ? "Depth" : "Height", Kind::Length, &f.emboss.height);
            break;
        case FeatureType::Thread: {
            ThreadParams& p = f.thread;
            if (p.size.isEmpty()) {
                add("Diameter", Kind::Length, &p.major);
                add("Pitch", Kind::Length, &p.pitch);
            }
            if (!p.fullLength) {
                add("Length", Kind::Length, &p.length);
            }
            add("Offset", Kind::Length, &p.offset, Slot::Range::NonNegative);
            add("Clearance", Kind::Length, &p.clearance, Slot::Range::NonNegative);
            break;
        }
        case FeatureType::Curve: {
            CurveParams& p = f.curve;
            if (p.kind == CurveKind::Spiral) {
                add("Pitch", Kind::Length, &p.pitch, Slot::Range::Any);
                add("Turns", Kind::Number, &p.turns);
                add("StartAngle", Kind::Angle, &p.startAngle, Slot::Range::Any);
            } else if (p.kind == CurveKind::Helix) {
                if (p.by != HelixBy::HeightAndTurns) {
                    add("Pitch", Kind::Length, &p.pitch);
                }
                if (p.by != HelixBy::HeightAndPitch) {
                    add("Turns", Kind::Number, &p.turns);
                }
                if (p.by != HelixBy::PitchAndTurns) {
                    add("Height", Kind::Length, &p.height);
                }
                add("Taper", Kind::Angle, &p.taper, Slot::Range::Any);
                add("StartAngle", Kind::Angle, &p.startAngle, Slot::Range::Any);
            }
            break;
        }
        case FeatureType::SheetMetal: {
            auto& p = f.sheet;
            if (p.kind == SheetKind::Flat || p.kind == SheetKind::Fold || p.kind == SheetKind::Unfold) {
                break;
            }
            if (p.kind == SheetKind::Base || p.kind == SheetKind::Convert) {
                add("Thickness", Kind::Length, &p.rules.thickness);
                add("Radius", Kind::Length, &p.rules.radius);
                add("KFactor", Kind::Number, &p.rules.kFactor, Slot::Range::NonNegative);
                add("ReliefWidth", Kind::Length, &p.rules.reliefWidth);
                add("ReliefDepth", Kind::Length, &p.rules.reliefDepth);
                if (p.kind == SheetKind::Base) {
                    add("Depth", Kind::Length, &p.depth);
                } else {
                    add("Gap", Kind::Length, &p.gap, Slot::Range::NonNegative);
                }
            } else if (p.kind != SheetKind::Tab && p.kind != SheetKind::Corner) {
                add("Radius", Kind::Length, &p.radius, Slot::Range::NonNegative);
            }
            if (p.kind == SheetKind::Edge || p.kind == SheetKind::Hem) {
                add("Length", Kind::Length, &p.length);
                add("Start", Kind::Length, &p.start, Slot::Range::NonNegative);
                add("End", Kind::Length, &p.end, Slot::Range::NonNegative);
            }
            if (p.kind == SheetKind::Jog) {
                add("Height", Kind::Length, &p.height);
            }
            if (p.kind == SheetKind::Edge || p.kind == SheetKind::Jog || p.kind == SheetKind::Bend ||
                (p.kind == SheetKind::Hem && p.hem == kernel::HemType::Rolled)) {
                add("Angle", Kind::Angle, &p.angle);
            }
            if (p.kind == SheetKind::Edge || p.kind == SheetKind::Mitre || p.kind == SheetKind::Corner ||
                p.kind == SheetKind::Hem) {
                add("Gap", Kind::Length, &p.gap, Slot::Range::NonNegative);
            }
            break;
        }
        case FeatureType::Weld: {
            auto& p = f.weld;
            if (p.kind == WeldKind::Member) {
                add("Angle", Kind::Angle, &p.angle, Slot::Range::Any);
                add("X", Kind::Length, &p.x, Slot::Range::Any);
                add("Y", Kind::Length, &p.y, Slot::Range::Any);
                auto& s = p.section;
                if (s.shape != "sketch") {
                    add("Width", Kind::Length, &s.width);
                    if (s.shape != "round" && s.shape != "pipe") {
                        add("Height", Kind::Length, &s.height);
                    }
                    if (s.wall > 0) {
                        add("Wall", Kind::Length, &s.wall);
                    }
                    if (s.flange > 0) {
                        add("Flange", Kind::Length, &s.flange);
                    }
                }
            }
            if (p.kind == WeldKind::Member || p.kind == WeldKind::Trim) {
                add("Gap", Kind::Length, &p.gap, Slot::Range::NonNegative);
            } else {
                add("Thickness", Kind::Length, &p.thickness);
                add("Chamfer", Kind::Length, &p.chamfer, Slot::Range::NonNegative);
                if (p.kind == WeldKind::Cap) {
                    add("Inset", Kind::Length, &p.inset, Slot::Range::NonNegative);
                } else {
                    add("Size", Kind::Length, &p.size);
                    add("Position", Kind::Length, &p.position, Slot::Range::Any);
                }
            }
            break;
        }
        case FeatureType::Plastic: {
            auto& p = f.plastic;
            if (p.kind == PlasticKind::Lip || p.kind == PlasticKind::Hook) {
                add("Width", Kind::Length, &p.width);
            }
            if (p.kind == PlasticKind::Lip || p.kind == PlasticKind::Groove) {
                add("Clearance", Kind::Length, &p.clearance, Slot::Range::NonNegative);
            }
            if (p.kind == PlasticKind::Lip || (p.kind == PlasticKind::Boss && !f.boardFit)) {
                add("Height", Kind::Length, &p.height);
            }
            if (p.kind == PlasticKind::Hook || p.kind == PlasticKind::Boss) {
                add("Direction", Kind::Angle, &p.direction, Slot::Range::Any);
                for (size_t i = 0; i < p.positions.size(); ++i) {
                    const auto suffix = i == 0 ? std::string() : std::to_string(i + 1);
                    add(("X" + suffix).c_str(), Kind::Length, &p.positions[i][0], Slot::Range::Any);
                    add(("Y" + suffix).c_str(), Kind::Length, &p.positions[i][1], Slot::Range::Any);
                }
            }
            if (p.kind == PlasticKind::Hook) {
                add("Length", Kind::Length, &p.length);
                add("RootThickness", Kind::Length, &p.root);
                add("TipThickness", Kind::Length, &p.tip);
                add("CatchDepth", Kind::Length, &p.catchDepth);
                add("CatchAngle", Kind::Angle, &p.catchAngle);
            } else if (p.kind == PlasticKind::Boss) {
                add("Diameter", Kind::Length, &p.diameter);
                add("Draft", Kind::Angle, &p.draft, Slot::Range::NonNegative);
                add("Fillet", Kind::Length, &p.fillet, Slot::Range::NonNegative);
                add("PinHeight", Kind::Length, &p.pinHeight);
                count("Ribs", &p.ribs);
                out.back().range = Slot::Range::NonNegative;
                add("RibThickness", Kind::Length, &p.ribThickness);
                add("RibHeight", Kind::Length, &p.ribHeight);
                add("RibLength", Kind::Length, &p.ribLength);
            }
            break;
        }
        case FeatureType::Primitive: {
            PrimitiveParams& p = f.primitive;
            if (p.kind != PrimitiveKind::Pipe || !p.followPath) {
                add("X", Kind::Length, &p.x, Slot::Range::Any);
                add("Y", Kind::Length, &p.y, Slot::Range::Any);
                add("Angle", Kind::Angle, &p.angle, Slot::Range::Any);
            }
            for (const auto& dim : kernel::primitiveDimensions(p.kind)) {
                add(dim.name, dim.value == &PrimitiveParams::turns ? Kind::Number : Kind::Length,
                    &(p.*dim.value), dim.allowZero ? Slot::Range::NonNegative : Slot::Range::Positive);
            }
            break;
        }
        case FeatureType::Extrude:
            if (f.extrude.thin.enabled) {
                add("Thickness", Kind::Length, &f.extrude.thin.thickness);
            }
            add("Depth", Kind::Length, &f.extrude.depth);
            add("Depth2", Kind::Length, &f.extrude.depth2);
            add("Draft", Kind::Angle, &f.extrude.draft, Slot::Range::Any);
            break;
        case FeatureType::Revolve:
            if (f.revolve.thin.enabled) {
                add("Thickness", Kind::Length, &f.revolve.thin.thickness);
            }
            add("Angle", Kind::Angle, &f.revolve.angle);
            add("Angle2", Kind::Angle, &f.revolve.angle2);
            break;
        case FeatureType::Fillet:
            add("Radius", Kind::Length, &f.fillet.radius);
            if (f.fillet.variable) {
                add("EndRadius", Kind::Length, &f.fillet.endRadius);
            }
            if (f.fillet.setback) {
                add("Setback", Kind::Length, &f.fillet.setbackDistance);
            }
            break;
        case FeatureType::Chamfer:
            add("Distance", Kind::Length, &f.chamfer.distance);
            add("Distance2", Kind::Length, &f.chamfer.distance2);
            add("Angle", Kind::Angle, &f.chamfer.angle);
            break;
        case FeatureType::FaceEdit: {
            auto& p = f.faceEdit;
            if (p.kind == FaceEditKind::Push || p.kind == FaceEditKind::Offset) {
                add("Distance", Kind::Length, &p.distance, Slot::Range::Any);
            } else if (p.kind == FaceEditKind::Move) {
                add("DX", Kind::Length, &p.dx, Slot::Range::Any);
                add("DY", Kind::Length, &p.dy, Slot::Range::Any);
                add("DZ", Kind::Length, &p.dz, Slot::Range::Any);
                add("Angle", Kind::Angle, &p.angle, Slot::Range::Any);
            }
            break;
        }
        case FeatureType::Shell: add("Thickness", Kind::Length, &f.shell.thickness); break;
        case FeatureType::Draft: add("Angle", Kind::Angle, &f.draft.angle); break;
        case FeatureType::Plane:
            if (f.plane.kind == PlaneKind::Offset) {
                add("Distance", Kind::Length, &f.plane.distance, Slot::Range::NonNegative);
            } else if (f.plane.kind == PlaneKind::Angle) {
                add("Angle", Kind::Angle, &f.plane.angle, Slot::Range::Any);
            }
            break;
        case FeatureType::Pattern:
            if (f.pattern.type == PatternType::Curve || f.pattern.type == PatternType::Fill) {
                if (f.pattern.type == PatternType::Curve || f.pattern.limitFill) {
                    count("Count", &f.pattern.count);
                }
                if (f.pattern.type == PatternType::Fill || !f.pattern.equal) {
                    add("Spacing", Kind::Length, &f.pattern.spacing);
                }
                if (f.pattern.type == PatternType::Fill) {
                    add("Margin", Kind::Length, &f.pattern.margin, Slot::Range::NonNegative);
                    add("Angle", Kind::Angle, &f.pattern.angle, Slot::Range::Any);
                }
            } else if (f.pattern.type == PatternType::Linear) {
                add("Spacing", Kind::Length, &f.pattern.spacing);
                count("Count", &f.pattern.count);
                add("Spacing2", Kind::Length, &f.pattern.spacing2);
                count("Count2", &f.pattern.count2);
            } else {
                add("Angle", Kind::Angle, &f.pattern.angle);
                count("Count", &f.pattern.count);
            }
            break;
        case FeatureType::Hole:
            add("Diameter", Kind::Length, &f.hole.diameter);
            add("Depth", Kind::Length, &f.hole.depth);
            add("TipAngle", Kind::Angle, &f.hole.tipAngle, Slot::Range::NonNegative);
            add("CounterboreDiameter", Kind::Length, &f.hole.counterboreDiameter);
            add("CounterboreDepth", Kind::Length, &f.hole.counterboreDepth);
            add("CountersinkDiameter", Kind::Length, &f.hole.countersinkDiameter);
            add("CountersinkAngle", Kind::Angle, &f.hole.countersinkAngle);
            if (f.hole.type == HoleType::Tapped) {
                add("ThreadDepth", Kind::Length, &f.hole.threadDepth);
            }
            break;
        case FeatureType::Point:
            if (f.point.kind == PointKind::Coordinates) {
                add("X", Kind::Length, &f.point.x, Slot::Range::Any);
                add("Y", Kind::Length, &f.point.y, Slot::Range::Any);
                add("Z", Kind::Length, &f.point.z, Slot::Range::Any);
            }
            break;
        case FeatureType::Scale:
            if (f.scale.uniform) {
                add("Factor", Kind::Number, &f.scale.x);
            } else {
                add("FactorX", Kind::Number, &f.scale.x);
                add("FactorY", Kind::Number, &f.scale.y);
                add("FactorZ", Kind::Number, &f.scale.z);
            }
            break;
        case FeatureType::Move:
            add("DX", Kind::Length, &f.move.dx, Slot::Range::Any);
            add("DY", Kind::Length, &f.move.dy, Slot::Range::Any);
            add("DZ", Kind::Length, &f.move.dz, Slot::Range::Any);
            add("Angle", Kind::Angle, &f.move.angle, Slot::Range::Any);
            break;
        case FeatureType::Combine:
        case FeatureType::Axis:
        case FeatureType::Openings:
        case FeatureType::Route:
        case FeatureType::Board:
        case FeatureType::Import:
        case FeatureType::Mirror: break;
        case FeatureType::Fitting:
            if (f.fitting) {
                auto& p = *f.fitting;
                if (p.kind == "header" || p.kind == "socket") count("Rows", &p.rows);
                if (p.sizes.contains("Pitch")) count("Count", &p.count);
                for (auto it = p.sizes.begin(); it != p.sizes.end(); ++it) {
                    const bool area = it.key().startsWith("Wire");
                    add(it.key().toLatin1().constData(), area ? Kind::Number : Kind::Length, &it.value());
                }
            }
            break;
        case FeatureType::Surface:
            if (f.surface.kind == SurfaceKind::Extruded) {
                if (f.surface.faces.empty()) {
                    add("Depth", Kind::Length, &f.surface.length);
                }
                add("Depth2", Kind::Length, &f.surface.back, Slot::Range::NonNegative);
            } else if (f.surface.kind == SurfaceKind::Revolved) {
                add("Angle", Kind::Angle, &f.surface.angle);
            } else if (f.surface.kind == SurfaceKind::Offset) {
                add("Distance", Kind::Length, &f.surface.length, Slot::Range::Any);
            } else if (f.surface.kind == SurfaceKind::Knit) {
                add("Tolerance", Kind::Length, &f.surface.tolerance);
            } else if (f.surface.kind == SurfaceKind::Thicken) {
                add("Thickness", Kind::Length, &f.surface.length);
            } else if (f.surface.kind == SurfaceKind::Extend) {
                add("Distance", Kind::Length, &f.surface.length);
            } else if (f.surface.kind == SurfaceKind::Ruled) {
                add("Length", Kind::Length, &f.surface.length);
            }
            break;
        case FeatureType::Connection: {
            ConnectionParams& p = f.connection;
            const auto place = [&](const char* x, const char* y, const char* z, PointParams& at) {
                if (at.kind == PointKind::Coordinates) {
                    add(x, Kind::Length, &at.x, Slot::Range::Any);
                    add(y, Kind::Length, &at.y, Slot::Range::Any);
                    add(z, Kind::Length, &at.z, Slot::Range::Any);
                }
            };
            place("X", "Y", "Z", p.at);
            add("Straight", Kind::Length, &p.straight, Slot::Range::NonNegative);
            if (p.kind == ConnectionKind::Clip) {
                add("LargestBundle", Kind::Length, &p.largest, Slot::Range::NonNegative);
                break;
            }
            count("PinsPerRow", &p.perRow);
            count("Rows", &p.rows);
            count("FirstNumber", &p.firstNumber);
            out.back().range = Slot::Range::NonNegative;
            if (pinCount(p) > 1) {
                place("LastX", "LastY", "LastZ", p.corner);
            }
            break;
        }
        case FeatureType::Sweep:
        case FeatureType::Loft:
        case FeatureType::Csys:
        case FeatureType::Unknown: break;
        }
    }
    return out;
}

expr::Quantity quantityOf(ModelValue::Kind kind, double v) {
    switch (kind) {
    case ModelValue::Kind::Length: return {v, 1, 0};
    case ModelValue::Kind::Angle: return {v, 0, 1};
    case ModelValue::Kind::Number:
    case ModelValue::Kind::Count: return {v, 0, 0};
    }
    return {v, 0, 0};
}

QString plainNumber(double v) {
    QString s = QString::number(v, 'f', 6);
    while (s.contains(QLatin1Char('.')) && (s.endsWith(QLatin1Char('0')) || s.endsWith(QLatin1Char('.')))) {
        s.chop(1);
    }
    return s == QLatin1String("-0") ? QStringLiteral("0") : s;
}

QString formatQuantity(const expr::Quantity& v, const Units& u) {
    if (v.angle == 0) {
        switch (v.length) {
        case 0: return plainNumber(v.value);
        case 1: return q(units::formatLength(v.value, u));
        case 2: return q(units::formatArea(v.value, u));
        case 3: return q(units::formatVolume(v.value, u));
        default: break;
        }
    } else if (v.length == 0 && v.angle == 1) {
        return q(units::formatAngle(v.value, u));
    }
    return QStringLiteral("%1 (%2)").arg(plainNumber(v.value), q(expr::describe(v)));
}

} // namespace

std::vector<ModelValue> modelValues(const PartModel& model) {
    std::vector<ModelValue> out;
    for (const Slot& s : slotsOf(const_cast<PartModel&>(model))) { // only reads
        out.push_back({s.name, s.kind, s.get()});
    }
    return out;
}

void restoreDimensions(PartModel& m, const QMap<QString, double>& values) {
    std::vector<SketchFeature*> changed;
    for (auto& slot : slotsOf(m)) {
        if (values.contains(slot.name)) {
            slot.set(values.value(slot.name));
            if (slot.sketch && std::find(changed.begin(), changed.end(), slot.sketch) == changed.end()) {
                changed.push_back(slot.sketch);
            }
        }
    }
    for (auto* sk : changed) {
        sk->status = sketch::solve(sk->sketch).status;
    }
}

void applyEquations(PartModel& m) {
    for (Equation& e : m.equations) {
        e.valueText.clear();
        e.error.clear();
    }
    if (m.equations.empty()) {
        return;
    }
    const double unit = units::lengthFactor(m.units.system);
    std::vector<Slot> places = slotsOf(m);
    QHash<QString, int> slotOf;
    for (int i = 0; i < static_cast<int>(places.size()); ++i) {
        slotOf.insert(places[static_cast<size_t>(i)].name, i);
    }

    const size_t n = m.equations.size();
    struct Item {
        expr::Expression expression;
        int slot = -1;
        std::optional<expr::Quantity> result;
        int state = 0; // 0 to do, 1 working it out, 2 done
    };
    std::vector<Item> items(n);
    QHash<QString, size_t> byTarget;
    for (size_t i = 0; i < n; ++i) {
        Equation& eq = m.equations[i];
        const QString target = eq.target.trimmed();
        if (target.isEmpty()) {
            eq.error = tr("Name the variable or value this equation sets.");
            continue;
        }
        if (slotOf.contains(target)) {
            items[i].slot = slotOf.value(target);
        } else if (target.contains(QLatin1Char('.'))) {
            eq.error = tr("There is no %1 to set.").arg(target);
            continue;
        } else if (target == QStringLiteral("material")) {
            eq.error = tr("material is the part's material in the configurations: give the variable another name.");
            continue;
        } else if (!expr::isVariableName(target.toStdString())) {
            eq.error = tr("%1 cannot be a variable name: start with a letter and use letters, digits and _.").arg(target);
            continue;
        }
        if (byTarget.contains(target)) {
            eq.error = tr("%1 is already set by an equation above.").arg(target);
            items[i].slot = -1;
            continue;
        }
        byTarget.insert(target, i);
        std::string why;
        items[i].expression = expr::Expression::parse(eq.expression.toStdString(), &why);
        if (!items[i].expression.valid()) {
            eq.error = q(why);
        }
    }

    // Changed sketch dimensions: (slot, old value), to put back if the sketch cannot take them.
    std::vector<std::pair<int, double>> changed;

    // Works out equation i once those it uses are worked out.
    auto finish = [&](size_t i) {
        Item& item = items[i];
        Equation& eq = m.equations[i];
        if (eq.error.isEmpty()) {
            auto lookup = [&](const std::string& name, std::string* why) -> std::optional<expr::Quantity> {
                const QString key = q(name);
                if (const auto it = byTarget.constFind(key); it != byTarget.cend()) {
                    const Item& other = items[it.value()];
                    if (!other.result) {
                        *why = tr("%1 has an error.").arg(key).toStdString();
                        return std::nullopt;
                    }
                    return other.result;
                }
                if (const auto it = slotOf.constFind(key); it != slotOf.cend()) {
                    const Slot& s = places[static_cast<size_t>(it.value())];
                    return quantityOf(s.kind, s.get());
                }
                *why = tr("There is no %1.").arg(key).toStdString();
                return std::nullopt;
            };
            std::string why;
            std::optional<expr::Quantity> v = item.expression.evaluate(lookup, unit, &why);
            if (!v) {
                eq.error = q(why);
            } else if (item.slot < 0) {
                item.result = v;
                eq.valueText = formatQuantity(*v, m.units);
            } else {
                Slot& s = places[static_cast<size_t>(item.slot)];
                std::optional<double> value = s.kind == ModelValue::Kind::Length ? expr::asLength(*v, unit, &why)
                                              : s.kind == ModelValue::Kind::Angle ? expr::asAngle(*v, &why)
                                                                                  : expr::asNumber(*v, &why);
                if (!value) {
                    eq.error = q(why);
                } else if (s.kind == ModelValue::Kind::Count &&
                           (std::abs(*value - std::round(*value)) > 1e-6 ||
                            std::round(*value) < (s.range == Slot::Range::NonNegative ? 0.0 : 1.0))) {
                    eq.error = s.range == Slot::Range::NonNegative
                                   ? tr("%1 needs a whole number, at least 0.").arg(s.name)
                                   : tr("%1 needs a whole number, at least 1.").arg(s.name);
                } else if (s.range == Slot::Range::Positive && !(*value > 1e-9)) {
                    eq.error = tr("%1 needs to be above zero.").arg(s.name);
                } else if (s.range == Slot::Range::NonNegative && *value < 0.0) {
                    eq.error = tr("%1 cannot be negative.").arg(s.name);
                } else {
                    const double old = s.get();
                    if (std::abs(old - *value) > 1e-12 * std::max(1.0, std::abs(*value))) {
                        if (s.i && *value > sketch::kMaxPatternPlaces && s.pattern) { // before it is made an int
                            eq.error = tr("A pattern of a sketch has 1 to %1 places.").arg(sketch::kMaxPatternPlaces);
                            return;
                        }
                        s.set(*value);
                        if (s.pattern && !sketch::countsFit(*s.sketch->sketch.pattern(s.pattern))) {
                            s.set(old);
                            eq.error = tr("A pattern of a sketch has 1 to %1 places.").arg(sketch::kMaxPatternPlaces);
                            return;
                        }
                        if (s.pattern && s.sketch->sketch.pattern(s.pattern)->kind == sketch::PatternKind::Circular && !s.i &&
                            (*value == 0.0 || std::abs(*value) > 2.0 * std::numbers::pi + 1e-9)) {
                            s.set(old);
                            eq.error = tr("%1 is up to 360 degrees either way, and not 0.").arg(s.name);
                            return;
                        }
                        if (s.sketch) {
                            changed.emplace_back(item.slot, old);
                        }
                    }
                    item.result = quantityOf(s.kind, s.get());
                    eq.valueText = s.kind == ModelValue::Kind::Length  ? q(units::formatLength(*value, m.units))
                                   : s.kind == ModelValue::Kind::Angle ? q(units::formatAngle(*value, m.units))
                                   : s.kind == ModelValue::Kind::Number ? QString::number(*value)
                                                                        : QString::number(std::lround(*value));
                }
            }
        }
    };

    // Depth first through the references, with a stack of its own rather than recursion: a chain
    // of equations is as long as the file makes it. Each frame is an equation being worked out and
    // the next of its references to look at.
    struct Frame {
        size_t item;
        size_t ref = 0;
        bool explore = false;
    };
    std::vector<Frame> frames;
    auto enter = [&](size_t i) {
        items[i].state = 1;
        frames.push_back({i, 0, m.equations[i].error.isEmpty()});
    };
    for (size_t first = 0; first < n; ++first) {
        if (items[first].state != 0) {
            continue;
        }
        enter(first);
        while (!frames.empty()) {
            Frame& f = frames.back();
            const size_t i = f.item;
            const std::vector<std::string>& refs = items[i].expression.references();
            bool deeper = false;
            while (f.explore && f.ref < refs.size()) {
                const auto it = byTarget.constFind(q(refs[f.ref++]));
                if (it == byTarget.cend()) {
                    continue;
                }
                const size_t j = it.value();
                if (items[j].state == 1) { // a loop: every equation on it fails
                    QStringList names;
                    const auto from = std::find_if(frames.begin(), frames.end(), [j](const Frame& g) { return g.item == j; });
                    for (auto g = from; g != frames.end(); ++g) {
                        names << m.equations[g->item].target.trimmed();
                    }
                    names << m.equations[j].target.trimmed();
                    const QString loop = tr("These equations depend on each other: %1.").arg(names.join(QStringLiteral(" → ")));
                    for (auto g = from; g != frames.end(); ++g) {
                        m.equations[g->item].error = loop;
                    }
                } else if (items[j].state == 0) {
                    enter(j); // may move f: look no further at it
                    deeper = true;
                    break;
                }
            }
            if (deeper) {
                continue;
            }
            finish(i);
            items[i].state = 2;
            frames.pop_back();
        }
    }

    // Re-solve the sketches whose dimensions changed; one that cannot take the new values keeps
    // its old ones.
    std::vector<SketchFeature*> sketches;
    for (const auto& [slot, old] : changed) {
        SketchFeature* sk = places[static_cast<size_t>(slot)].sketch;
        if (std::find(sketches.begin(), sketches.end(), sk) == sketches.end()) {
            sketches.push_back(sk);
        }
    }
    for (SketchFeature* sk : sketches) {
        const sketch::SolveResult r = sketch::solve(sk->sketch);
        if (r.converged) {
            sk->status = r.status;
            continue;
        }
        for (const auto& [slot, old] : changed) {
            Slot& s = places[static_cast<size_t>(slot)];
            if (s.sketch != sk) {
                continue;
            }
            s.set(old);
            for (size_t i = 0; i < n; ++i) {
                if (items[i].slot == slot) {
                    m.equations[i].error = tr("%1 cannot be solved with this value.").arg(sk->name);
                    m.equations[i].valueText.clear();
                }
            }
        }
    }
}

bool setModelValue(PartModel& model, const QString& name, const QString& expression, QString* error) {
    const auto* active = configuration(model, model.activeConfiguration);
    if (active && active->cells.contains(name) && !name.contains(QLatin1Char(':')) && name != "material") {
        PartModel trial = model;
        for (auto& row : trial.configurations) {
            if (row.name == model.activeConfiguration) {
                row.cells[name] = expression;
            }
        }
        applyConfiguration(trial);
        if (!trial.configurationError.isEmpty()) {
            *error = trial.configurationError;
            return false;
        }
        model = std::move(trial);
        return true;
    }
    if (!name.contains(QLatin1Char('.'))) { // a variable: its equation is its value
        const auto own = std::find_if(model.equations.begin(), model.equations.end(),
                                      [&](const Equation& e) { return e.target.trimmed() == name; });
        if (own != model.equations.end()) {
            const std::vector<Equation> before = model.equations;
            own->expression = expression;
            applyEquations(model);
            for (size_t i = 0; i < before.size(); ++i) {
                if (!model.equations[i].error.isEmpty() && before[i].error.isEmpty()) {
                    *error = model.equations[i].target.trimmed() == name
                                 ? model.equations[i].error
                                 : QStringLiteral("%1: %2").arg(model.equations[i].target.trimmed(), model.equations[i].error);
                    return false;
                }
            }
            return true;
        }
    }
    if (equationSetting(model, name)) {
        *error = tr("An equation sets %1.").arg(name);
        return false;
    }
    if (!name.contains(QLatin1Char('.'))) {
        *error = tr("There is no %1 to set.").arg(name);
        return false;
    }
    // An equation for as long as it takes.
    model.equations.push_back({name, expression, {}, {}});
    applyEquations(model);
    *error = model.equations.back().error;
    model.equations.pop_back();
    return error->isEmpty();
}

QStringList equationProblems(const PartModel& model) {
    QStringList all;
    for (const Equation& e : model.equations) {
        if (!e.error.isEmpty()) {
            all << tr("Equation of %1: %2").arg(e.target.trimmed(), e.error);
        }
    }
    if (!model.configurationError.isEmpty()) {
        all << tr("Configuration %1: %2").arg(model.activeConfiguration, model.configurationError);
    }
    return all;
}

QStringList partProblems(const PartModel& model) {
    QStringList all;
    for (const Feature& f : model.features) {
        if (f.state == FeatureState::Error) {
            all << model.featureName(f) + QStringLiteral(": ") + f.message;
        }
    }
    return all + equationProblems(model);
}

const Equation* equationSetting(const PartModel& model, const QString& name) {
    for (const Equation& eq : model.equations) {
        if (eq.error.isEmpty() && eq.target.trimmed() == name) {
            return &eq;
        }
    }
    return nullptr;
}

QString dimensionValueName(const PartModel& model, const QUuid& sketch, int constraint) {
    // slotsOf only takes the values' addresses; nothing is written through them here.
    for (const Slot& s : slotsOf(const_cast<PartModel&>(model))) {
        if (s.sketch && s.sketch->id == sketch && s.constraint == constraint) {
            return s.name;
        }
    }
    return {};
}

std::vector<const Equation*> equationsSetting(const PartModel& model, const QUuid& feature) {
    std::vector<const Equation*> out;
    const Feature* f = model.feature(feature);
    if (!f) {
        return out;
    }
    const QString prefix = model.featureName(*f) + QLatin1Char('.');
    for (const Equation& eq : model.equations) {
        if (eq.error.isEmpty() && eq.target.trimmed().startsWith(prefix)) {
            out.push_back(&eq);
        }
    }
    return out;
}

void renameInEquations(PartModel& model, const QString& oldName, const QString& newName) {
    if (oldName == newName || oldName.isEmpty()) {
        return;
    }
    const std::string from = oldName.toStdString();
    renameConfigurationTargets(model, oldName, newName, expr::Named::Feature);
    const std::string to = newName.toStdString();
    for (Equation& eq : model.equations) {
        const QString target = eq.target.trimmed();
        if (target.startsWith(oldName + QLatin1Char('.'))) {
            eq.target = newName + target.mid(oldName.size());
        }
        eq.expression = q(expr::renameReferences(eq.expression.toStdString(), from, to, expr::Named::Feature));
    }
}

QString renameVariable(PartModel& model, const QString& oldName, const QString& newName) {
    const QString to = newName.trimmed();
    const auto known = [&model](const QString& name) {
        return std::ranges::find_if(model.equations, [&name](const Equation& e) { return e.target.trimmed() == name; });
    };
    const auto it = known(oldName);
    if (it == model.equations.end() || oldName.contains(QLatin1Char('.'))) {
        return tr("There is no variable %1.").arg(oldName);
    }
    if (to == oldName) {
        return {};
    }
    if (known(to) != model.equations.end() || featureNameTaken(model, to)) {
        return tr("There is a %1 already.").arg(to);
    }
    // Worked out by itself, it says whether the name can stand in an expression.
    PartModel trial;
    trial.units = model.units;
    trial.equations = {{to, QStringLiteral("1"), {}, {}}};
    applyEquations(trial);
    if (to.isEmpty() || !trial.equations.front().error.isEmpty()) {
        return to.isEmpty() ? tr("A variable needs a name.") : trial.equations.front().error;
    }
    it->target = to;
    // Only the variable: a feature may have the same name, and its values start with it (Stock, Stock.Height).
    renameConfigurationTargets(model, oldName, to, expr::Named::Variable);
    for (Equation& eq : model.equations) {
        eq.expression = q(expr::renameReferences(eq.expression.toStdString(), oldName.toStdString(), to.toStdString(), expr::Named::Variable));
    }
    return {};
}

void dropLostEquations(PartModel& model, const PartModel& before) {
    if (model.equations.empty() && model.configurations.empty()) {
        return;
    }
    QSet<QString> now, lost;
    for (const ModelValue& v : modelValues(model)) {
        now.insert(v.name);
    }
    QSet<QString> features; // one still there may get the value back: an extrusion set to go through all
    for (const Feature& f : model.features) {
        if (f.type != FeatureType::Sketch) {
            features.insert(model.featureName(f));
        }
    }
    for (const ModelValue& v : modelValues(before)) {
        if (!now.contains(v.name) && !features.contains(v.name.section(QLatin1Char('.'), 0, -2))) {
            lost.insert(v.name);
        }
    }
    if (lost.isEmpty()) {
        return;
    }
    std::erase_if(model.equations, [&lost](const Equation& e) { return lost.contains(e.target.trimmed()); });
    for (Configuration& row : model.configurations) {
        row.cells.removeIf([&lost](const auto& cell) { return lost.contains(cell.key()); });
    }
}

bool featureNameTaken(const PartModel& model, const QString& name, const QUuid& except) {
    return std::any_of(model.features.begin(), model.features.end(),
                       [&](const Feature& f) { return f.id != except && model.featureName(f) == name; });
}

void keepFeatureNamesApart(PartModel& model, const PartModel& before) {
    QHash<QUuid, QString> known;
    for (const Feature& f : before.features) {
        known.insert(f.id, before.featureName(f));
    }
    QHash<QString, int> uses;
    for (const Feature& f : model.features) {
        ++uses[model.featureName(f)];
    }
    for (Feature& f : model.features) {
        const QString name = model.featureName(f);
        if (name.isEmpty() || uses.value(name) < 2 || known.value(f.id) == name) {
            continue; // files made by earlier versions may have such names: they stay
        }
        QString stem = name;
        while (stem.size() > 1 && stem.back().isDigit()) {
            stem.chop(1);
        }
        int number = std::max(name.mid(stem.size()).toInt(), 1);
        QString free;
        do {
            free = stem + QString::number(++number);
        } while (uses.contains(free));
        --uses[name];
        ++uses[free];
        if (SketchFeature* sketch = model.sketch(f.id)) {
            sketch->name = free;
        } else {
            f.name = free;
        }
    }
}

} // namespace bl::doc
