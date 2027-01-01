#include "assembly/Motion.h"

#include "assembly/AssemblyRebuild.h"
#include "assembly/Context.h"
#include "assembly/Interference.h"
#include "assembly/Mass.h"
#include "assembly/MateGeometry.h"
#include "assembly/SubAssembly.h"
#include "core/Expression.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <NCollection_IndexedMap.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <QCryptographicHash>
#include <QDataStream>
#include <QObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <set>

namespace bl::assembly {
namespace {

constexpr double degree = std::numbers::pi / 180;

std::optional<double> target(const Motor& motor, bool linear, double time, QString& error) {
    if (!motor.expression.isEmpty()) {
        std::string why;
        const auto formula = expr::Expression::parse(motor.expression.toStdString(), &why);
        if (formula.valid()) {
            auto quantity = formula.evaluate([&](const std::string& name, std::string* message)
                    -> std::optional<expr::Quantity> {
                if (name == "t") {
                    return expr::Quantity{time};
                }
                if (message) {
                    *message = "Use t for time in seconds.";
                }
                return {};
            }, 1, &why);
            if (quantity) {
                if (linear) {
                    if (auto mm = expr::asLength(*quantity, 1, &why)) {
                        return mm;
                    }
                } else if (auto radians = expr::asAngle(*quantity, &why)) {
                    return *radians / degree;
                }
            }
        }
        error = QString::fromStdString(why);
        return {};
    }
    if (motor.keys.empty()) {
        return motor.start + time * motor.speed;
    }
    auto next = std::find_if(motor.keys.begin(), motor.keys.end(), [time](const auto& k) {
        return k.first >= time;
    });
    if (next == motor.keys.begin()) {
        return next->second;
    }
    if (next == motor.keys.end()) {
        return motor.keys.back().second;
    }
    const auto& prev = *std::prev(next);
    double fraction = (time - prev.first) / (next->first - prev.first);
    if (motor.smooth) {
        fraction = fraction * fraction * (3 - 2 * fraction);
    }
    return std::lerp(prev.second, next->second, fraction);
}

bool holds(const Mate& m) {
    return m.state == MateState::Ok || m.state == MateState::Redundant;
}

QString advance(AssemblyModel& next, const MotionStudy& study, const std::vector<double>& values) {
    for (size_t i = 0; i < values.size(); ++i) {
        auto& mate = *next.mate(study.motors[i].mate);
        mate.limited = false; // the targets have already been clipped to the limits
        if (mate.type != MateType::Distance) {
            mate.drivenTurn = values[i];
        } else {
            mate.value = values[i];
        }
    }
    const auto solved = solve(next);
    // Only contact needs the solids between recorded positions.
    if (solved.solved && study.solids.size() > 1) refreshMovingRoutes(next);
    for (const auto& mate : next.mates) {
        if (!holds(mate) && mate.state != MateState::Suppressed) {
            return QObject::tr("%1 could not follow the motor. %2").arg(mate.name, mate.message);
        }
    }
    return solved.solved ? QString() : QObject::tr("The mates could not reach this position.");
}

// The solid components of a study, and how far they may move between two looks at whether they
// overlap: less than their walls are thick, or one could pass through another unseen.
class Solids {
public:
    Solids(const AssemblyModel& model, const std::vector<QUuid>& ids) {
        std::map<const doc::PartModel*, std::pair<Bnd_Box, double>> known;
        for (const QUuid& id : ids) {
            const auto add = [&](const doc::PartModel& part, const QUuid& inner) {
                auto [it, fresh] = known.try_emplace(&part);
                if (fresh) {
                    for (const auto& body : part.bodies) {
                        if (!body.shape.IsNull()) {
                            BRepBndLib::AddOptimal(body.shape, it->second.first, false, false);
                        }
                    }
                    it->second.second = thinnest(part);
                }
                if (!it->second.first.IsVoid()) {
                    m_solids.push_back({id, inner, it->second.first, it->second.second});
                }
            };
            const Component& c = *model.component(id);
            if (!c.flexible || !c.assembly) {
                add(*c.part, {});
                continue;
            }
            for (const Component& inner : c.assembly->components) { // each goes its own way
                if (!inner.suppressed && inner.part) {
                    add(*inner.part, inner.id);
                }
            }
        }
    }

