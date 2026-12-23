#include "ui/WeldCommand.h"

#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "doc/Weld.h"
#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QListWidget>
#include <QPushButton>
#include <QScopedValueRollback>
#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {
using Kind = doc::WeldKind;

QString WeldCommand::icon(Kind kind) {
    return QString::fromLatin1(doc::weldKeys.at(static_cast<size_t>(kind)));
}

QString WeldCommand::label(Kind kind) {
    switch (kind) {
    case Kind::Member: return tr("Structural Member");
    case Kind::Trim: return tr("Trim / Extend");
    case Kind::Cap: return tr("End Cap");
    case Kind::Gusset: return tr("Gusset");
    }
    return {};
}

WeldCommand::WeldCommand(CommandHost& host, Kind kind, const QUuid& editing)
    : InteractiveCommand(host), m_editing(!editing.isNull()) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? static_cast<int>(m.features.size()) : m.rollback;
    if (m_editing) {
        m_feature = *m.feature(editing);
        m_index = m.featureIndex(editing);
    } else {
        m_feature.type = doc::FeatureType::Weld;
        auto& p = m_feature.weld;
        p.kind = kind;
        if (kind == Kind::Member) {
            const auto choices = doc::sections();
            if (!choices.empty()) {
                p.section = choices.front();
            }
            for (int i = m_index - 1; i >= 0; --i) {
                if (m.features[i].type == doc::FeatureType::Sketch) {
                    p.paths = {m.features[i].id};
                    break;
                }
            }
        }
    }
    if (m_index > 0) {
        m_before = m.features[m_index - 1].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
    if (!m_editing && kind != Kind::Member) {
        auto& p = m_feature.weld;
        for (const auto& b : m_before->bodies) {
            if (b.stock && p.member.isNull()) {
                p.member = b.id;
            } else if (b.stock && p.other.isNull() && kind != Kind::Cap) {
                p.other = b.id;
            }
        }
    }
}

void WeldCommand::start() {
    auto* view = m_host.activeView();
    auto* viewer = view->viewer();
    {
        QScopedValueRollback guard(m_busy, true);
        if (m_editing) {
            std::vector<doc::Body> bodies;
            for (const auto& b : m_before->bodies) {
                auto& body = bodies.emplace_back();
                body.id = b.id;
                body.shape = b.shape.shape;
                body.named = b.shape;
                if (const auto* shown = m_host.activeDocument()->model().body(b.id)) {
                    body.visible = shown->visible;
                    body.color = shown->color;
                }
            }
            viewer->clearSelection();
            view->setBodiesOverride(std::move(bodies));
        }
        buildPanel();
    }
    const auto kind = m_feature.weld.kind;
    viewer->setSelectionFilter(kind == Kind::Trim, false, false);
    selectionChanged();
    preview();
}

void WeldCommand::setParams(const doc::WeldParams& p) {
    m_feature.weld = p;
    buildPanel();
    preview();
}

void WeldCommand::unitsChanged() {
    for (auto* field : m_host.panel().findChildren<LengthField*>()) {
        field->setUnits(m_host.units());
    }
}

void WeldCommand::length(PanelGroup* group, const QString& label, double& value) {
    auto* field = group->addLength(label, value, m_host.units());
    connect(field, &LengthField::valueChanged, this, [this, &value](double mm) {
        value = mm;
        preview();
    });
}

void WeldCommand::angle(PanelGroup* group, const QString& label, double& value) {
    auto* spin = new QDoubleSpinBox;
    spin->setRange(-360, 360);
    spin->setSuffix(tr("°"));
    spin->setValue(value);
    spin->setKeyboardTracking(false);
    group->addRow(label, spin);
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this, &value](double degrees) {
        value = degrees;
        preview();
    });
}

