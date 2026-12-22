#include "assembly/AssemblyDocument.h"

#include "assembly/MateGeometry.h"

#include <QDir>
#include <QFileInfo>
#include <QScopedValueRollback>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::assembly {

AssemblyDocument::AssemblyDocument(QString title, AssemblyModel initial, PartCache& cache, const QString& filePath,
                                   QObject* parent)
    : DocumentBase(doc::DocumentType::Assembly, std::move(title), parent), m_model(std::move(initial)), m_cache(cache) {
    setFilePath(filePath);
    rebuild(m_model, m_cache, folder(), this->filePath());
}

AssemblyDocument::~AssemblyDocument() {
    // Detaching a part on QObject::destroyed emits modelChanged after our members have gone.
    for (const auto& part : m_openParts) {
        if (part) {
            disconnect(part, nullptr, this, nullptr);
        }
    }
}

QString AssemblyDocument::folder() const {
    return filePath().isEmpty() ? QString() : QFileInfo(filePath()).absolutePath();
}

void AssemblyDocument::setModel(AssemblyModel model) {
    m_model = std::move(model);
    if (!m_openParts.empty() && !m_dragStart) {
        QScopedValueRollback<bool> guard(m_refreshing, true);
        for (const auto& part : m_openParts) {
            if (!part || part->model().external.empty()) {
                continue;
            }
            for (const auto& c : m_model.components) {
                if (c.part && c.fileId == part->model().fileId && !c.part->external.empty() &&
                    std::any_of(c.part->external.begin(), c.part->external.end(), [&](const auto& link) {
                        return link.assembly == m_model.fileId && link.owner == c.id;
                    })) {
                    part->refreshFromAssembly(*c.part);
                    m_cache.put(c.file, c.part);
                    break;
                }
            }
        }
    }
    modelReplaced();
}

bool AssemblyDocument::transact(const QString& label, const std::function<bool(AssemblyModel&)>& change,
                                const std::function<bool(const AssemblyModel&)>& accept) {
    if (m_dragStart) {
        endDrag(QObject::tr("Move Component"));
    }
    AssemblyModel next = m_model;
    if (!change(next) || sameInput(next, m_model)) {
        return false;
    }
    rebuild(next, m_cache, folder(), filePath());
    if (accept && !accept(next)) {
        return false;
    }
    spdlog::debug("transaction '{}' on {}", label.toStdString(), title().toStdString());
    m_history.push(label.toStdString(), m_model, next);
    setModel(std::move(next));
    emit historyChanged();
    return true;
}

void AssemblyDocument::drag(const Drag& d) {
    const Component* c = m_model.component(d.component);
    if (!c || c->fixed || !c->part) {
        return;
    }
    if (!m_dragStart) {
        m_dragStart = m_model;
    }
    AssemblyModel next = m_model;
    if (c->freedom >= 6) {
        // Nothing holds it: it follows the pointer without turning.
        Component* moved = next.component(d.component);
        const gp_Pnt now = d.local.Transformed(moved->placement.trsf());
        moved->placement.position += d.world.XYZ() - now.XYZ();
        solve(next);
    } else {
        solve(next, d);
    }
    setModel(std::move(next));
}

void AssemblyDocument::turn(const QUuid& component, const gp_Trsf& turn) {
    const Component* c = m_model.component(component);
    if (!c || c->fixed || !c->part) {
        return;
    }
    if (!m_dragStart) {
        m_dragStart = m_model;
    }
    AssemblyModel next = m_model;
    if (c->freedom >= 6) {
        Component* moved = next.component(component);
        moved->placement = Placement::of(turn * moved->placement.trsf());
        solve(next);
    } else {
        // Three points of it pulled to where the turn takes them: what the mates join to it turns
        // with it (gears, a screw), and it turns as far as they let it. Far out, so the turn counts
        // for more than a move the mates bring with it (a screw's).
        const Extent extent = extentOf(*c->part);
        const gp_Pnt middle(extent.middle.x(), extent.middle.y(), extent.middle.z());
        const gp_Trsf to = turn * c->placement.trsf();
        const double far = 100.0 * extent.size;
        Drag d{component, middle.Translated(gp_Vec(far, 0, 0)), {}, std::nullopt, {}};
        d.world = d.local.Transformed(to);
        for (const gp_Vec& offset : {gp_Vec(0, far, 0), gp_Vec(0, 0, far)}) {
            const gp_Pnt p = middle.Translated(offset);
            d.also.emplace_back(p, p.Transformed(to));
        }
        solve(next, d);
    }
    setModel(std::move(next));
}

