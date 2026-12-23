#include "ui/SweepLoftCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "sketch/Operations.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QSignalBlocker>

#include <algorithm>

namespace bl::ui {
namespace {

Quantity_Color rgb(int r, int g, int b) { return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB); }

bool hasContour(const doc::SketchFeature& s) { return !kernel::defaultRegions(sketch::findRegions(s.sketch)).empty(); }

} // namespace

SweepLoftCommand::SweepLoftCommand(CommandHost& host, doc::FeatureType type, bool cut, const QUuid& sketch,
                                   const QUuid& editing)
    : InteractiveCommand(host), m_type(type), m_editing(editing) {
    m_sweep.cut = m_loft.cut = cut;
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    m_index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_type = f->type;
        m_sweep = f->sweep;
        m_loft = f->loft;
        m_index = m.featureIndex(editing);
        return;
    }
    // A first guess: the given sketch is the profile if it has a closed contour, else the path;
    // the newest other unused sketch of the other kind fills the other place. A loft takes every
    // unused sketch with a closed contour.
    const std::vector<std::pair<QUuid, bool>> sketches = candidates();
    const auto newest = [&](bool closed, const QUuid& skip) {
        for (auto it = sketches.rbegin(); it != sketches.rend(); ++it) {
            if (it->second == closed && it->first != skip) {
                return it->first;
            }
        }
        for (auto it = sketches.rbegin(); it != sketches.rend(); ++it) {
            if (it->first != skip) {
                return it->first;
            }
        }
        return QUuid();
    };
    if (sweep()) {
        const doc::SketchFeature* given = m.sketch(sketch);
        if (given && hasContour(*given)) {
            m_sweep.profile = sketch;
            m_sweep.path = newest(false, sketch);
        } else {
            m_sweep.path = sketch;
            m_sweep.profile = newest(true, sketch);
        }
    } else {
        for (const auto& [id, closed] : sketches) {
            if (closed) {
                m_loft.profiles.push_back(id);
            }
        }
    }
}

QString SweepLoftCommand::id() const {
    if (sweep()) {
        return cut() ? QStringLiteral("features.sweepCut") : QStringLiteral("features.sweep");
    }
    return cut() ? QStringLiteral("features.loftCut") : QStringLiteral("features.loft");
}

QString SweepLoftCommand::title() const {
    if (sweep()) {
        return cut() ? tr("Sweep Cut") : tr("Sweep");
    }
    return cut() ? tr("Loft Cut") : tr("Loft");
}

QString SweepLoftCommand::iconName() const {
    if (sweep()) {
        return cut() ? QStringLiteral("sweep-cut") : QStringLiteral("sweep");
    }
    return cut() ? QStringLiteral("loft-cut") : QStringLiteral("loft");
}

std::vector<std::pair<QUuid, bool>> SweepLoftCommand::candidates() const {
    std::vector<std::pair<QUuid, bool>> out;
    const doc::Document* d = m_host.activeDocument();
    if (!d) {
        return out;
    }
    const doc::PartModel& m = d->model();
    for (int i = 0; i < m_index && i < static_cast<int>(m.features.size()); ++i) {
        const doc::Feature& f = m.features[static_cast<size_t>(i)];
        if (f.type != doc::FeatureType::Sketch) {
            continue;
        }
        const doc::Feature* user = m.consumerOf(f.id);
        const doc::SketchFeature* s = m.sketch(f.id);
        if (s && (!user || user->id == m_editing)) {
            out.emplace_back(f.id, hasContour(*s));
        }
    }
    return out;
}

void SweepLoftCommand::start() {
    buildPanel();
    preview();
}

void SweepLoftCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

void SweepLoftCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    const doc::PartModel& m = m_host.activeDocument()->model();
    const std::vector<std::pair<QUuid, bool>> sketches = candidates();
    const auto nameOf = [&m](const QUuid& id) {
        const doc::SketchFeature* s = m.sketch(id);
        return s ? s->name : QString();
    };
    if (sweep()) {
        panel.setMessage(tr("Sweeps the closed contours of the profile sketch along the lines and arcs of the path "
                            "sketch, or along a curve such as a helix. Sketch the profile across the start of the "
                            "path."));
        PanelGroup* group = panel.addGroup(tr("Profile and Path"));
        QStringList profiles, paths;
        m_profileChoices.clear();
        m_pathChoices.clear();
        for (const auto& [id, closed] : sketches) {
            if (closed) {
                m_profileChoices.push_back(id);
                profiles << nameOf(id);
            }
            m_pathChoices.push_back(id);
            paths << nameOf(id);
        }
        for (int i = 0; i < m_index && i < static_cast<int>(m.features.size()); ++i) {
            const doc::Feature& f = m.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Curve && (!f.suppressed || f.id == m_sweep.path)) {
                m_pathChoices.push_back(f.id);
                paths << m.featureName(f);
            }
        }
        const auto indexIn = [](const std::vector<QUuid>& ids, const QUuid& id) {
            const auto it = std::find(ids.begin(), ids.end(), id);
            return it == ids.end() ? -1 : static_cast<int>(it - ids.begin());
        };
        QComboBox* profile = group->addChoice(tr("Profile"), profiles, std::max(0, indexIn(m_profileChoices, m_sweep.profile)));
        QComboBox* path = group->addChoice(tr("Path"), paths, std::max(0, indexIn(m_pathChoices, m_sweep.path)));
        if (indexIn(m_profileChoices, m_sweep.profile) < 0) {
            profile->setCurrentIndex(-1);
        }
        if (indexIn(m_pathChoices, m_sweep.path) < 0) {
            path->setCurrentIndex(-1);
        }
        connect(profile, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i >= 0 && i < static_cast<int>(m_profileChoices.size())) {
                m_sweep.profile = m_profileChoices[static_cast<size_t>(i)];
                preview();
            }
        });
        connect(path, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i >= 0 && i < static_cast<int>(m_pathChoices.size())) {
                m_sweep.path = m_pathChoices[static_cast<size_t>(i)];
                preview();
            }
        });
        QComboBox* orientation = group->addChoice(tr("Orientation"), {tr("Follow path"), tr("Keep normal constant")},
                                                  m_sweep.keepNormal ? 1 : 0);
        orientation->setToolTip(tr("Follow path: the profile turns with the path, keeping its angle to it. Keep "
                                   "normal constant: the profile only moves along the path, facing the way it was "
                                   "drawn."));
        connect(orientation, &QComboBox::currentIndexChanged, this, [this](int i) { setKeepNormal(i == 1); });
    } else {
        panel.setMessage(tr("Lofts through the closed contour of each ticked sketch, in the order they come in the "
                            "history. Sketch each profile on its own plane."));
        PanelGroup* group = panel.addGroup(tr("Profiles"));
        m_loftChecks.clear();
        for (const auto& [id, closed] : sketches) {
            if (!closed) {
                continue;
            }
            const bool on = std::find(m_loft.profiles.begin(), m_loft.profiles.end(), id) != m_loft.profiles.end();
            QCheckBox* check = group->addCheck(nameOf(id), on);
            connect(check, &QCheckBox::toggled, this, [this] {
                std::vector<QUuid> on;
                for (const auto& [sketch, box] : m_loftChecks) {
                    if (box->isChecked()) {
                        on.push_back(sketch);
                    }
                }
                m_loft.profiles = on;
                preview();
            });
            m_loftChecks.emplace_back(id, check);
        }
        if (m_loftChecks.size() < 2) {
            group->addText(tr("A loft needs two or more sketches with a closed contour, each on its own plane."));
        }
        // The open sketches can guide the sides.
        std::vector<std::pair<QUuid, QCheckBox*>>& rails = m_railChecks;
        rails.clear();
        PanelGroup* guides = nullptr;
        for (const auto& [id, closed] : sketches) {
            if (closed) {
                continue;
            }
            if (!guides) {
                guides = panel.addGroup(tr("Rails"));
            }
            QCheckBox* check = guides->addCheck(nameOf(id), std::ranges::find(m_loft.rails, id) != m_loft.rails.end());
            check->setToolTip(tr("The sides of the loft follow this curve, which has to touch every profile"));
            connect(check, &QCheckBox::toggled, this, [this] {
                for (const auto& [sketch, box] : m_railChecks) { // a curve among the rails has no box here and stays
                    std::erase(m_loft.rails, sketch);
                    if (box->isChecked()) {
                        m_loft.rails.push_back(sketch);
                    }
                }
                preview();
            });
            rails.emplace_back(id, check);
        }
        QCheckBox* ruled = group->addCheck(tr("Flat sides"), m_loft.ruled);
        ruled->setToolTip(tr("Join neighbouring profiles with flat sides instead of smooth ones"));
        connect(ruled, &QCheckBox::toggled, this, [this](bool on) { setRuled(on); });
    }
    if (!cut()) {
        PanelGroup* options = panel.addGroup(tr("Options"));
        QCheckBox* merge = options->addCheck(tr("Merge result"), sweep() ? m_sweep.merge : m_loft.merge);
        merge->setToolTip(tr("Join the new solid to the bodies it touches; off: always a new body."));
        connect(merge, &QCheckBox::toggled, this, [this](bool on) {
            (sweep() ? m_sweep.merge : m_loft.merge) = on;
            preview();
        });
    }
    m_building = false;
}