void WeldCommand::paths(PanelGroup* group) {
    const auto& model = m_host.activeDocument()->model();
    auto& p = m_feature.weld;
    auto* list = new QListWidget;
    list->setFixedHeight(88);
    for (int i = 0; i < m_index; ++i) {
        const auto& f = model.features[i];
        if (f.type == doc::FeatureType::Sketch) {
            auto* item = new QListWidgetItem(model.featureName(f), list);
            item->setData(Qt::UserRole, f.id);
            const bool checked = std::find(p.paths.begin(), p.paths.end(), f.id) != p.paths.end();
            item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            if (checked) {
                list->setCurrentItem(item);
            }
        }
    }
    group->addText(tr("Check the path sketches. Highlight a profile sketch to save it."));
    group->addRow({}, list);
    connect(list, &QListWidget::itemChanged, this, [this, list, &p] {
        p.paths.clear();
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->checkState() == Qt::Checked) {
                p.paths.push_back(list->item(i)->data(Qt::UserRole).toUuid());
            }
        }
        preview();
    });
    auto sections = doc::sections();
    auto* profiles = new QComboBox;
    for (const auto& s : sections) {
        profiles->addItem(QString::fromStdString(s.name));
    }
    if (!p.section.name.empty()) {
        const auto same = [&p](const auto& s) { return s.name == p.section.name && s.sameSizes(p.section); };
        if (std::find_if(sections.begin(), sections.end(), same) == sections.end()) {
            profiles->addItem(tr("%1 (saved)").arg(QString::fromStdString(p.section.name)));
            sections.push_back(p.section);
        }
        profiles->setCurrentIndex(int(std::find_if(sections.begin(), sections.end(), same) - sections.begin()));
    }
    group->addRow(tr("Section"), profiles);
    connect(profiles, &QComboBox::activated, this, [this, sections, &p](int i) {
        p.section = sections.at(i);
        buildPanel();
        preview();
    });
    if (doc::withCorners(p.section, true).rounded()) {
        auto* corners = group->addCheck(tr("Rounded corners"), p.section.rounded());
        corners->setToolTip(tr("The corners the section has in reality; off makes them sharp"));
        connect(corners, &QCheckBox::toggled, this, [this, &p](bool on) {
            p.section = doc::withCorners(p.section, on);
            preview();
        });
    }
    auto* save = new QPushButton(tr("Save highlighted sketch as profile…"));
    group->addRow({}, save);
    connect(save, &QPushButton::clicked, this, [this, list] {
        auto* row = list->currentItem();
        const auto* sk = row ? m_host.activeDocument()->model().sketch(row->data(Qt::UserRole).toUuid()) : nullptr;
        if (!sk) {
            m_host.panel().setMessage(tr("Highlight a sketch in the list."));
            return;
        }
        auto path = QFileDialog::getSaveFileName(list, tr("Save profile"), {}, tr("Profile (*.blprofile)"));
        if (!path.isEmpty()) {
            try {
                doc::saveSection(*sk, path);
                m_host.panel().setMessage(tr("Saved the section to %1.").arg(path));
            } catch (const std::exception& error) {
                m_host.panel().setMessage(QString::fromUtf8(error.what()));
            }
        }
    });
    auto* open = new QPushButton(tr("Load profile…"));
    group->addRow({}, open);
    connect(open, &QPushButton::clicked, this, [this, list, &p] {
        const auto file = QFileDialog::getOpenFileName(list, tr("Load profile"), {}, tr("Profile (*.blprofile)"));
        if (!file.isEmpty()) {
            try {
                p.section = doc::readSection(file);
                buildPanel();
                preview();
            } catch (const std::exception& error) {
                m_host.panel().setMessage(QString::fromUtf8(error.what()));
            }
        }
    });
    auto* corner = group->addChoice(tr("Corners"), {tr("Mitre"), tr("First through"), tr("Second through"),
                                                   tr("Separate")}, int(p.joint));
    connect(corner, &QComboBox::currentIndexChanged, this, [this, &p](int i) {
        p.joint = kernel::JointStyle(i);
        preview();
    });
    length(group, tr("Gap"), p.gap);
    angle(group, tr("Turn"), p.angle);
    length(group, tr("Locate X"), p.x);
    length(group, tr("Locate Y"), p.y);
}

void WeldCommand::buildPanel() {
    QScopedValueRollback guard(m_busy, true);
    m_host.panel().clearContent();
    auto* group = m_host.panel().addGroup(title());
    auto& p = m_feature.weld;
    if (p.kind == Kind::Member) {
        paths(group);
        m_hint = tr("The locating point on the section follows each line or arc.");
        return;
    }
    auto choose = [this, group, &p](const QString& label, QUuid& id, bool target) {
        auto* combo = new QComboBox;
        if (target) {
            combo->addItem(p.face ? tr("Picked face") : tr("Pick a face"));
        }
        for (const auto& b : m_before->bodies) {
            if (b.stock) {
                const auto* body = m_host.activeDocument()->model().body(b.id);
                combo->addItem(body ? body->name : b.pieceName, b.id);
            }
        }
        combo->setCurrentIndex(target && p.face ? 0 : combo->findData(id));
        group->addRow(label, combo);
        connect(combo, &QComboBox::activated, this, [this, combo, &id, &p, target] {
            id = combo->currentData().toUuid();
            if (target) {
                p.face.reset();
            }
            preview();
        });
    };
    choose(tr("Member"), p.member, false);
    if (p.kind == Kind::Gusset) {
        choose(tr("Second"), p.other, false);
        length(group, tr("Leg"), p.size);
        length(group, tr("Thickness"), p.thickness);
        length(group, tr("Position"), p.position);
        length(group, tr("Clip tips"), p.chamfer);
        m_hint = tr("Clip the tips for a polygonal plate.");
    } else {
        auto* end = group->addChoice(tr("End"), {tr("Finish"), tr("Start")}, p.start ? 1 : 0);
        connect(end, &QComboBox::currentIndexChanged, this, [this, &p](int i) {
            p.start = i == 1;
            preview();
        });
        if (p.kind == Kind::Trim) {
            choose(tr("Up to"), p.other, true);
            length(group, tr("Weld gap"), p.gap);
            m_hint = tr("Choose a target member or pick a flat face in the view.");
        } else {
            length(group, tr("Thickness"), p.thickness);
            length(group, tr("Inset"), p.inset);
            length(group, tr("Chamfer"), p.chamfer);
            m_hint = tr("Inset is measured inwards from the outside edges.");
        }
    }
}

