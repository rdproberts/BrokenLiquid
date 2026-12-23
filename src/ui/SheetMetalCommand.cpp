#include "ui/SheetMetalCommand.h"

#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "doc/SheetRules.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <Prs3d_Drawer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QMessageBox>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

using Kind = doc::SheetKind;

bool needsEdges(Kind kind) {
    return kind == Kind::Edge || kind == Kind::Mitre || kind == Kind::Hem || kind == Kind::Corner ||
           kind == Kind::Convert;
}

bool needsSketch(Kind kind) {
    return kind < Kind::Flat && (!needsEdges(kind) || kind == Kind::Mitre);
}

} // namespace

QString SheetMetalCommand::icon(Kind kind) {
    return QString::fromLatin1(doc::sheetKeys.at(static_cast<size_t>(kind)));
}

QString SheetMetalCommand::label(Kind kind) {
    switch (kind) {
    case Kind::Base: return tr("Base Flange");
    case Kind::Edge: return tr("Edge Flange");
    case Kind::Mitre: return tr("Mitre Flange");
    case Kind::Tab: return tr("Tab");
    case Kind::Bend: return tr("Sketched Bend");
    case Kind::Hem: return tr("Hem");
    case Kind::Jog: return tr("Jog");
    case Kind::Corner: return tr("Sheet Corner");
    case Kind::Flat: return tr("Flat Pattern");
    case Kind::Unfold: return tr("Unfold");
    case Kind::Fold: return tr("Fold");
    case Kind::Convert: return tr("Convert to Sheet Metal");
    }
    return {};
}