    // How much of the way they may go at most the step from `from` to `to` takes: over 1 is too far.
    double share(const AssemblyModel& from, const AssemblyModel& to) const {
        double most = 0.0;
        for (size_t i = 0; i < m_solids.size(); ++i) {
            const Component* c = to.component(m_solids[i].id);
            const Component* inner = c->assembly ? c->assembly->component(m_solids[i].inner) : nullptr;
            most = std::max({most, c->turned.Magnitude() / kMostTurn, (inner ? inner->turned.Magnitude() : 0.0) / kMostTurn});
        }
        for (size_t i = 0; i < m_solids.size(); ++i) {
            for (size_t j = i + 1; j < m_solids.size(); ++j) {
                const Solid &a = m_solids[i], &b = m_solids[j];
                if (a.id == b.id) {
                    continue; // of one sub-assembly: not compared
                }
                const gp_Trsf a0 = at(from, a), b0 = at(from, b), a1 = at(to, a), b1 = at(to, b);
                // As far as a corner of one goes, seen from the other.
                const double moves = std::min(farthest(a.box, a1.Inverted() * b1 * b0.Inverted() * a0),
                                              farthest(b.box, b1.Inverted() * a1 * a0.Inverted() * b0));
                const Bnd_Box first = a.box.Transformed(a0);
                Bnd_Box second = b.box.Transformed(b0);
                second.Enlarge(moves);
                if (!first.IsOut(second)) {
                    most = std::max(most, moves / std::max(0.75 * (a.thin + b.thin), kLeast));
                }
            }
        }
        return most;
    }

private:
    static constexpr double kMostTurn = 0.6; // radians: on from there corners go noticeably further than straight across
    static constexpr double kLeast = 0.1;    // mm
    struct Solid {
        QUuid id;
        QUuid inner; // of a flexible sub-assembly
        Bnd_Box box; // in its part's coordinates
        double thin;
    };
    static gp_Trsf at(const AssemblyModel& model, const Solid& s) {
        const Component* c = model.component(s.id);
        const Component* inner = c->assembly ? c->assembly->component(s.inner) : nullptr;
        return inner ? c->placement.trsf() * inner->placement.trsf() : c->placement.trsf();
    }
    static double farthest(const Bnd_Box& box, const gp_Trsf& move) {
        const gp_Pnt low = box.CornerMin(), high = box.CornerMax();
        double most = 0.0;
        for (int k = 0; k < 8; ++k) {
            const gp_Pnt p((k & 1) != 0 ? high.X() : low.X(), (k & 2) != 0 ? high.Y() : low.Y(), (k & 4) != 0 ? high.Z() : low.Z());
            most = std::max(most, p.Distance(p.Transformed(move)));
        }
        return most;
    }
    std::vector<Solid> m_solids;
};

// The mates and which components there are, for telling when they have changed: of each mate what its file keeps, so
// that it is the same once saved and opened again. `all`: with values the mate does not use, as earlier versions
// recorded it.
QByteArray makingOf(const AssemblyModel& model, bool all = false) {
    QByteArray text;
    QDataStream out(&text, QIODevice::WriteOnly);
    const auto side = [&out](const MateRef& r) {
        out << int(r.kind) << r.component << r.plane << QByteArray::fromStdString(r.face.name) << QByteArray::fromStdString(r.edge.name());
    };
    for (const Component& c : model.components) {
        out << c.id << c.fixed << c.suppressed << c.configuration;
        if (c.flexible) { // recordings from before there were any stay good
            out << QByteArray("flexible");
        }
    }
    for (const Mate& m : model.mates) {
        const bool valued = all || m.type == MateType::Distance || m.type == MateType::Angle || m.type == MateType::Gear ||
                            m.type == MateType::RackPinion || m.type == MateType::Screw;
        const bool limited = m.limited && (all || hasLimits(m.type));
        out << m.id << int(m.type) << int(m.alignment) << m.flip << (valued ? m.value : 0.0) << (all || m.type == MateType::Gear ? m.value2 : 0.0)
            << limited << (all || limited ? m.minimum : 0.0) << (all || limited ? m.maximum : 0.0) << m.suppressed;
        side(m.refs[0]);
        side(m.refs[1]);
    }
    return QCryptographicHash::hash(text, QCryptographicHash::Sha1);
}

std::vector<std::array<double, 4>> partsOf(const AssemblyModel& model) {
    std::map<const doc::PartModel*, std::array<double, 4>> known;
    std::vector<std::array<double, 4>> out;
    for (const Component& c : model.components) {
        const auto [it, fresh] = known.try_emplace(c.part.get());
        if (fresh && c.part) {
            const MassSummary m = massOf(c);
            it->second = {m.volume, m.centreOfVolume.X(), m.centreOfVolume.Y(), m.centreOfVolume.Z()};
        }
        out.push_back(it->second);
    }
    return out;
}

// Where the edges of each component's part run, as two numbers: the integral along all of them of a wave through space.
// Volume and centre can stay the same while a part changes: a block turned a quarter, holes moved round a circle.
std::array<double, 2> edgesOf(const doc::PartModel& part) {
    constexpr std::array<std::array<double, 4>, 2> waves{{{0.0713, 0.0531, 0.0917, 0.3}, {-0.0419, 0.0877, 0.0623, 1.9}}}; // per mm, radians
    constexpr std::array<double, 5> at{-0.9061798459386640, -0.5384693101056831, 0.0, 0.5384693101056831, 0.9061798459386640};
    constexpr std::array<double, 5> weight{0.2369268850561891, 0.4786286704993665, 0.5688888888888889, 0.4786286704993665, 0.2369268850561891};
    std::array<double, 2> sum{};
    for (const doc::Body& b : part.bodies) {
        if (!b.visible || b.shape.IsNull()) {
            continue;
        }
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
        TopExp::MapShapes(b.shape, TopAbs_EDGE, edges);
        for (int i = 1; i <= edges.Extent(); ++i) {
            const TopoDS_Edge& edge = TopoDS::Edge(edges(i));
            if (BRep_Tool::Degenerated(edge) || !BRep_Tool::IsGeometric(edge)) {
                continue;
            }
            const BRepAdaptor_Curve curve(edge);
            const double half = (curve.LastParameter() - curve.FirstParameter()) / 2, middle = (curve.LastParameter() + curve.FirstParameter()) / 2;
            for (size_t k = 0; k < at.size(); ++k) {
                gp_Pnt p;
                gp_Vec along;
                curve.D1(middle + half * at[k], p, along);
                for (size_t w = 0; w < waves.size(); ++w) {
                    sum[w] += weight[k] * half * along.Magnitude() * std::cos(waves[w][0] * p.X() + waves[w][1] * p.Y() + waves[w][2] * p.Z() + waves[w][3]);
                }
            }
        }
    }
    return sum;
}

std::vector<std::array<double, 2>> shapesOf(const AssemblyModel& model) {
    std::map<const doc::PartModel*, std::array<double, 2>> known;
    const auto of = [&known](const doc::PartModel* part) {
        const auto [it, fresh] = known.try_emplace(part);
        if (fresh && part) {
            try {
                it->second = edgesOf(*part);
            } catch (const Standard_Failure&) {
                it->second = {}; // a damaged curve: told by volume and centre alone
            }
        }
        return it->second;
    };
    std::vector<std::array<double, 2>> out;
    for (const Component& c : model.components) {
        if (!c.assembly) {
            out.push_back(of(c.part.get()));
            continue;
        }
        std::array<double, 2> sum{}; // of its parts, each where it is by itself: its mates may place them a hair apart
        double factor = 1.0;
        for (const Component& inner : c.assembly->components) {
            const auto one = inner.suppressed ? std::array<double, 2>{} : of(inner.part.get());
            sum = {sum[0] + factor * one[0], sum[1] + factor * one[1]};
            factor += 1.0;
        }
        out.push_back(sum);
    }
    return out;
}

} // namespace

bool outOfDate(const AssemblyModel& model, const Recording& recording) {
    if (recording.made.isEmpty()) {
        return false;
    }
    if ((recording.made != makingOf(model) && recording.made != makingOf(model, true)) || recording.stood.size() != model.components.size()) {
        return true;
    }
    for (size_t i = 0; i < model.components.size(); ++i) {
        const Placement &now = model.components[i].placement, &was = recording.stood[i];
        if (!now.position.IsEqual(was.position, 1e-4) || std::abs(now.rotation.Dot(was.rotation)) < 1.0 - 1e-10) {
            return true;
        }
    }
    const auto parts = partsOf(model);
    if (!recording.shapes.empty() && !std::ranges::equal(shapesOf(model), recording.shapes, [](const auto& a, const auto& b) {
            const auto near = [](double x, double y) { return std::abs(x - y) <= 1e-4 + 1e-7 * std::abs(y); };
            return near(a[0], b[0]) && near(a[1], b[1]);
        })) {
        return true;
    }
    return !std::ranges::equal(parts, recording.parts, [](const auto& a, const auto& b) {
        return std::abs(a[0] - b[0]) <= 1e-6 * std::max(1.0, std::abs(b[0])) && std::abs(a[1] - b[1]) < 1e-4 && std::abs(a[2] - b[2]) < 1e-4 &&
               std::abs(a[3] - b[3]) < 1e-4;
    });
}

const MotionStudy* studyOf(const AssemblyModel& model, const QUuid& id) {
    for (const auto& study : model.studies) {
        if (study.id == id) {
            return &study;
        }
    }
    return nullptr;
}

QString motorError(const AssemblyModel& model, const Motor& motor) {
    const auto* m = model.mate(motor.mate);
    if (!m || !holds(*m) || m->suppressed) {
        return QObject::tr("Choose an active mate that holds.");
    }
    if (m->type != MateType::Distance && m->type != MateType::Angle &&
        m->type != MateType::Hinge && m->type != MateType::Concentric) {
        return QObject::tr("Drive a distance, angle, hinge or concentric mate.");
    }
    if (std::none_of(m->refs.begin(), m->refs.end(), [&](const MateRef& side) {
            const auto* c = model.component(side.component);
            return c && (!c->fixed || c->flexible) && !c->suppressed && !c->isCopy();
        })) {
        return QObject::tr("The mate has no moving component. Free one side first.");
    }
    if (!std::isfinite(motor.start) || !std::isfinite(motor.speed) ||
        (!motor.expression.isEmpty() && !motor.keys.empty())) {
        return QObject::tr("Choose one motor law and enter finite values.");
    }
    double last = -1;
    for (const auto& [t, v] : motor.keys) {
        if (!std::isfinite(t) || t < 0 || t <= last || !std::isfinite(v)) {
            return QObject::tr("Give finite values with increasing times starting at or after zero.");
        }
        last = t;
    }
    QString error;
    if (!target(motor, m->type == MateType::Distance, 0, error)) {
        return QObject::tr("Check the motor expression. %1").arg(error);
    }
    return {};
}

bool studyNameTaken(const AssemblyModel& model, const QUuid& id, const QString& name) {
    return std::ranges::any_of(model.studies, [&](const MotionStudy& s) {
        return s.id != id && s.name.trimmed().compare(name.trimmed(), Qt::CaseInsensitive) == 0;
    });
}

QString studyError(const AssemblyModel& model, const MotionStudy& study) {
    if (study.name.trimmed().isEmpty() || !(study.seconds > 0) || study.fps < 1 ||
        study.fps > 1000 || study.seconds * study.fps > 100000) {
        return QObject::tr("Give the study a name, positive duration and 1–1000 fps, up to 100000 intervals.");
    }
    if (study.motors.empty()) {
        return QObject::tr("Add a motor before recording.");
    }
    std::set<QUuid> driven;
    for (const auto& motor : study.motors) {
        if (!driven.insert(motor.mate).second) {
            return QObject::tr("Only one motor can drive a mate.");
        }
        if (auto why = motorError(model, motor); !why.isEmpty()) {
            return why;
        }
    }
    for (const auto& id : study.solids) {
        auto* c = model.component(id);
        if (!c || !c->part || c->suppressed) {
            return QObject::tr("Choose loaded components for contact.");
        }
    }
    return {};
}

std::shared_ptr<const Recording> recordMotion(const AssemblyModel& model, const MotionStudy& study,
                                               const std::function<bool(int, int)>& progress) {
    auto out = std::make_shared<Recording>();
    out->stopped = studyError(model, study);
    if (!out->stopped.isEmpty()) {
        return out;
    }
    auto current = model;
    current.exploded = {};
    for (const auto& c : current.components) {
        out->components.push_back(c.id);
        out->stood.push_back(c.placement);
        for (const auto& [id, at] : c.inside) {
            out->inside.emplace_back(c.id, id);
        }
    }
    out->made = makingOf(model);
    out->parts = partsOf(model);
    out->shapes = shapesOf(model);
    std::vector<double> heldFrom(study.motors.size(), -1); // when a motor first asked for more than its mate's limits
    std::vector<double> previous;
    for (const auto& motor : study.motors) {
        auto& mate = *current.mate(motor.mate);
        if (mate.type == MateType::Concentric) {
            lockWhereTheyAre(current, mate);
        }
        const bool measuredStart = mate.type == MateType::Hinge || mate.limited;
        double stands = measuredStart ? measured(current, mate).value_or(mate.value)
                        : mate.type == MateType::Concentric ? 0 : mate.value;
        if (mate.type == MateType::Hinge) {
            // Measured to a whole turn: the turn nearest to where the motor starts.
            QString why;
            double first = target(motor, false, 0, why).value_or(stands);
            if (mate.limited) {
                first = std::clamp(first, std::min(mate.minimum, mate.maximum), std::max(mate.minimum, mate.maximum));
            }
            stands = first + std::remainder(stands - first, 360.0);
        }
        previous.push_back(stands);
    }

    QList<QUuid> solids(study.solids.begin(), study.solids.end());
    std::optional<Solids> walls;
    if (solids.size() > 1) {
        walls.emplace(current, study.solids);
        auto check = findInterferences(current, solids, {}, false, {.respectIgnored = false});
        if (check.failed || !check.found.empty()) {
            out->stopped = QObject::tr("Check the solid components. They already overlap or cannot be compared.");
            return out;
        }
    }
    const auto tellHeld = [&] {
        QStringList held;
        for (size_t i = 0; i < heldFrom.size(); ++i) {
            if (heldFrom[i] >= 0) {
                held << QObject::tr("The motor of %1 asks for more than its limits allow, first at %2 s: it is held there.")
                            .arg(model.mate(study.motors[i].mate)->name)
                            .arg(heldFrom[i]);
            }
        }
        out->notes = held.join(QLatin1Char('\n'));
    };
    double blocked = 0;
    std::vector<gp_XYZ> turned(current.components.size()); // since the start, turns counted
    const double intervals = study.seconds * study.fps;
    const int count = 1 + int(std::ceil(intervals * (1.0 - 1e-9))); // 1.1 s at 100 fps is 110 intervals
    for (int frame = 0; frame < count; ++frame) {
        if (progress && !progress(frame, count)) {
            out->stopped = QObject::tr("Recording cancelled.");
            break;
        }
        const double t = std::min(study.seconds, double(frame) / study.fps);
        const auto stop = [&](const QString& message) {
            out->stopped = QObject::tr("Stopped at frame %1 (%2 s). %3").arg(frame).arg(t).arg(message);
            tellHeld();
            return out;
        };
        std::vector<double> wanted;
        int steps = 1;
        for (const auto& motor : study.motors) {
            const auto& m = *model.mate(motor.mate);
            const bool linear = m.type == MateType::Distance;
            QString why;
            auto v = target(motor, linear, t, why);
            if (!v || !std::isfinite(*v) || std::abs(*v) > 1e8) {
                return stop(why.isEmpty() ? QObject::tr("Check the motor value.") : why);
            }
            if (m.limited) {
                const double asked = *v;
                *v = std::clamp(*v, std::min(m.minimum, m.maximum), std::max(m.minimum, m.maximum));
                if (std::abs(asked - *v) > 1e-9 && heldFrom[wanted.size()] < 0) {
                    heldFrom[wanted.size()] = t;
                }
            }
            const double step = linear ? 1e8 : 15.0;
            const double n = std::ceil(std::abs(*v - previous[wanted.size()]) / step);
            if (n > 10000) {
                return stop(QObject::tr("Reduce the motor speed or increase the frame rate."));
            }
            steps = std::max(steps, int(n));
            wanted.push_back(*v);
        }
        // A single drive pressing on the same stop needs no further intersections
        // until it reverses past the last reachable value.
        bool contact = blocked != 0 && (wanted.front() - previous.front()) * blocked > 0;
        if (!contact) {
            blocked = 0;
        }
        // Small turns keep the mates from losing their way. Solids go no further at a time than they
        // are thick; if a trial overlaps, bisect from the last accepted pose, never from inside.
        const auto move = [&](const std::vector<double>& goal, bool& hit) -> QString {
            const auto begin = previous;
            const auto attempt = [&](double fraction, AssemblyModel& next, std::vector<double>& values) {
                next = current;
                values.clear();
                for (size_t i = 0; i < begin.size(); ++i) {
                    values.push_back(fraction >= 1.0 ? goal[i] : std::lerp(begin[i], goal[i], fraction));
                }
                return advance(next, study, values);
            };
            const auto accept = [&](AssemblyModel& next, std::vector<double>& values) {
                for (size_t i = 0; i < turned.size(); ++i) {
                    const Component &was = current.components[i], &now = next.components[i];
                    gp_Vec turn = now.turned;
                    if (now.isCopy()) { // placed, not solved
                        double radians = 0;
                        (now.placement.rotation * was.placement.rotation.Inverted()).GetVectorAndAngle(turn, radians);
                        turn = turn * std::remainder(radians, 2 * std::numbers::pi);
                    }
                    turned[i] += turn.XYZ();
                }
                current = std::move(next);
                previous = std::move(values);
            };
            AssemblyModel next;
            std::vector<double> values;
            double done = 0, step = 1.0 / steps;
            int looks = 0;
            while (done < 1 && !hit) {
                const double to = done + step > 1 - 1e-9 ? 1 : done + step;
                if (auto error = attempt(to, next, values); !error.isEmpty()) {
                    return error;
                }
                if (walls) {
                    if (++looks > 20000) {
                        return QObject::tr("Reduce the motor speed or increase the frame rate.");
                    }
                    if (const double share = walls->share(current, next); share > 1 && to - done > 1e-9) {
                        step = (to - done) * std::clamp(0.9 / share, 0.02, 0.9);
                        continue;
                    } else {
                        step = std::min(1.0 / steps, (to - done) * std::clamp(0.9 / std::max(share, 1e-9), 1.0, 4.0));
                    }
                    double low = done, high = to;
                    for (int trial = 0; trial < 20; ++trial) {
                        const double fraction = trial > 0 ? (low + high) / 2 : high;
                        if (trial > 0) {
                            if (auto error = attempt(fraction, next, values); !error.isEmpty()) {
                                return error;
                            }
                        }
                        const auto check = findInterferences(next, solids, {}, false, {.respectIgnored = false});
                        if (check.failed) {
                            return QObject::tr("Could not check the solids for overlap.");
                        }
                        if (!check.found.empty()) {
                            hit = true;
                            high = fraction;
                            continue;
                        }
                        accept(next, values);
                        low = fraction;
                        if (!hit) {
                            break;
                        }
                    }
                } else {
                    accept(next, values);
                }
                done = to;
            }
            return {};
        };
        if (auto error = move(wanted, contact); !error.isEmpty()) {
            return stop(error);
        }
        if (contact && wanted.size() > 1) {
            // A stop on one slide need not hold an independent motor.
            for (size_t i = 0; i < wanted.size(); ++i) {
                auto goal = previous;
                goal[i] = wanted[i];
                bool hit = false;
                if (auto error = move(goal, hit); !error.isEmpty()) {
                    return stop(error);
                }
            }
        }
        if (contact && wanted.size() == 1) {
            blocked = wanted.front() - previous.front();
        }
        auto& saved = out->frames.emplace_back();
        saved.time = t;
        saved.contact = contact;
        saved.turned = turned;
        for (const auto& c : current.components) {
            saved.poses.push_back(c.placement);
        }
        for (const auto& [id, inner] : out->inside) {
            saved.inside.push_back(current.component(id)->inside.at(inner));
        }
    }
    tellHeld();
    return out;
}

bool restoreFrame(AssemblyModel& model, const Recording& recording, int frame) {
    if (!placeFrame(model, recording, frame)) return false;
    refreshMovingRoutes(model);
    return true;
}

bool placeFrame(AssemblyModel& model, const Recording& recording, int frame) {
    if (frame < 0 || frame >= int(recording.frames.size()) ||
        model.components.size() != recording.components.size()) {
        return false;
    }
    const auto& positions = recording.frames[frame].poses;
    if (positions.size() != recording.components.size() ||
        std::any_of(recording.components.begin(), recording.components.end(),
                    [&](const QUuid& id) { return !model.component(id); })) {
        return false;
    }
    for (size_t i = 0; i < positions.size(); ++i) {
        model.component(recording.components[i])->placement = positions[i];
    }
    const auto& inside = recording.frames[frame].inside;
    for (size_t i = 0; i < std::min(inside.size(), recording.inside.size()); ++i) {
        if (Component* c = model.component(recording.inside[i].first); c && c->flexible) {
            c->inside[recording.inside[i].second] = inside[i];
        }
    }
    for (Component& c : model.components) {
        if (c.flexible) {
            flex(c);
        }
    }
    model.exploded = {};
    explode(model);
    return true;
}

std::vector<double> motionValues(const Recording& recording, const MotionPlot& plot) {
    auto column = [&](const QUuid& id) {
        return size_t(std::find(recording.components.begin(), recording.components.end(), id) -
                      recording.components.begin());
    };
    const auto first = column(plot.component), other = column(plot.other);
    if (first == recording.components.size() || plot.axis < 0 || plot.axis > 2 ||
        (!plot.other.isNull() && other == recording.components.size())) {
        return {};
    }
    std::vector<double> values;
    gp_Quaternion last;
    double angle = 0;
    const auto position = [&](size_t i) {
        return plot.point.Transformed(recording.frames[i].poses[first].trsf());
    };
    for (size_t i = 0; i < recording.frames.size(); ++i) {
        const auto& frame = recording.frames[i];
        switch (plot.quantity) {
        case MotionQuantity::X:
        case MotionQuantity::Y:
        case MotionQuantity::Z: values.push_back(position(i).Coord(int(plot.quantity) + 1)); break;
        case MotionQuantity::Angle: {
            auto rotation = frame.poses[first].rotation;
            if (i) {
                const auto change = rotation * last.Inverted();
                gp_Vec axis;
                double radians;
                change.GetVectorAndAngle(axis, radians);
                angle += axis.Coord(plot.axis + 1) * std::remainder(radians, 2 * std::numbers::pi) / degree;
            }
            if (frame.turned.empty()) {
                values.push_back(angle);
            } else { // more than half a turn between two frames: which turn it is in
                const double all = (frame.turned[first] - recording.frames.front().turned[first]).Coord(plot.axis + 1) / degree;
                values.push_back(angle + 360.0 * std::round((all - angle) / 360.0));
            }
            last = rotation;
            break;
        }
        case MotionQuantity::Speed: {
            const size_t a = i ? i - 1 : i;
            const auto b = std::min(i + 1, recording.frames.size() - 1);
            const double dt = recording.frames[b].time - recording.frames[a].time;
            values.push_back(dt > 0 ? position(a).Distance(position(b)) / dt : 0);
            break;
        }
        case MotionQuantity::Distance: {
            const auto to = plot.other.isNull() ? plot.otherPoint
                                                : plot.otherPoint.Transformed(frame.poses[other].trsf());
            values.push_back(position(i).Distance(to));
            break;
        }
        }
    }
    return values;
}

bool exportMotionCsv(const AssemblyModel& model, const Recording& recording, const QString& file, QString* error) {
    QSaveFile output(file);
    if (output.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream text(&output);
        text.setRealNumberPrecision(17);
        text << "time_s,contact";
        std::set<QString> used;
        for (const auto& id : recording.components) {
            const Component* c = model.component(id);
            const QString own = c ? c->name : id.toString(QUuid::WithoutBraces); // deleted since
            QString name = own;
            for (int n = 2; !used.insert(name).second; ++n) {
                name = QStringLiteral("%1 (%2)").arg(own).arg(n);
            }
            if (name.contains(QRegularExpression(QStringLiteral("[,;\"\\r\\n]")))) {
                name = QLatin1Char('"') + name.replace(QLatin1Char('"'), QLatin1String("\"\"")) + QLatin1Char('"');
            }
            const bool quoted = name.startsWith(QLatin1Char('"'));
            const QString before = quoted ? name.chopped(1) : name, after = quoted ? QStringLiteral("\"") : QString();
            for (const auto* field : {"x_mm", "y_mm", "z_mm", "qx", "qy", "qz", "qw"}) {
                text << ',' << before << '.' << field << after;
            }
        }
        text << '\n';
        for (const auto& frame : recording.frames) {
            text << frame.time << ',' << int(frame.contact);
            for (const auto& p : frame.poses) {
                text << ',' << p.position.X() << ',' << p.position.Y() << ',' << p.position.Z()
                     << ',' << p.rotation.X() << ',' << p.rotation.Y() << ',' << p.rotation.Z() << ',' << p.rotation.W();
            }
            text << '\n';
        }
        text.flush();
        if (text.status() == QTextStream::Ok && output.commit()) {
            return true;
        }
    }
    if (error) {
        *error = output.errorString();
    }
    return false;
}

} // namespace bl::assembly