void WeldCommand::selectionChanged() {
    auto& p = m_feature.weld;
    if (m_busy || m_done || p.kind != Kind::Trim || !m_host.activeView()) {
        return;
    }
    auto* view = m_host.activeView();
    const auto picks = view->viewer()->selection();
    if (picks.empty() || picks.back().shape.IsNull() || picks.back().shape.ShapeType() != TopAbs_FACE) {
        return;
    }
    for (const auto& b : m_before->bodies) {
        if (b.id == view->bodyOf(picks.back().object) && b.id != p.member) {
            p.face = kernel::referenceTo(b.shape, TopoDS::Face(picks.back().shape));
            p.other = {};
            buildPanel();
            preview();
            break;
        }
    }
}

void WeldCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        m.feature(m_feature.id)->weld = m_feature.weld;
    } else {
        auto f = m_feature;
        const auto index = static_cast<size_t>(f.weld.kind);
        f.name = tr(doc::weldNames[index]) + QString::number(++m.weldCounts[index]);
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
    for (const auto& id : m_feature.weld.paths) {
        if (auto* sk = m.sketch(id)) {
            sk->visible = false;
        }
    }
}

void WeldCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    const auto& p = m_feature.weld;
    const auto& m = m_host.activeDocument()->model();
    auto next = m;
    apply(next);
    next.rollback = m_index + 1;
    next.feature(m_feature.id)->suppressed = false;
    doc::rebuild(next, &m);
    const auto& f = *next.feature(m_feature.id);
    m_host.panel().setMessage(f.message.isEmpty() ? m_hint : f.message);
    if (f.state == doc::FeatureState::Error || !f.after) {
        return;
    }
    BRep_Builder builder;
    TopoDS_Compound faces;
    builder.MakeCompound(faces);
    for (const auto& b : f.after->bodies) {
        if (b.creator == f.id || (p.kind == Kind::Trim && b.id == p.member)) {
            builder.Add(faces, b.shape.shape);
        }
    }
    Handle(AIS_Shape) shown = new AIS_Shape(faces);
    shown->SetColor(Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB));
    shown->SetDisplayMode(AIS_Shaded);
    shown->Attributes()->SetFaceBoundaryDraw(true);
    view->viewer()->showTemporary(shown);
}

bool WeldCommand::accept() {
    for (auto* field : m_host.panel().findChildren<LengthField*>()) {
        if (field->isVisible() && field->property("invalid").toBool()) {
            m_host.panel().setMessage(tr("Enter a valid length."));
            field->setFocus();
            return false;
        }
    }
    QScopedValueRollback guard(m_busy, true);
    auto* d = m_host.activeDocument();
    QString why;
    d->transact(
        m_editing ? tr("Edit %1").arg(title()) : tr("New %1").arg(title()),
        [this](doc::PartModel& m) {
            apply(m);
            return true;
        },
        [&](const doc::PartModel& m) {
            const auto& f = *m.feature(m_feature.id);
            if (f.state == doc::FeatureState::Error) {
                why = f.message;
                return false;
            }
            return true;
        });
    if (!why.isEmpty()) {
        m_host.panel().setMessage(why);
        return false;
    }
    cancel();
    return true;
}

void WeldCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

void MainWindow::runWeldDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    const auto table = bench::weldTable();
    d->transact(tr("Table frame"), [&](doc::PartModel& m) {
        m.features = table.features;
        m.sketches = table.sketches;
        m.sketchCount = int(table.sketches.size());
        m.weldCounts = table.weldCounts;
        return true;
    });
    for (const auto& feature : table.features) {
        if (feature.type != doc::FeatureType::Weld) {
            continue;
        }
        startCommand(std::make_unique<WeldCommand>(*this, feature.weld.kind, feature.id));
        if (!dynamic_cast<WeldCommand*>(m_command.get())) {
            return;
        }
        finishCommand(true);
        if (m_command) {
            return;
        }
    }
    activeView()->viewer()->fitAll();
    const auto& m = d->model();
    if (m.bodies.size() == 16 && doc::cutList(m).size() == 3 && bench::allBuilt(m)) {
        spdlog::info("part-weldments: table frame with eight members, four caps, four gussets and three cut rows");
    }
}

} // namespace bl::ui