void SweepLoftCommand::setProfile(const QUuid& sketch) {
    m_sweep.profile = sketch;
    buildPanel();
    preview();
}

void SweepLoftCommand::setPath(const QUuid& sketch) {
    m_sweep.path = sketch;
    buildPanel();
    preview();
}

void SweepLoftCommand::setProfiles(const std::vector<QUuid>& sketches) {
    m_loft.profiles = sketches;
    buildPanel();
    preview();
}

void SweepLoftCommand::setKeepNormal(bool on) {
    m_sweep.keepNormal = on;
    preview();
}

void SweepLoftCommand::setRuled(bool ruled) {
    m_loft.ruled = ruled;
    preview();
}

doc::PartModel SweepLoftCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    // A loft takes its profiles in history order.
    doc::LoftParams loft = m_loft;
    std::stable_sort(loft.profiles.begin(), loft.profiles.end(),
                     [&next](const QUuid& a, const QUuid& b) { return next.featureIndex(a) < next.featureIndex(b); });
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->sweep = m_sweep;
            f->loft = loft;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = m_type;
        if (sweep()) {
            f.name = cut() ? tr("SweepCut%1").arg(++next.sweepCutCount) : tr("Sweep%1").arg(++next.sweepCount);
            f.sweep = m_sweep;
        } else {
            f.name = cut() ? tr("LoftCut%1").arg(++next.loftCutCount) : tr("Loft%1").arg(++next.loftCount);
            f.loft = loft;
        }
        f.body = cut() ? QUuid() : QUuid::createUuid();
        *featureId = f.id;
        if (next.rollback >= 0 && next.rollback <= static_cast<int>(next.features.size())) {
            next.features.insert(next.features.begin() + next.rollback, f);
            ++next.rollback;
        } else {
            next.features.push_back(f);
        }
        for (const QUuid& id : f.sketchesUsed()) {
            if (doc::SketchFeature* s = next.sketch(id)) {
                s->visible = false; // the feature shows the result; the sketches go out of the way
            }
        }
    }
    doc::rebuild(next, &d->model());
    return next;
}

void SweepLoftCommand::preview() {
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    m_previewed = false;
    QUuid id;
    const doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    if (!f) {
        return;
    }
    showPreviewMessage(f->message);
    if (f->state == doc::FeatureState::Error || id.isNull()) {
        return;
    }
    // The solid on its own, made for the model as the feature finds it.
    const int index = next.featureIndex(id);
    static const doc::BuildState empty;
    const doc::BuildState& before =
        index > 0 && next.features[static_cast<size_t>(index - 1)].after ? *next.features[static_cast<size_t>(index - 1)].after
                                                                         : empty;
    bool isCut = false, merge = true;
    const kernel::NamedShape tool = doc::featureTool(next, *f, before, &isCut, &merge);
    if (tool.isNull()) {
        return;
    }
    Handle(AIS_Shape) shown = new AIS_Shape(tool.shape);
    shown->SetColor(isCut ? rgb(235, 110, 70) : rgb(245, 200, 60));
    shown->SetTransparency(0.45);
    shown->SetDisplayMode(AIS_Shaded);
    view->viewer()->showTemporary(shown);
    m_previewed = true;
}

void SweepLoftCommand::finish() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
    }
}

bool SweepLoftCommand::accept() {
    doc::Document* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    QUuid id;
    doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    if (!f) {
        finish();
        return true;
    }
    if (f->state == doc::FeatureState::Error) {
        m_host.showStatus(f->message, 8000);
        return false;
    }
    finish();
    const QString name = f->name;
    d->transact(m_editing.isNull() ? tr("New %1").arg(name) : tr("Edit %1").arg(name), [&next](doc::PartModel& m) {
        m = next;
        return true;
    });
    m_host.showStatus(m_editing.isNull() ? tr("%1 added.").arg(name) : tr("%1 changed.").arg(name));
    return true;
}

void SweepLoftCommand::cancel() { finish(); }

} // namespace bl::ui
