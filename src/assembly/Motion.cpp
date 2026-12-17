#include "assembly/Motion.h"

#include "assembly/AssemblyRebuild.h"
#include "assembly/Interference.h"
#include "assembly/MateGeometry.h"
#include "core/Expression.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <QObject>
#include <QSaveFile>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <numbers>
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
        if (mate.type == MateType::Concentric || mate.type == MateType::Hinge) {
            mate.drivenTurn = values[i];
        } else {
            mate.value = values[i];
        }
    }
    const auto solved = solve(next);
    for (const auto& mate : next.mates) {
        if (!holds(mate) && mate.state != MateState::Suppressed) {
            return QObject::tr("%1 could not follow the motor. %2").arg(mate.name, mate.message);
        }
    }
    return solved.solved ? QString() : QObject::tr("The mates could not reach this position.");
}

} // namespace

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
            return c && !c->fixed && !c->suppressed && !c->isCopy();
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
    }
    std::vector<double> previous;
    for (const auto& motor : study.motors) {
        auto& mate = *current.mate(motor.mate);
        if (mate.type == MateType::Concentric) {
            const auto at = [&](int i) {
                const auto* c = current.component(mate.refs[i].component);
                return c ? c->placement.trsf() : gp_Trsf();
            };
            mate.lock = Placement::of(at(0).Inverted() * at(1));
        }
        const bool measuredStart = mate.type == MateType::Hinge || mate.limited;
        previous.push_back(measuredStart ? measured(current, mate).value_or(mate.value)
                           : mate.type == MateType::Concentric ? 0 : mate.value);
    }

    QList<QUuid> solids(study.solids.begin(), study.solids.end());
    double stride = 5;
    if (solids.size() > 1) {
        for (const auto& id : solids) {
            for (const auto& body : model.component(id)->part->bodies) {
                if (body.shape.IsNull()) {
                    continue;
                }
                Bnd_Box box;
                BRepBndLib::AddOptimal(body.shape, box, false, false);
                if (!box.IsVoid()) {
                    const auto size = box.CornerMax().XYZ() - box.CornerMin().XYZ();
                    stride = std::min(stride, 0.5 * std::min({size.X(), size.Y(), size.Z()}));
                }
            }
        }
        stride = std::max(stride, 0.001);
        auto check = findInterferences(current, solids);
        if (check.failed || !check.found.empty()) {
            out->stopped = QObject::tr("Check the solid components. They already overlap or cannot be compared.");
            return out;
        }
    }
    double blocked = 0;
    const int count = 1 + int(std::ceil(study.seconds * study.fps));
    for (int frame = 0; frame < count; ++frame) {
        if (progress && !progress(frame, count)) {
            out->stopped = QObject::tr("Recording cancelled.");
            break;
        }
        const double t = std::min(study.seconds, double(frame) / study.fps);
        const auto stop = [&](const QString& message) {
            out->stopped = QObject::tr("Stopped at frame %1 (%2 s). %3").arg(frame).arg(t).arg(message);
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
                *v = std::clamp(*v, std::min(m.minimum, m.maximum), std::max(m.minimum, m.maximum));
            }
            const double step = solids.size() > 1 ? (linear ? stride : 2.0) : (linear ? 1e8 : 15.0);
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
        // Small turns keep gears on their current branch. If a trial
        // overlaps, bisect from the last accepted pose, never from inside.
        const auto move = [&](const std::vector<double>& goal, bool& hit) -> QString {
            const auto begin = previous;
            for (int step = 1; step <= steps && !hit; ++step) {
                double low = double(step - 1) / steps, high = double(step) / steps;
                for (int trial = 0; trial < 20; ++trial) {
                    const double fraction = trial ? (low + high) / 2 : high;
                    auto next = current;
                    std::vector<double> values;
                    for (size_t i = 0; i < begin.size(); ++i) {
                        values.push_back(std::lerp(begin[i], goal[i], fraction));
                    }
                    if (auto error = advance(next, study, values); !error.isEmpty()) {
                        return error;
                    }
                    if (solids.size() > 1) {
                        const auto check = findInterferences(next, solids);
                        if (check.failed) {
                            return QObject::tr("Could not check the solids for overlap.");
                        }
                        if (!check.found.empty()) {
                            hit = true;
                            high = fraction;
                            continue;
                        }
                    }
                    current = std::move(next);
                    previous = std::move(values);
                    low = fraction;
                    if (!hit) {
                        break;
                    }
                }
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
        for (const auto& c : current.components) {
            saved.poses.push_back(c.placement);
        }
    }
    return out;
}

bool restoreFrame(AssemblyModel& model, const Recording& recording, int frame) {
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
            values.push_back(angle);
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

bool exportMotionCsv(const Recording& recording, const QString& file, QString* error) {
    QSaveFile output(file);
    if (output.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream text(&output);
        text.setRealNumberPrecision(17);
        text << "time_s,contact";
        for (const auto& id : recording.components) {
            for (const auto* field : {"x_mm", "y_mm", "z_mm", "qx", "qy", "qz", "qw"}) {
                text << ',' << id.toString(QUuid::WithoutBraces) << '.' << field;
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
