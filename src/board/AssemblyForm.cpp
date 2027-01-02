#include "board/AssemblyForm.h"

#include "assembly/AssemblyDocument.h"
#include "board/SolidBoard.h"
#include "core/Units.h"
#include "doc/EdgeProjection.h"
#include "doc/Rebuild.h"
#include "sketch/Geometry.h"

#include <algorithm>
#include <cmath>

namespace bl::board {
namespace {

std::shared_ptr<doc::PartModel> sketchesFrom(const Design& original, const doc::PartModel& resolved) {
    const auto& before = *original.form.sketches;
    auto form = std::make_shared<doc::PartModel>(before);
    form->fileId = original.fileId;
    form->sketches = resolved.sketches;
    form->external = resolved.external;
    // A frozen edge stays on its line. Its neighbours go on to meet it.
    if (auto* outline = form->sketch(original.form.outline)) {
        if (const auto* was = before.sketch(original.form.outline)) {
            doc::closeCorners(outline->sketch, was->sketch);
        }
    }
    doc::rebuild(*form, original.form.sketches.get());
    return form;
}

bool isLinked(const Design& design) { return design.form.sketches && !design.form.sketches->external.empty(); }

doc::DocumentBase* editor(doc::DocumentBase* d) {
    if (auto* board = qobject_cast<BoardDocument*>(d))
        return &assemblyForm(*board);
    return d;
}

} // namespace

struct BoardInUse::Made {
    SolidBoard solid;
    Outside outside;
};

namespace {

// The feature order is the same one a part would have. Only the sketches are inputs in the board file.
// The assembly's working copy also has the plate after them, so a housing feature can follow one of its
// faces.
std::shared_ptr<doc::PartModel> linked(const std::shared_ptr<BoardInUse::Made>& made, const Design& design) {
    made->solid.follow(design);
    auto part = std::make_shared<doc::PartModel>(*made->solid.part());
    const auto& form = *design.form.sketches;
    part->features.insert(part->features.begin(), form.features.begin(), form.features.end());
    part->sketches = form.sketches;
    part->external = form.external;
    // Nothing is moved when the outline gets smaller, so the assembly has to say what is left outside.
    if (auto* outline = part->feature(design.form.outline); outline && outline->state == doc::FeatureState::Ok) {
        QStringList lost;
        for (const Finding& f : outsideFindings(design, made->outside.follow(design))) {
            lost << f.text;
        }
        if (!lost.isEmpty()) {
            outline->state = doc::FeatureState::Warning;
            outline->message = lost.join(QLatin1Char(' '));
        }
    }
    part->afterLinks = [made, design](const doc::PartModel& resolved) {
        Design next = design;
        next.form.sketches = sketchesFrom(design, resolved);
        followForm(next, &design);
        return linked(made, next);
    };
    return part;
}

} // namespace

BoardInUse::BoardInUse() : m_made(std::make_shared<Made>()) {}

const std::shared_ptr<const doc::PartModel>& BoardInUse::of(const Design& design) {
    m_made->solid.follow(design);
    if (!m_part || m_plain != m_made->solid.part() || m_sketches != design.form.sketches) {
        m_plain = m_made->solid.part();
        m_sketches = design.form.sketches;
        m_part = isLinked(design) ? linked(m_made, design) : m_plain;
    }
    return m_part;
}

std::shared_ptr<const doc::PartModel> componentOf(const Design& design) {
    return isLinked(design) ? linked(std::make_shared<BoardInUse::Made>(), design) : solidOf(design);
}

bool BoardDocument::keepsFileId() const { return isLinked(design()); }

void BoardDocument::refreshForm(const doc::PartModel& part) {
    if (previewing() || fileId() != part.fileId || !m_design.form.sketches)
        return;
    Design next = m_design;
    next.form.sketches = sketchesFrom(m_design, part);
    if (next.form == m_design.form)
        return;
    // A status change on opening or closing an assembly does not change what would be saved.
    const bool moved = !std::ranges::equal(next.form.sketches->sketches, m_design.form.sketches->sketches,
                                           [](const auto& a, const auto& b) { return a.same(b); });
    m_drawn = settled(next);
    show(std::move(next));
    if (moved)
        markRecovered();
}

std::shared_ptr<const doc::PartModel> FormDocument::forAssembly() const { return m_use->of(m_board.committed()); }
void FormDocument::refreshFromAssembly(const doc::PartModel& part) {
    m_board.refreshForm(part);
}

FormDocument& assemblyForm(BoardDocument& board) {
    FormDocument& form = board.form();
    form.setFilePath(board.filePath());
    form.follow();
    return form;
}

void watchDesign(doc::DocumentBase* opened, doc::DocumentBase* other) {
    auto* a = qobject_cast<assembly::AssemblyDocument*>(opened);
    if (!a)
        a = qobject_cast<assembly::AssemblyDocument*>(other);
    if (!a)
        return;
    auto* source = opened == a ? other : opened;
    if (source && a->usesFile(source->filePath()))
        assembly::watchContext(a, editor(source));
}

void watchEditor(assembly::AssemblyDocument& assembly, doc::DocumentBase* document) {
    if (!document || document->filePath().isEmpty() || !assembly.usesFile(document->filePath()))
        return;
    if (auto* part = qobject_cast<doc::Document*>(editor(document)))
        assembly.watchPart(*part);
}

QString projectOutline(BoardDocument& board, const assembly::AssemblyModel& model, QUuid owner,
                       doc::ExternalReference& link, bool replace) {
    using Link = doc::ExternalReference;
    link.kind = Link::Kind::Projection;
    QString why, rejected;
    const bool done = board.form().edit(
        QObject::tr("Link Outline"),
        [&](doc::PartModel& sketches, Design& design) {
            const auto* card = model.component(owner);
            if (!card || board.fileId() != card->fileId) {
                why = QObject::tr("Open the board used in this assembly.");
                return false;
            }
            for (const auto& old : sketches.external) {
                if (old.assembly != model.fileId || old.owner != owner) {
                    why = QObject::tr("This outline follows %1 in another assembly or occurrence. Edit it "
                                      "there or break the previous links first.")
                              .arg(old.component);
                    return false;
                }
            }
            if (replace || !sketches.sketch(design.form.outline))
                setOutline(sketches, design.form, {});
            link.feature = design.form.outline;
            const auto first = sketches.sketch(link.feature)->sketch.nextId();
            why = assembly::addReference(model, *card, sketches, link);
            if (!why.isEmpty())
                return false;

            // Each edge can be frozen or released separately. An offset needs its neighbours to intersect at
            // the corners, so keep its chain as input but write only this edge's curve.
            if (link.curves.size() > 1 && link.curves.size() == link.edges.size()) {
                // The offset operation joins adjacent ends. Here each is held by its own link,
                // so coincident ends need to be able to move one at a time during a rebuild.
                if (link.offset != 0) {
                    auto& outline = sketches.sketch(link.feature)->sketch;
                    std::erase_if(outline.constraints(), [first](const sketch::Constraint& relation) {
                        return relation.id >= first && relation.type != sketch::ConstraintType::Fix;
                    });
                }
                sketches.external.pop_back();
                for (size_t i = 0; i < link.curves.size(); ++i) {
                    Link one = link;
                    one.id = QUuid::createUuid();
                    one.face = {};
                    if (link.offset == 0) {
                        one.edges = {link.edges[i]};
                        one.curves = {link.curves[i]};
                    } else {
                        std::ranges::fill(one.curves, 0);
                        one.curves[i] = link.curves[i];
                    }
                    sketches.external.push_back(std::move(one));
                }
            }
            return true;
        },
        &rejected);
    if (done)
        return {};
    return !why.isEmpty() ? why : !rejected.isEmpty() ? rejected : QObject::tr("No outline edge was added.");
}

QString follows(const doc::ExternalReference& link, const doc::PartModel& form) {
    const auto curve = std::ranges::find_if(link.curves, [](int id) { return id != 0; });
    if (link.kind != doc::ExternalReference::Kind::Projection || curve == link.curves.end()) {
        return assembly::geometryName(link);
    }
    const auto length = [&form](double mm) { return QString::fromStdString(units::formatLength(mm, form.units)); };
    const auto number = [&form](double mm) { return QString::fromStdString(units::formatLength(mm, form.units, false)); };
    auto title = QObject::tr("Outline edge %1").arg(*curve);
    const auto* sketch = form.sketch(link.feature);
    if (const auto* edge = sketch ? sketch->sketch.curve(*curve) : nullptr) {
        const auto& s = sketch->sketch;
        const auto place = [&](sketch::P2 at) { return QObject::tr("(%1, %2)").arg(number(at.x), length(at.y)); };
        if (edge->type == sketch::CurveType::Circle) {
            title = QObject::tr("Circle at %1").arg(place(sketch::centerOf(s, *edge)));
        } else if (edge->type == sketch::CurveType::Arc) {
            title = QObject::tr("Arc at %1").arg(place(sketch::midpointOf(s, *edge)));
        } else {
            // The outermost straight edges have a name of their own, unless several lie on the same line.
            double low[2] = {1e9, 1e9}, high[2] = {-1e9, -1e9};
            for (const auto& c : s.curves()) {
                for (const int id : c.construction ? std::vector<int>() : sketch::pointsOf(c)) {
                    const auto p = sketch::pointOf(s, id);
                    low[0] = std::min(low[0], p.x), high[0] = std::max(high[0], p.x);
                    low[1] = std::min(low[1], p.y), high[1] = std::max(high[1], p.y);
                }
            }
            const auto side = [&](const sketch::Curve& c) -> QString {
                if (c.type != sketch::CurveType::Line || c.construction) {
                    return {};
                }
                const auto a = sketch::pointOf(s, c.p1), b = sketch::pointOf(s, c.p2);
                const auto near = [](double x, double y) { return std::abs(x - y) < 1e-6; };
                if (near(a.x, b.x)) {
                    return near(a.x, low[0]) ? QObject::tr("Left edge") : near(a.x, high[0]) ? QObject::tr("Right edge") : QString();
                }
                if (near(a.y, b.y)) {
                    return near(a.y, low[1]) ? QObject::tr("Bottom edge") : near(a.y, high[1]) ? QObject::tr("Top edge") : QString();
                }
                return {};
            };
            title = side(*edge);
            if (title.isEmpty() || std::ranges::count_if(s.curves(), [&](const auto& c) { return side(c) == title; }) > 1) {
                title = QObject::tr("%1 at %2").arg(title.isEmpty() ? QObject::tr("Edge") : title, place(sketch::midpointOf(s, *edge)));
            }
        }
    }
    return link.offset == 0 ? QObject::tr("%1 follows %2").arg(title, link.component)
                            : QObject::tr("%1 follows %2, %3 from it").arg(title, link.component, length(std::abs(link.offset)));
}

QString linkedElsewhere(const doc::PartModel& board, const QUuid& assembly) {
    if (board.afterLinks) {
        for (const auto& link : board.external) {
            if (link.assembly != assembly) {
                return QObject::tr("The outline follows %1 in another assembly. Edit the link there.").arg(link.component);
            }
        }
    }
    return {};
}

} // namespace bl::board