SheetMetalCommand::SheetMetalCommand(CommandHost& host, Kind kind, const QUuid& selected, const QUuid& editing)
    : InteractiveCommand(host) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? int(m.features.size()) : m.rollback;
    if (const auto* old = m.feature(editing)) {
        m_feature = *old;
        m_index = m.featureIndex(editing);
        m_editing = true;
    } else {
        m_feature.type = doc::FeatureType::SheetMetal;
        auto& p = m_feature.sheet;
        p.kind = kind;
        if (kind == Kind::Hem) {
            p.length = 6;
            p.angle = 270;
        }
        if (needsSketch(kind)) {
            for (int i = 0; i < m_index; ++i) {
                const auto& f = m.features[i];
                if (f.type == doc::FeatureType::Sketch && !f.suppressed) {
                    p.sketch = f.id;
                    if (selected == f.id) {
                        break;
                    }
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
}

void SheetMetalCommand::start() {
    auto* view = m_host.activeView();
    auto* viewer = view->viewer();
    if (m_editing) {
        std::vector<doc::Body> bodies;
        for (const auto& b : m_before->bodies) {
            auto& body = bodies.emplace_back();
            body.id = b.id;
            body.shape = b.shape.shape;
            body.named = b.shape;
        }
        view->setBodiesOverride(std::move(bodies));
        viewer->clearSelection();
    }
    const auto kind = m_feature.sheet.kind;
    viewer->setSelectionFilter(kind == Kind::Convert || kind == Kind::Flat || kind == Kind::Unfold,
                               needsEdges(kind), false);
    panel();
    if (!m_editing && (m_edges || kind >= Kind::Flat) && !viewer->selection().empty()) {
        selectionChanged();
    } else {
        preview();
    }
}

void SheetMetalCommand::setParams(const doc::SheetParams& p) {
    m_feature.sheet = p;
    panel();
    preview();
}

void SheetMetalCommand::unitsChanged() {
    for (auto* field : m_host.panel().findChildren<LengthField*>()) {
        field->setUnits(m_host.units());
    }
}

void SheetMetalCommand::length(PanelGroup* group, const QString& label, double& value) {
    auto* field = group->addLength(label, value, m_host.units());
    connect(field, &LengthField::valueChanged, this, [this, &value](double mm) {
        value = mm;
        preview();
    });
}

void SheetMetalCommand::rules() {
    auto* group = m_host.panel().addGroup(tr("Sheet rules"));
    auto& r = m_feature.sheet.rules;
    std::vector<doc::SheetPreset> table;
    try {
        table = doc::sheetPresets();
    } catch (const std::exception& e) {
        group->addText(tr("Check the user rules file. %1").arg(QString::fromUtf8(e.what())));
    }
    QStringList items{tr("Custom")};
    for (const auto& preset : table) {
        items << tr("%1 · %2 mm").arg(preset.material).arg(preset.rules.thickness);
    }
    auto* preset = group->addChoice(tr("Preset"), items);
    connect(preset, &QComboBox::currentIndexChanged, this, [this, table](int index) {
        if (index > 0) {
            m_feature.sheet.rules = table.at(index - 1).rules;
            panel();
            preview();
        }
    });
    length(group, tr("Thickness"), r.thickness);
    length(group, tr("Inside radius"), r.radius);
    auto* k = new QDoubleSpinBox;
    k->setRange(0, 1);
    k->setDecimals(3);
    k->setSingleStep(0.01);
    k->setValue(r.kFactor);
    group->addRow(tr("K-factor"), k);
    connect(k, &QDoubleSpinBox::valueChanged, this, [this, &r](double value) {
        r.kFactor = value;
        preview();
    });
    auto* relief = group->addChoice(tr("Relief"), {tr("Rectangular"), tr("Round"), tr("Tear")}, int(r.relief));
    connect(relief, &QComboBox::currentIndexChanged, this, [this, &r](int value) {
        r.relief = static_cast<kernel::SheetRelief>(value);
        preview();
    });
    length(group, tr("Relief width"), r.reliefWidth);
    length(group, tr("Relief depth"), r.reliefDepth);
    // The preset these are, or were before they were changed.
    const auto of = [&](const doc::SheetPreset& p) { return p.rules == r; };
    if (const auto now = std::ranges::find_if(table, of); now != table.end()) {
        m_ruleMaterial = now->material;
        const QSignalBlocker quiet(preset);
        preset->setCurrentIndex(static_cast<int>(now - table.begin()) + 1);
    }
    auto* material = new QLineEdit(m_ruleMaterial);
    group->addRow(tr("Material"), material);
    connect(material, &QLineEdit::textChanged, this, [this](const QString& text) { m_ruleMaterial = text; });
    const auto mine = [table](const QString& name, double thickness) {
        return std::ranges::any_of(table, [&](const doc::SheetPreset& p) {
            return p.user && p.material.compare(name.trimmed(), Qt::CaseInsensitive) == 0 && std::abs(p.rules.thickness - thickness) < 1e-6;
        });
    };
    auto* remove = new QPushButton(tr("Remove user rule"));
    remove->setEnabled(mine(m_ruleMaterial, r.thickness));
    remove->setToolTip(tr("Takes the rule you saved for this material and thickness out of the presets."));
    connect(material, &QLineEdit::textChanged, remove, [remove, mine, &r](const QString& text) { remove->setEnabled(mine(text, r.thickness)); });
    connect(remove, &QPushButton::clicked, this, [this, material, &r] {
        try {
            doc::removeSheetPreset(material->text(), r.thickness);
            panel();
            preview();
            m_host.showStatus(tr("Removed the sheet rule."));
        } catch (const std::exception& e) {
            m_host.panel().setMessage(tr("Cannot remove this rule. %1").arg(QString::fromUtf8(e.what())));
        }
    });
    auto* save = new QPushButton(tr("Save as user rule"));
    group->addRow({}, save);
    group->addRow({}, remove);
    connect(save, &QPushButton::clicked, this, [this, material, mine, &r] {
        try {
            const bool known = mine(material->text(), r.thickness);
            if (known && QMessageBox::question(m_host.panel().window(), tr("Sheet rules"),
                                               tr("There is a rule of yours for %1, %2 mm. Replace it?")
                                                   .arg(material->text().trimmed())
                                                   .arg(r.thickness)) != QMessageBox::Yes) {
                return;
            }
            doc::saveSheetPreset({material->text(), r}, known);
            panel();
            preview();
            m_host.showStatus(tr("Saved the sheet rule."));
        } catch (const std::exception& e) {
            m_host.panel().setMessage(tr("Cannot add this rule. %1").arg(QString::fromUtf8(e.what())));
        }
    });
}

void SheetMetalCommand::panel() {
    QScopedValueRollback guard(m_busy, true);
    auto& properties = m_host.panel();
    properties.clearContent();
    auto* group = properties.addGroup(title());
    auto& p = m_feature.sheet;
    const auto kind = p.kind;
    m_edges = nullptr;
    m_hint = tr("Choose a straight edge where the sheet ends. Pick the other skin to bend the other way.");
    if (needsSketch(kind)) {
        const auto& m = m_host.activeDocument()->model();
        auto* sketch = group->addChoice(tr("Sketch"), {tr("Choose a sketch")});
        for (int i = 0; i < m_index; ++i) {
            const auto& f = m.features[i];
            if (f.type == doc::FeatureType::Sketch && !f.suppressed) {
                sketch->addItem(m.featureName(f), f.id);
            }
        }
        sketch->setCurrentIndex(std::max(0, sketch->findData(p.sketch)));
        connect(sketch, &QComboBox::currentIndexChanged, this, [this, sketch](int) {
            m_feature.sheet.sketch = sketch->currentData().toUuid();
            preview();
        });
    }
    if (needsEdges(kind)) {
        m_edges = group->addSelectionBox(tr("Pick straight edges"), 3);
        m_edges->setActive(true);
        connect(m_edges, &SelectionBox::clearRequested, this, [this, &p] {
            p.edges.clear();
            preview();
        });
        connect(m_edges, &SelectionBox::removeRequested, this, [this, &p](int n) {
            if (n >= 0 && n < int(p.edges.size())) {
                p.edges.erase(p.edges.begin() + n);
                preview();
            }
        });
    }
    if (kind == Kind::Fold) {
        m_hint = tr("Restore the bends opened by Unfold.");
        group->addText(m_hint);
        return;
    }
    if (kind == Kind::Flat || kind == Kind::Unfold || kind == Kind::Convert) {
        auto* face = group->addSelectionBox(tr("Fixed face"), 1);
        face->setActive(true);
        if (!p.fixed.isNull()) {
            face->setEntries({tr("Fixed face")});
        }
        const auto clear = [this, &p] {
            p.fixed = {};
            panel();
            preview();
        };
        connect(face, &SelectionBox::clearRequested, this, clear);
        connect(face, &SelectionBox::removeRequested, this, clear);
        m_hint = tr("Pick a flat face to hold still. Leave it blank for the largest flat face.");
        if (kind == Kind::Flat) {
            auto* grain = new QDoubleSpinBox;
            grain->setRange(-360, 360);
            grain->setSuffix(tr("°"));
            grain->setValue(p.grain);
            group->addRow(tr("Grain angle"), grain);
            connect(grain, &QDoubleSpinBox::valueChanged, this, [this, &p](double angle) {
                p.grain = angle;
                preview();
            });
            group->addText(tr("Right-click the feature to show the blank or export its DXF."));
        } else if (kind == Kind::Unfold) {
            group->addText(tr("Tick bends to open. Leave all unticked to open the whole sheet."));
            for (const auto& b : m_before->bodies) {
                if (b.id != m_before->sheetBody) {
                    continue;
                }
                int index = 0;
                for (const auto& bend : kernel::sheetBends(b.shape, m_before->sheetRules)) {
                    const bool on = std::any_of(p.bends.begin(), p.bends.end(), [&](const auto& ref) {
                        return ref.name == bend.inner.name;
                    });
                    const auto text = tr("Bend %1 · %2° · R%3").arg(++index)
                                          .arg(bend.angle * 180 / std::numbers::pi, 0, 'g', 4).arg(bend.radius);
                    auto* box = group->addCheck(text, on);
                    connect(box, &QCheckBox::toggled, this, [this, &p, face = bend.inner](bool checked) {
                        std::erase_if(p.bends, [&](const auto& ref) { return ref.name == face.name; });
                        if (checked) {
                            p.bends.push_back(face);
                        }
                        preview();
                    });
                }
            }
        } else {
            m_hint = tr("Choose the fixed face and pick the square wall corners to rip.");
            length(group, tr("Rip gap"), p.gap);
            rules();
        }
        return;
    }
    if (kind == Kind::Base) {
        m_hint = tr("A closed outline makes a plate. Use depth for an open profile of lines and arcs.");
        auto* side = group->addChoice(tr("Material"), {tr("Outside"), tr("Inside"), tr("Centred")},
                                      p.centred ? 2 : p.reverse ? 1 : 0);
        connect(side, &QComboBox::currentIndexChanged, this, [this, &p](int n) {
            p.reverse = n == 1;
            p.centred = n == 2;
            preview();
        });
        length(group, tr("Open depth"), p.depth);
        rules();
        return;
    }
    if (kind == Kind::Corner) {
        m_hint = tr("Pick the parallel free ends of two flanges in order. Relief follows the base rules.");
        auto* corner = group->addChoice(tr("Corner"), {tr("Open"), tr("Butt first"), tr("Butt second"),
                                                      tr("Overlap")}, int(p.corner));
        connect(corner, &QComboBox::currentIndexChanged, this, [this, &p](int n) {
            p.corner = static_cast<kernel::CornerType>(n);
            preview();
        });
        length(group, tr("Gap"), p.gap);
        return;
    }
    if (kind == Kind::Tab) {
        m_hint = tr("Choose a closed outline meeting a flat sheet face.");
    } else if (kind == Kind::Mitre) {
        m_hint = tr("Pick adjoining edges on the same face. Draw straight legs with X out and Y up.");
    } else if (kind == Kind::Edge) {
        auto* position = group->addChoice(tr("Position"), {tr("Material inside"), tr("Material outside"),
                                                          tr("Bend outside")}, int(p.position));
        connect(position, &QComboBox::currentIndexChanged, this, [this, &p](int n) {
            p.position = static_cast<kernel::FlangePosition>(n);
            preview();
        });
    } else if (kind == Kind::Hem) {
        auto* hem = group->addChoice(tr("Style"), {tr("Closed"), tr("Open"), tr("Teardrop"), tr("Rolled")},
                                     int(p.hem));
        connect(hem, &QComboBox::currentIndexChanged, this, [this, &p](int n) {
            p.hem = static_cast<kernel::HemType>(n);
            panel();
            preview();
        });
    } else {
        m_hint = tr("Draw one straight line across a flat sheet face. The bend starts at the line.");
        auto* fixed = group->addCheck(tr("Fix the other side"), p.fixedOther);
        connect(fixed, &QCheckBox::toggled, this, [this, &p](bool checked) {
            p.fixedOther = checked;
            preview();
        });
    }
    const bool roll = kind == Kind::Hem && p.hem == kernel::HemType::Rolled;
    if (kind == Kind::Edge || (kind == Kind::Hem && !roll)) {
        length(group, tr("Straight length"), p.length);
    }
    if (kind == Kind::Edge || kind == Kind::Bend || kind == Kind::Jog || roll) {
        auto* angle = new QDoubleSpinBox;
        angle->setRange(roll ? 180.01 : 0.01, roll ? 359.99 : 179.99);
        angle->setValue(p.angle);
        angle->setKeyboardTracking(false);
        group->addRow(tr("Angle (°)"), angle);
        connect(angle, &QDoubleSpinBox::valueChanged, this, [this, &p](double value) {
            p.angle = value;
            preview();
        });
    }
    if (kind == Kind::Jog) {
        length(group, tr("Height"), p.height);
    }
    if (kind != Kind::Tab && !(kind == Kind::Hem && p.hem == kernel::HemType::Closed)) {
        length(group, tr("Radius (0 = rule)"), p.radius);
    }
    if (kind == Kind::Edge || kind == Kind::Hem) {
        length(group, tr("Start offset"), p.start);
        length(group, tr("End offset"), p.end);
    }
    if (kind == Kind::Edge || kind == Kind::Mitre || (kind == Kind::Hem && p.hem == kernel::HemType::Teardrop)) {
        length(group, tr("Gap"), p.gap);
    }
    auto* reverse = group->addCheck(tr("Reverse direction"), p.reverse);
    connect(reverse, &QCheckBox::toggled, this, [this, &p](bool on) {
        p.reverse = on;
        preview();
    });
}

void SheetMetalCommand::selectionChanged() {
    auto* view = m_host.activeView();
    auto& p = m_feature.sheet;
    if (!view || (!m_edges && p.kind != Kind::Flat && p.kind != Kind::Unfold) || m_busy || m_done) {
        return;
    }
    auto& edges = m_feature.sheet.edges;
    const auto picks = view->viewer()->selection();
    if (picks.empty()) {
        return;
    }
    for (const auto& pick : picks) {
        if (pick.shape.IsNull()) {
            continue;
        }
        for (const auto& body : m_before->bodies) {
            if (body.id != view->bodyOf(pick.object) ||
                (body.id != m_before->sheetBody && p.kind != Kind::Convert)) {
                continue;
            }
            if (p.kind >= Kind::Flat && pick.shape.ShapeType() == TopAbs_FACE) {
                p.fixed = kernel::referenceTo(body.shape, TopoDS::Face(pick.shape));
                panel();
            } else if (m_edges && pick.shape.ShapeType() == TopAbs_EDGE) {
                auto ref = kernel::edgeReferenceTo(body.shape, TopoDS::Edge(pick.shape));
                if (!std::erase(edges, ref)) {
                    edges.push_back(ref);
                }
            }
        }
    }
    view->viewer()->clearSelection();
    preview();
}

void SheetMetalCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        m.feature(m_feature.id)->sheet = m_feature.sheet;
    } else {
        auto f = m_feature;
        const auto i = static_cast<size_t>(f.sheet.kind);
        f.name = tr(doc::sheetNames.at(i)) + QString::number(++m.sheetCounts.at(i));
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
    if (auto* sk = m.sketch(m_feature.sheet.sketch)) {
        sk->visible = false;
    }
}

void SheetMetalCommand::preview() {
    auto* view = m_host.activeView();
    if (m_done || m_busy || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    if (m_edges) {
        QStringList labels;
        for (const auto& ref : m_feature.sheet.edges) {
            labels << tr("Edge %1 · %2").arg(labels.size() + 1)
                          .arg(QString::fromStdString(units::formatLength(ref.signature.length, m_host.units())));
        }
        m_edges->setEntries(labels);
        if (labels.empty() && m_feature.sheet.kind != Kind::Convert) {
            m_host.panel().setMessage(m_hint);
            return;
        }
    }
    const auto& m = m_host.activeDocument()->model();
    auto next = m;
    apply(next);
    next.rollback = m_index + 1;
    auto* f = next.feature(m_feature.id);
    f->suppressed = false;
    doc::rebuild(next, &m);
    m_host.panel().setMessage(f->message.isEmpty() ? m_hint : f->message);
    if (f->state != doc::FeatureState::Error && f->after) {
        if (const auto* body = next.body(f->after->sheetBody)) {
            const bool flat = m_feature.sheet.kind == Kind::Flat && next.flat;
            Handle(AIS_Shape) preview = new AIS_Shape(flat ? next.flat->blank.shape : body->shape);
            preview->SetDisplayMode(AIS_Shaded);
            preview->SetColor(Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB));
            preview->SetTransparency(0.35);
            preview->Attributes()->SetFaceBoundaryDraw(true);
            view->viewer()->showTemporary(preview);
        }
    }
}

bool SheetMetalCommand::accept() {
    QScopedValueRollback guard(m_busy, true);
    for (auto* field : m_host.panel().findChildren<LengthField*>()) {
        if (field->isVisible() && field->property("invalid").toBool()) {
            m_host.panel().setMessage(tr("Enter a valid length in the highlighted field."));
            field->setFocus();
            return false;
        }
    }
    QString why;
    m_host.activeDocument()->transact(m_editing ? tr("Edit %1").arg(title()) : tr("New %1").arg(title()),
        [&](doc::PartModel& m) {
            apply(m);
            return true;
        },
        [&](const doc::PartModel& m) {
            const auto* f = m.feature(m_feature.id);
            if (f->state == doc::FeatureState::Error) {
                why = f->message;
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

void SheetMetalCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

void MainWindow::runSheetMetalDemo(bool flat) {
    auto* document = activeDocument();
    if (!document) {
        return;
    }
    // Use the same enclosure as the rebuild test, through the three panels.
    const auto model = bench::sheetEnclosure();
    if (model.features.size() != 4) {
        return;
    }
    document->transact(tr("Outline"), [&](doc::PartModel& m) {
        m.sketches = model.sketches;
        m.features.push_back(model.features.front());
        m.sketchCount = 1;
        return true;
    });
    for (size_t i = 1; i < model.features.size(); ++i) {
        auto p = model.features[i].sheet;
        // The panel creates fresh feature ids. Pick the matching live edges.
        if (!p.edges.empty()) {
            if (document->model().bodies.empty()) {
                return;
            }
            const auto& body = document->model().bodies.front();
            for (auto& ref : p.edges) {
                const auto pick = kernel::resolveEdge({&body.named}, ref);
                if (pick.edge.IsNull()) {
                    return;
                }
                ref = kernel::edgeReferenceTo(body.named, pick.edge);
            }
        }
        startCommand(std::make_unique<SheetMetalCommand>(*this, p.kind));
        auto* cmd = dynamic_cast<SheetMetalCommand*>(m_command.get());
        if (!cmd) {
            return;
        }
        cmd->setParams(p);
        finishCommand(true);
        if (m_command) {
            return;
        }
    }
    activeView()->viewer()->fitAll();
    if (flat && document->model().bends.size() == 8) {
        startCommand(std::make_unique<SheetMetalCommand>(*this, Kind::Flat));
        finishCommand(true);
        if (!m_command && document->model().flat && document->model().flat->lines.size() == 8) {
            activeView()->toggleFlatPattern(document->model().features.back().id);
            spdlog::info("part-flat-pattern: displayed the blank with eight bend lines and grain");
        }
    } else if (document->model().bends.size() == 8) {
        spdlog::info("part-sheet-metal: built four flanges and four hems through the panels");
    }
}

} // namespace bl::ui