void AssemblyDocument::preview(const std::function<void(AssemblyModel&)>& change) {
    if (!m_dragStart) {
        m_dragStart = m_model;
    }
    AssemblyModel next = *m_dragStart;
    change(next);
    const auto samePatterns = [](const AssemblyModel& a, const AssemblyModel& b) {
        return std::ranges::equal(a.patterns, b.patterns, [](const ComponentPattern& x, const ComponentPattern& y) { return x.sameInput(y); });
    };
    if (!samePatterns(next, *m_dragStart)) {
        makeCopies(next); // a pattern being made or changed
    }
    solve(next);
    setModel(std::move(next));
}

void AssemblyDocument::endDrag(const QString& label) {
    if (!m_dragStart) {
        return;
    }
    AssemblyModel before = std::move(*m_dragStart);
    m_dragStart.reset();
    if (sameInput(before, m_model)) {
        return;
    }
    if (std::any_of(m_model.components.begin(), m_model.components.end(), [](const auto& c) {
            return c.part && !c.part->external.empty();
        })) {
        reloadParts();
    }
    m_history.push(label.toStdString(), std::move(before), m_model);
    emit historyChanged();
}

void AssemblyDocument::cancelDrag() {
    if (!m_dragStart) {
        return;
    }
    AssemblyModel before = std::move(*m_dragStart);
    m_dragStart.reset();
    setModel(std::move(before));
}

void AssemblyDocument::watchPart(doc::Document& part) {
    const auto path = part.filePath();
    if (path.isEmpty() || !usesFile(path) || std::find(m_openParts.begin(), m_openParts.end(), &part) != m_openParts.end()) {
        return;
    }
    m_openParts.emplace_back(&part);
    connect(this, &QObject::destroyed, &part, [&part, id = m_model.fileId] {
        auto detached = part.model();
        for (auto& link : detached.external) {
            if (link.assembly == id) {
                link.status.clear();
            }
        }
        part.refreshFromAssembly(detached);
    });
    connect(&part, &doc::DocumentBase::modelChanged, this, [this, &part, path] {
        if (!m_refreshing && part.filePath() == path && usesFile(path)) {
            reloadParts();
        }
    });
    connect(&part, &QObject::destroyed, this, [this, path] {
        m_cache.forget(path);
        std::erase_if(m_openParts, [](const auto& p) { return !p; });
    });
    reloadParts();
}

void AssemblyDocument::reloadParts() {
    // Regenerate discards cached files. An open part still owns its unsaved edits.
    for (const auto& part : m_openParts) {
        if (part && usesFile(part->filePath())) {
            m_cache.put(part->filePath(), std::make_shared<doc::PartModel>(part->model()));
        }
    }
    AssemblyModel next = m_model;
    rebuild(next, m_cache, folder(), filePath());
    setModel(std::move(next));
}

namespace {

bool uses(const AssemblyModel& model, const QString& wanted) {
    return std::any_of(model.components.begin(), model.components.end(), [&wanted](const Component& c) {
        return QDir::cleanPath(QFileInfo(c.file).absoluteFilePath()).compare(wanted, Qt::CaseInsensitive) == 0 ||
               (c.assembly && uses(*c.assembly, wanted));
    });
}

void forgetParts(const AssemblyModel& model, PartCache& cache) {
    for (const Component& c : model.components) {
        cache.forget(c.file);
        if (c.assembly) {
            forgetParts(*c.assembly, cache);
        }
    }
}

} // namespace

bool AssemblyDocument::usesFile(const QString& path) const {
    return uses(m_model, QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
}

void AssemblyDocument::undo() {
    cancelDrag();
    if (!canUndo()) {
        return;
    }
    AssemblyModel step = m_history.undo();
    rebuild(step, m_cache, folder(), filePath()); // the parts may have changed on disk since
    setModel(std::move(step));
    emit historyChanged();
}

void AssemblyDocument::redo() {
    if (!canRedo()) {
        return;
    }
    AssemblyModel step = m_history.redo();
    rebuild(step, m_cache, folder(), filePath());
    setModel(std::move(step));
    emit historyChanged();
}

void AssemblyDocument::regenerate() {
    forgetParts(m_model, m_cache);
    reloadParts();
}

void AssemblyDocument::markSaved() {
    m_history.setClean();
    emit historyChanged();
}

void AssemblyDocument::markRecovered() {
    m_history.setDirty();
    emit historyChanged();
}

} // namespace bl::assembly
