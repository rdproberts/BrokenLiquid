#include "drawing/DrawingRebuild.h"
#include "drawing/HarnessArrange.h"
#include "drawing/HarnessView.h"
#include "drawing/WholeParts.h"

#include "assembly/AssemblyRebuild.h"
#include "assembly/Mass.h"
#include "assembly/SubAssembly.h"
#include "drawing/Annotations.h"
#include "kernel/ShapeInfo.h"

#include <OSD_Parallel.hxx>

#include <QDir>
#include <QFileInfo>
#include <QObject>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>

namespace bl::drawing {
namespace {

bool samePlane(const std::optional<gp_Pln>& a, const std::optional<gp_Pln>& b) {
    if (a.has_value() != b.has_value()) {
        return false;
    }
    return !a || (a->Axis().Direction().Dot(b->Axis().Direction()) > 1.0 - 1e-12 && a->Distance(b->Location()) < 1e-9);
}

double massOf(const View& view) {
    if (view.assembly) {
        return assembly::massOf(*view.assembly).mass;
    }
    double mass = 0.0;
    if (view.part && view.part->material.isSet()) {
        for (const kernel::NamedShape& b : visibleBodies(*view.part)) {
            mass += kernel::massProperties(b.shape, view.part->material.density).mass;
        }
    }
    return mass;
}

// Whether a detail view's circle has a line of its parent in it.
bool showsLines(const View& v) {
    return std::ranges::any_of(v.projection->lines, [&v](const ViewLine& l) {
        return !(l.hidden() && !v.hiddenLines) && !(l.kind == LineKind::Tangent && !v.tangentLines) &&
               !clippedToCircle(l.curve, v.center, v.radius).empty();
    });
}

// Whether all of the view a section view cuts is on one side of the cutting line.
bool cutsBeside(const View& v, const View* parent) {
    if (!parent || !parent->projection || parent->projection->box.isEmpty()) {
        return false;
    }
    const Box2& box = parent->projection->box;
    const P2 along = sketch::normalized(v.to - v.from);
    double least = 1e300, most = -1e300;
    for (const P2 corner : {P2{box.x0, box.y0}, P2{box.x1, box.y0}, P2{box.x0, box.y1}, P2{box.x1, box.y1}}) {
        const double side = sketch::cross(along, corner - v.from);
        least = std::min(least, side);
        most = std::max(most, side);
    }
    return least > -1e-6 || most < 1e-6;
}

// The direction, alignment, scale and model of every view, parents first.
void placeViews(DrawingModel& model, Sheet& sheet) {
    for (View& v : sheet.views) {
        const View* parent = v.hasSource() ? nullptr : sheet.view(v.parent);
        if (v.hasSource()) {
            v.axes = axesOf(v.orientation);
            if (v.flatPattern && v.part && v.part->flat) {
                const auto& frame = v.part->flat->axes;
                v.axes = {frame.Direction(), frame.XDirection()};
            }
            for (int i = 0; i < v.turns; ++i) { // the model turns left when the sheet's X turns right in it
                v.axes.right = v.axes.up().Reversed();
            }
            v.drawnScale = v.scale.value_or(sheet.scale);
            continue;
        }
        if (!parent) {
            v.state = ViewState::Failed;
            v.message = QObject::tr("The view it was made from is gone.");
            continue;
        }
        v.part = parent->part;
        v.assembly = parent->assembly;
        v.explodeLines = parent->explodeLines;
        v.file = parent->file;
        v.configuration = parent->configuration;
        v.fileId = parent->fileId;
        v.state = parent->state;
        v.message = parent->message;
        v.drawnScale = v.scale.value_or(v.kind == ViewKind::Detail ? 2.0 * parent->drawnScale : parent->drawnScale);
        const bool sameScale = std::abs(v.drawnScale - parent->drawnScale) < 1e-12;
        Side side = v.side;
        if (v.kind == ViewKind::Detail) {
            v.axes = parent->axes;
            continue;
        }
        if (v.kind == ViewKind::Projected) {
            v.axes = projectedAxes(parent->axes, v.side, model.firstAngle);
        } else {
            v.axes = sectionAxes(parent->axes, v.from, v.to);
            const P2 d = v.to - v.from;
            if (std::min(std::abs(d.x), std::abs(d.y)) > 1e-6 * sketch::length(d)) {
                continue; // cut at an angle: nothing to line up with
            }
            side = sectionSide(v.from, v.to, model.firstAngle);
        }
        if (v.aligned && sameScale) {
            if (side == Side::Left || side == Side::Right) {
                v.at.y = parent->at.y;
            } else {
                v.at.x = parent->at.x;
            }
        }
    }
}

} // namespace

ViewAxes projectedAxes(const ViewAxes& parent, Side side, bool firstAngle) {
    // Third angle shows the side the view is placed on; first angle the one across.
    const double sign = firstAngle ? -1.0 : 1.0;
    const gp_Dir up = parent.up();
    switch (side) {
    case Side::Right: return {gp_Dir(parent.right.XYZ() * sign), gp_Dir(parent.normal.XYZ() * -sign)};
    case Side::Left: return {gp_Dir(parent.right.XYZ() * -sign), gp_Dir(parent.normal.XYZ() * sign)};
    case Side::Above: return {gp_Dir(up.XYZ() * sign), parent.right};
    case Side::Below: return {gp_Dir(up.XYZ() * -sign), parent.right};
    }
    return parent;
}

gp_Pln sectionPlane(const ViewAxes& parent, P2 from, P2 to) {
    const P2 left = sketch::perpendicular(sketch::normalized(to - from));
    const gp_Dir normal(parent.right.XYZ() * left.x + parent.up().XYZ() * left.y);
    return gp_Pln(gp_Ax3(parent.lift(from), normal, parent.normal));
}

ViewAxes sectionAxes(const ViewAxes& parent, P2 from, P2 to) {
    const P2 d = sketch::normalized(to - from);
    const gp_Dir normal = sectionPlane(parent, from, to).Axis().Direction();
    if (std::abs(d.x) >= std::abs(d.y)) { // cut across: seen from above or below, X stays X
        const double sign = d.x >= 0.0 ? 1.0 : -1.0;
        return {normal, gp_Dir((parent.right.XYZ() * d.x + parent.up().XYZ() * d.y) * sign)};
    }
    const double sign = d.y >= 0.0 ? 1.0 : -1.0; // cut up and down: up stays up
    const gp_Dir up((parent.right.XYZ() * d.x + parent.up().XYZ() * d.y) * sign);
    return {normal, up.Crossed(normal)};
}

Side sectionSide(P2 from, P2 to, bool firstAngle) {
    const P2 d = to - from;
    // The side taken away is the one the view looks from.
    if (std::abs(d.x) >= std::abs(d.y)) {
        const bool above = d.x >= 0.0;
        return above != firstAngle ? Side::Above : Side::Below;
    }
    const bool right = d.y < 0.0;
    return right != firstAngle ? Side::Right : Side::Left;
}

void refresh(DrawingModel& model) {
    struct Task {
        View* view;
        View::Made key;
        std::vector<kernel::NamedShape> bodies;
        std::shared_ptr<const Projection> kept; // from the file
        std::shared_ptr<const StoredProjection> from;
        Projection result;
        bool again = false; // the lines from the file will do
    };
    std::vector<Task> tasks;
    for (Sheet& sheet : model.sheets) {
        placeViews(model, sheet);
        for (View& v : sheet.views) {
            if (v.kind == ViewKind::Detail || !v.part) {
                continue;
            }
            if (v.kind == ViewKind::Harness) {
                const auto before = v.picture;
                rebuildHarness(v, model, sheet);
                if (before && v.picture && v.picture != before) {
                    turnDimensions(sheet, v.id, *before, *v.picture);
                }
                continue;
            }
            if (v.flatPattern && !v.part->flat) {
                v.projection.reset();
                v.state = ViewState::Failed;
                v.message = QObject::tr("Add a flat pattern to the part and save it first.");
                continue;
            }
            View::Made key{v.part, v.axes, std::nullopt, v.hiddenLines, v.flatPattern, v.kind != ViewKind::Section || !v.assembly || v.cutAll};
            if (v.kind == ViewKind::Section) {
                const View* parent = sheet.view(v.parent);
                if (!parent || sketch::length(v.to - v.from) < 1e-6) {
                    continue;
                }
                key.section = sectionPlane(parent->axes, v.from, v.to);
            }
            if (v.projection && v.made.part == key.part && v.made.axes.sameAs(key.axes) && v.made.hidden == key.hidden &&
                v.made.flatPattern == key.flatPattern && v.made.cutAll == key.cutAll && samePlane(v.made.section, key.section)) {
                continue;
            }
            tasks.push_back({&v, std::move(key), visibleBodies(*v.part), v.kept ? v.projection : nullptr, v.kept, {}});
        }
    }
    if (!tasks.empty()) {
        const auto started = std::chrono::steady_clock::now();
        std::atomic<bool> stopped = false;
        OSD_Parallel::For(0, static_cast<int>(tasks.size()), [&tasks, &stopped](int i) {
            Task& t = tasks[i];
            ProjectionOptions options;
            options.hidden = t.key.hidden;
            options.section = t.key.section;
            if (!t.key.cutAll && t.view->assembly) {
                options.whole = leftWhole(*t.view->assembly, t.bodies, *t.key.section);
            }
            options.stopped = &stopped;
            if (t.kept && t.from && !t.key.flatPattern && projectionKey(t.bodies, t.key.axes, options) == t.from->key) {
                if (std::optional<Projection> known = restored(t.bodies, options, *t.kept, *t.from)) {
                    t.result = std::move(*known);
                    t.again = true;
                    return;
                }
            }
            t.result = t.key.flatPattern ? flatProjection(t.key.part->flat->blank, t.key.axes)
                                         : project(t.bodies, t.key.axes, options);
        });
        for (Task& t : tasks) {
            t.view->projection = std::make_shared<Projection>(std::move(t.result));
            t.view->made = std::move(t.key);
            t.view->kept.reset();
        }
        spdlog::info("drawing: projected {} view(s), took {} from the file, in {} ms",
                     std::ranges::count(tasks, false, &Task::again), std::ranges::count(tasks, true, &Task::again),
                     std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
    }
    for (Sheet& sheet : model.sheets) {
        for (View& v : sheet.views) {
            if (v.kind == ViewKind::Detail) {
                const View* parent = sheet.view(v.parent);
                v.projection = parent ? parent->projection : nullptr;
            }
            if (v.part && v.projection && v.state != ViewState::Missing) {
                if (!v.projection->error.empty()) {
                    v.state = v.projection->lines.empty() ? ViewState::Failed : ViewState::Warning;
                    v.message = QObject::tr("The view could not be projected completely: %1")
                                    .arg(QString::fromStdString(v.projection->error));
                } else if (v.projection->lines.empty()) {
                    v.state = ViewState::Warning;
                    v.message = v.kind == ViewKind::Section ? QObject::tr("The cutting line leaves nothing to show.")
                                                            : QObject::tr("The model has no visible bodies.");
                } else if (v.kind == ViewKind::Detail && !showsLines(v)) {
                    v.state = ViewState::Warning;
                    v.message = QObject::tr("There is nothing in the circle: move it onto a line of the view, or make it larger.");
                } else if (v.kind == ViewKind::Section && v.projection->cuts.empty() && cutsBeside(v, sheet.view(v.parent))) {
                    v.state = ViewState::Warning;
                    v.message = QObject::tr("The cutting line runs beside the model: nothing is cut.");
                } else if (!v.hasSource() && v.state != ViewState::Failed) {
                    v.state = ViewState::Ok;
                    v.message.clear();
                }
            }
        }
        resolveAnnotations(model, sheet);
    }
}

bool showExploded(View& v, const std::shared_ptr<const doc::PartModel>& assembled) {
    const assembly::ExplodedView* exploded = v.assembly ? v.assembly->explodedView(v.exploded) : nullptr;
    if (!exploded) {
        v.part = assembled;
        v.explodeLines.clear();
        v.explodedFrom.reset();
        return v.exploded.isNull();
    }
    if (v.explodedFrom == assembled && v.explodedMade == v.exploded && v.part && v.part != assembled) {
        return true; // made already
    }
    assembly::AssemblyModel apart = *v.assembly;
    apart.exploded = v.exploded;
    assembly::explode(apart);
    v.part = std::make_shared<const doc::PartModel>(assembly::asPart(apart, true));
    v.explodeLines.clear();
    for (const assembly::ExplodeLine& l : apart.explodeLines) {
        v.explodeLines.emplace_back(l.from, l.to);
    }
    v.explodedFrom = assembled;
    v.explodedMade = v.exploded;
    return true;
}

void rebuild(DrawingModel& model, assembly::PartCache& cache, const QString& folder) {
    std::optional<std::map<QUuid, QStringList>> byId; // searched once, when a file is missing
    for (Sheet& sheet : model.sheets) {
        const SheetFormat format = formatOf(model, sheet);
        bool wantsMass = false;
        for (const FormatText& t : format.texts) {
            wantsMass = wantsMass || t.text.contains(QLatin1String("{Mass}"));
        }
        for (View& v : sheet.views) {
            v.state = ViewState::Ok;
            v.message.clear();
            if (!v.hasSource()) {
                continue;
            }
            if (!QFileInfo::exists(v.file) && !v.fileId.isNull() && !folder.isEmpty()) {
                if (!byId) {
                    byId = assembly::partFilesIn(folder);
                }
                if (const QString now = assembly::movedFile(*byId, v.fileId, v.file, v.message); !now.isEmpty()) {
                    spdlog::info("drawing: {} moved to {}", v.file.toStdString(), now.toStdString());
                    v.file = now;
                    v.state = v.message.isEmpty() ? ViewState::Ok : ViewState::Warning;
                }
            }
            if (!QFileInfo::exists(v.file)) {
                v.part.reset();
                v.assembly.reset();
                v.state = ViewState::Missing;
                v.message = QObject::tr("%1 is not there any more.").arg(QDir::toNativeSeparators(v.file));
                continue;
            }
            const assembly::PartCache::Entry& entry = cache.get(v.file, v.configuration);
            if (!entry.part) {
                v.part.reset();
                v.assembly.reset();
                v.state = ViewState::Failed;
                v.message = entry.error;
                continue;
            }
            if (v.message.isEmpty() && !v.instead.isEmpty()) {
                v.state = ViewState::Warning;
                v.message = v.instead;
            }
            const bool changed = (v.exploded.isNull() ? v.part : v.explodedFrom) != entry.part;
            v.assembly = entry.assembly;
            if (!showExploded(v, entry.part)) {
                v.state = ViewState::Warning;
                v.message = QObject::tr("The exploded view it shows is gone: it shows the assembly as assembled.");
            }
            if (!entry.part->fileId.isNull()) {
                v.fileId = entry.part->fileId;
            }
            if (wantsMass && (changed || v.mass == 0.0)) {
                v.mass = massOf(v);
            }
            for (const doc::Feature& f : entry.part->features) {
                if (f.state == doc::FeatureState::Error) {
                    v.state = ViewState::Warning;
                    v.message = QObject::tr("%1 has features that did not build.").arg(QFileInfo(v.file).fileName());
                    break;
                }
            }
        }
    }
    refresh(model);
}

bool usesFile(const DrawingModel& model, const QString& path) {
    const QString wanted = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const auto same = [&wanted](const QString& file) {
        return QDir::cleanPath(QFileInfo(file).absoluteFilePath()).compare(wanted, Qt::CaseInsensitive) == 0;
    };
    const auto inAssembly = [&same](const auto& self, const assembly::AssemblyModel& a) -> bool {
        for (const assembly::Component& c : a.components) {
            if (same(c.file) || (c.assembly && self(self, *c.assembly))) {
                return true;
            }
        }
        return false;
    };
    for (const Sheet& s : model.sheets) {
        for (const View& v : s.views) {
            if (same(v.file) || (v.assembly && inAssembly(inAssembly, *v.assembly))) {
                return true;
            }
        }
    }
    return false;
}

std::vector<kernel::NamedShape> visibleBodies(const doc::PartModel& part, bool withFitted) {
    std::vector<kernel::NamedShape> out;
    for (const doc::Body& b : part.bodies) {
        if (b.visible && !b.shape.IsNull() && (withFitted || !part.isFitted(b))) {
            out.push_back(b.named.isNull() ? kernel::NamedShape{b.shape, {}} : b.named);
        }
    }
    return out;
}

} // namespace bl::drawing
