#include "ui/FeatureTreePanel.h"

#include "doc/BoardShape.h"
#include "doc/Route.h"
#include "board/BoardImport.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "drawing/Output.h"
#include "ui/CurveCommand.h"
#include "ui/Icons.h"
#include "ui/PrimitiveCommand.h"
#include "ui/SheetMetalCommand.h"
#include "ui/FaceEditCommand.h"
#include "ui/PlasticCommand.h"
#include "ui/WeldCommand.h"

#include <QAction>
#include <QFileDialog>
#include <QHeaderView>
#include <QMessageBox>
#include <QSaveFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <functional>

namespace bl::ui {
namespace {
constexpr int kIdRole = Qt::UserRole + 1;
constexpr int kBodyRole = Qt::UserRole + 2;
constexpr int kSketchRole = Qt::UserRole + 3;
constexpr int kFeatureRole = Qt::UserRole + 4;

QString iconFor(const doc::Feature& f) {
    switch (f.type) {
    case doc::FeatureType::Board: return QStringLiteral("tree-board");
    case doc::FeatureType::Openings: return QStringLiteral("extrude-cut");
    case doc::FeatureType::Route: return QStringLiteral("sweep");
    case doc::FeatureType::Fitting: return QStringLiteral("connection-point");
    case doc::FeatureType::Import: return QStringLiteral("tree-body");
    case doc::FeatureType::Sketch: return QStringLiteral("sketch");
    case doc::FeatureType::Extrude: return f.extrude.cut ? QStringLiteral("extrude-cut") : QStringLiteral("extrude");
    case doc::FeatureType::Revolve: return f.revolve.cut ? QStringLiteral("revolve-cut") : QStringLiteral("revolve");
    case doc::FeatureType::Fillet: return QStringLiteral("fillet");
    case doc::FeatureType::Chamfer: return QStringLiteral("chamfer");
    case doc::FeatureType::SheetMetal: return SheetMetalCommand::icon(f.sheet.kind);
    case doc::FeatureType::Plastic: return PlasticCommand::icon(f.plastic.kind);
    case doc::FeatureType::Weld: return WeldCommand::icon(f.weld.kind);
    case doc::FeatureType::Primitive: return PrimitiveCommand::icon(f.primitive.kind);
    case doc::FeatureType::Rib: return f.rib.web ? QStringLiteral("web") : QStringLiteral("rib");
    case doc::FeatureType::Dome: return QStringLiteral("dome");
    case doc::FeatureType::Curve: return CurveCommand::icon(f.curve.kind);
    case doc::FeatureType::Thread: return QStringLiteral("thread");
    case doc::FeatureType::Joint: return QStringLiteral("joint");
    case doc::FeatureType::Dogbone: return QStringLiteral("dogbone");
    case doc::FeatureType::Emboss: return f.emboss.engrave ? QStringLiteral("engrave") : QStringLiteral("emboss");
    case doc::FeatureType::Shell: return QStringLiteral("shell");
    case doc::FeatureType::Draft: return QStringLiteral("draft");
    case doc::FeatureType::Plane: return QStringLiteral("plane");
    case doc::FeatureType::Axis: return QStringLiteral("axis");
    case doc::FeatureType::Point: return QStringLiteral("point");
    case doc::FeatureType::Combine: return QStringLiteral("combine");
    case doc::FeatureType::Move: return QStringLiteral("move-copy");
    case doc::FeatureType::SplitBody: return QStringLiteral("split-body");
    case doc::FeatureType::SplitFace: return QStringLiteral("split-face");
    case doc::FeatureType::Scale: return QStringLiteral("scale-body");
    case doc::FeatureType::FaceEdit: return FaceEditCommand::icon(f.faceEdit.kind);
    case doc::FeatureType::Csys: return QStringLiteral("csys");
    case doc::FeatureType::Connection:
        return f.connection.kind == doc::ConnectionKind::Clip ? QStringLiteral("clip-point") : QStringLiteral("connection-point");
    case doc::FeatureType::Mirror: return QStringLiteral("mirror");
    case doc::FeatureType::Hole: return QStringLiteral("hole");
    case doc::FeatureType::Surface:
        return QString::fromLatin1(doc::surfaceNames.at(static_cast<size_t>(f.surface.kind))).toLower() +
               QStringLiteral("-surface");
    case doc::FeatureType::Sweep: return f.sweep.cut ? QStringLiteral("sweep-cut") : QStringLiteral("sweep");
    case doc::FeatureType::Loft: return f.loft.cut ? QStringLiteral("loft-cut") : QStringLiteral("loft");
    case doc::FeatureType::Pattern:
        if (f.pattern.type == doc::PatternType::Curve || f.pattern.type == doc::PatternType::Fill) {
            return f.pattern.type == doc::PatternType::Curve ? QStringLiteral("curve-pattern")
                                                             : QStringLiteral("fill-pattern");
        }
        return f.pattern.type == doc::PatternType::Circular ? QStringLiteral("circular-pattern")
                                                             : QStringLiteral("linear-pattern");
    case doc::FeatureType::Unknown: return QStringLiteral("addon");
    }
    return QStringLiteral("tree-folder");
}
} // namespace

FeatureTreePanel::FeatureTreePanel(QWidget* parent)
    : QWidget(parent), m_filter(new QLineEdit(this)), m_tree(new QTreeWidget(this)), m_empty(new QLabel(this)) {
    setObjectName(QStringLiteral("FeatureTreePanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_filter->setPlaceholderText(tr("Filter tree…"));
    m_filter->setAccessibleName(tr("Filter tree"));
    m_filter->setClearButtonEnabled(true);
    layout->addWidget(m_filter);

    m_tree->setHeaderHidden(true);
    m_tree->setAccessibleName(tr("Feature tree"));
    m_tree->setIconSize(QSize(18, 18));
    m_tree->setIndentation(16);
    m_tree->setUniformRowHeights(true);
    m_tree->setAnimated(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setObjectName(QStringLiteral("FeatureTree"));
    m_tree->installEventFilter(this);
    layout->addWidget(m_tree, 1);

    m_empty->setObjectName(QStringLiteral("PaneHint"));
    m_empty->setWordWrap(true);
    m_empty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_empty->setMargin(8);
    m_empty->setText(tr("No document is open.\n\nCreate a new part or open a STEP, IGES, BREP, STL, OBJ or 3MF file to see its Feature Tree here."));
    layout->addWidget(m_empty, 1);

    m_root = addNode(nullptr, QStringLiteral("doc"), tr("Part1"), QStringLiteral("tree-part"));
    addNode(m_root, QStringLiteral("history"), tr("History"), QStringLiteral("tree-folder"));
    m_bodies = addNode(m_root, QStringLiteral("bodies"), tr("Bodies"), QStringLiteral("tree-folder"));
    m_surfaces = addNode(m_root, QStringLiteral("surfaces"), tr("Surface Bodies"), QStringLiteral("tree-folder"));
    m_material = addNode(m_root, QStringLiteral("material"), tr("Material (none)"), QStringLiteral("tree-material"));
    m_equations = addNode(m_root, QStringLiteral("equations"), tr("Equations"), QStringLiteral("equations"));
    addNode(m_root, QStringLiteral("plane.front"), tr("Front Plane"), QStringLiteral("tree-plane"));
    addNode(m_root, QStringLiteral("plane.top"), tr("Top Plane"), QStringLiteral("tree-plane"));
    addNode(m_root, QStringLiteral("plane.right"), tr("Right Plane"), QStringLiteral("tree-plane"));
    addNode(m_root, QStringLiteral("origin"), tr("Origin"), QStringLiteral("tree-origin"));

    // Rollback bar: drawn now, draggable once there is a feature history (Phase 3).
    m_rollback = new QTreeWidgetItem(m_root);
    m_rollback->setText(0, QStringLiteral("━━━━━━━━━━━━━━━━"));
    m_rollback->setForeground(0, QColor(0x22, 0xC3, 0xE6));
    m_rollback->setFlags(Qt::ItemIsEnabled);
    m_rollback->setToolTip(0, tr("Rollback bar"));
    m_rollback->setData(0, kIdRole, QStringLiteral("rollback"));

    m_root->setExpanded(true);
    m_bodies->setExpanded(true);
    m_surfaces->setExpanded(true);

    connect(m_filter, &QLineEdit::textChanged, this, &FeatureTreePanel::applyFilter);
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        if (const QUuid id = sketchId(item); !id.isNull()) {
            emit sketchEditRequested(id);
            return;
        }
        if (const QUuid id = featureId(item); !id.isNull()) {
            emit featureEditRequested(id);
            return;
        }
        if (item == m_material && m_document) {
            emit materialEditRequested();
            return;
        }
        if (item == m_equations && m_document) {
            emit equationsEditRequested();
            return;
        }
        emit itemActivated(item->data(0, kIdRole).toString());
    });
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (!m_updating) {
            emit bodySelectionChanged(selectedBodies());
        }
    });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int) {
        if (m_updating || !m_document) {
            return;
        }
        if (const QUuid sid = sketchId(item); !sid.isNull()) {
            const doc::SketchFeature* sketch = m_document->model().sketch(sid);
            QString name = item->text(0).trimmed();
            for (const QString& prefix : {QStringLiteral("(-) "), QStringLiteral("(+) ")}) {
                if (name.startsWith(prefix)) {
                    name = name.mid(prefix.size());
                }
            }
            if (sketch && !name.isEmpty() && name != sketch->name) {
                emit sketchRenameRequested(sid, name);
            } else {
                rebuild();
            }
            return;
        }
        if (const QUuid fid = featureId(item); !fid.isNull()) {
            const doc::Feature* f = m_document->model().feature(fid);
            const QString name = item->text(0).trimmed();
            if (f && !name.isEmpty() && name != f->name) {
                emit featureRenameRequested(fid, name);
            } else {
                rebuild();
            }
            return;
        }
        const QUuid id = bodyId(item);
        const doc::Body* body = id.isNull() ? nullptr : m_document->model().body(id);
        const QString name = item->text(0).trimmed();
        if (body && !name.isEmpty() && name != body->name) {
            emit renameRequested(id, name);
        } else if (body) {
            m_updating = true;
            item->setText(0, body->name); // empty name: put the old one back
            m_updating = false;
        }
    });
    connect(m_tree, &QWidget::customContextMenuRequested, this, &FeatureTreePanel::showContextMenu);
    rebuild();
}

QTreeWidgetItem* FeatureTreePanel::addNode(QTreeWidgetItem* parent, const QString& id, const QString& text,
                                           const QString& iconName) {
    auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    item->setText(0, text);
    item->setIcon(0, icon(iconName, text));
    item->setData(0, kIdRole, id);
    return item;
}

QUuid FeatureTreePanel::bodyId(const QTreeWidgetItem* item) const {
    return item ? item->data(0, kBodyRole).toUuid() : QUuid();
}

QUuid FeatureTreePanel::sketchId(const QTreeWidgetItem* item) const {
    return item ? item->data(0, kSketchRole).toUuid() : QUuid();
}

QUuid FeatureTreePanel::featureId(const QTreeWidgetItem* item) const {
    return item ? item->data(0, kFeatureRole).toUuid() : QUuid();
}

QUuid FeatureTreePanel::selectedFeature() const {
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) {
        if (const QUuid id = featureId(item); !id.isNull()) {
            return id;
        }
        if (const QUuid id = sketchId(item); !id.isNull()) {
            return id;
        }
    }
    return {};
}

int FeatureTreePanel::selectedDefaultPlane() const {
    static const QString keys[] = {QStringLiteral("plane.front"), QStringLiteral("plane.top"), QStringLiteral("plane.right")};
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) {
        for (int i = 0; i < 3; ++i) {
            if (item->data(0, kIdRole).toString() == keys[i]) {
                return i;
            }
        }
    }
    return -1;
}

QUuid FeatureTreePanel::selectedSketch() const {
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) {
        if (const QUuid id = sketchId(item); !id.isNull()) {
            return id;
        }
    }
    return {};
}

void FeatureTreePanel::setDocument(doc::Document* document) {
    if (m_document == document) {
        return;
    }
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    if (m_document) {
        connect(m_document, &doc::Document::modelChanged, this, &FeatureTreePanel::rebuild);
        connect(m_document, &doc::Document::titleChanged, this, &FeatureTreePanel::rebuild);
    }
    rebuild();
}

void FeatureTreePanel::rebuild() {
    m_updating = true;
    const QList<QUuid> selected = selectedBodies();
    const QUuid selectedSketchId = selectedSketch();
    const QUuid selectedFeatureId = selectedFeature();
    qDeleteAll(m_bodies->takeChildren());
    qDeleteAll(m_surfaces->takeChildren());
    qDeleteAll(m_historyItems);
    m_historyItems.clear();
    m_tree->setVisible(m_document != nullptr);
    m_filter->setVisible(m_document != nullptr);
    m_empty->setVisible(m_document == nullptr);
    m_root->setText(0, m_document ? m_document->title() : tr("No document"));
    if (m_document && m_document->model().material.isSet()) {
        const doc::Material& mat = m_document->model().material;
        m_material->setText(0, tr("Material: %1").arg(mat.name));
        m_material->setToolTip(0, tr("%1, %2\nDouble-click to change it.")
                                      .arg(mat.name, QString::fromStdString(units::formatDensity(
                                                         mat.density, m_document->model().units))));
    } else {
        m_material->setText(0, tr("Material (none)"));
        m_material->setToolTip(0, tr("No material yet: mass properties show volume and area only.\n"
                                     "Double-click to pick one."));
    }
    {
        const size_t count = m_document ? m_document->model().equations.size() : 0;
        const QStringList errors = m_document ? doc::equationProblems(m_document->model()) : QStringList();
        m_equations->setText(0, count == 0 ? tr("Equations") : tr("Equations (%1)").arg(count));
        m_equations->setForeground(0, errors.isEmpty() ? palette().color(QPalette::Text) : QColor(0xc0, 0x39, 0x2b));
        m_equations->setToolTip(0, errors.isEmpty()
                                       ? tr("Global variables and equations that drive dimensions.\nDouble-click to edit them.")
                                       : errors.join(QLatin1Char('\n')));
    }

    int count = 0;
    if (m_document) {
        const QColor hidden = palette().color(QPalette::Disabled, QPalette::Text);
        for (const doc::Body& body : m_document->model().bodies) {
            auto* item = new QTreeWidgetItem(body.isSurface() ? m_surfaces : m_bodies);
            item->setText(0, body.name);
            item->setIcon(0, icon(QStringLiteral("tree-body"), body.name));
            item->setData(0, kIdRole, QStringLiteral("body"));
            item->setData(0, kBodyRole, body.id);
            item->setFlags(item->flags() | Qt::ItemIsEditable);
            QString tip = body.sourceFile.isEmpty() ? body.name : tr("%1\nImported from %2").arg(body.name, body.sourceFile);
            if (body.stock) {
                tip += tr("\n%1 · %2 mm").arg(QString::fromStdString(body.stock->section.name))
                                            .arg(body.stock->length, 0, 'f', 2);
            }
            if (!body.visible) {
                item->setForeground(0, hidden);
                tip += tr("\n(hidden)");
            }
            item->setToolTip(0, tip);
            item->setSelected(selected.contains(body.id));
            ++count;
        }
    }
    if (m_document) {
        // The history after the origin: features in order, each feature's sketch under it, and
        // the rollback bar between what is built and what is rolled back.
        const doc::PartModel& model = m_document->model();
        m_root->removeChild(m_rollback);
        m_root->addChild(m_rollback);
        const int rollback = model.rollback;
        for (size_t i = 0; i < model.features.size(); ++i) {
            const doc::Feature& f = model.features[i];
            if (f.type == doc::FeatureType::Sketch && model.consumerOf(f.id)) {
                continue; // shown under its feature
            }
            QTreeWidgetItem* item = historyItem(f, nullptr);
            if (rollback >= 0 && static_cast<int>(i) >= rollback) {
                m_root->addChild(item); // below the bar
            } else {
                m_root->insertChild(m_root->indexOfChild(m_rollback), item);
            }
            m_historyItems << item;
            for (const QUuid& used : f.sketchesUsed()) {
                const doc::Feature* sketch = model.feature(used);
                if (sketch && sketch->type == doc::FeatureType::Sketch) { // a path may be a curve feature
                    historyItem(*sketch, item);
                }
            }
        }
        // Put the selection back.
        std::function<void(QTreeWidgetItem*)> reselect = [&](QTreeWidgetItem* item) {
            const QUuid id = !sketchId(item).isNull() ? sketchId(item) : featureId(item);
            if (!id.isNull() && (id == selectedSketchId || id == selectedFeatureId)) {
                item->setSelected(true);
            }
            for (int c = 0; c < item->childCount(); ++c) {
                reselect(item->child(c));
            }
        };
        for (QTreeWidgetItem* item : m_historyItems) {
            reselect(item);
        }
    }
    count -= m_surfaces->childCount();
    m_surfaces->setText(0, tr("Surface Bodies (%1)").arg(m_surfaces->childCount()));
    m_surfaces->setHidden(m_surfaces->childCount() == 0);
    m_bodies->setText(0, tr("Bodies (%1)").arg(count));
    m_bodies->setHidden(count == 0);
    applyFilter(m_filter->text());
    m_updating = false;
}

QTreeWidgetItem* FeatureTreePanel::historyItem(const doc::Feature& f, QTreeWidgetItem* parent) {
    const doc::PartModel& model = m_document->model();
    auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem();
    const QColor disabled = palette().color(QPalette::Disabled, QPalette::Text);
    const QString name = model.featureName(f);
    QString tip;
    if (f.type == doc::FeatureType::Sketch) {
        const doc::SketchFeature* sketch = model.sketch(f.id);
        QString prefix;
        QString state = tr("Fully defined");
        if (sketch->status == ::bl::sketch::SketchStatus::UnderDefined) {
            prefix = QStringLiteral("(-) ");
            state = tr("Under defined");
        } else if (sketch->status == ::bl::sketch::SketchStatus::OverDefined) {
            prefix = QStringLiteral("(+) ");
            state = tr("Over defined");
        }
        item->setText(0, prefix + name);
        item->setData(0, kIdRole, QStringLiteral("sketch"));
        item->setData(0, kSketchRole, sketch->id);
        tip = tr("%1 on %2\n%3. Double-click to edit.").arg(name, sketch->planeName, state);
        if (!sketch->visible) {
            item->setForeground(0, disabled);
        }
    } else {
        item->setText(0, name);
        item->setData(0, kIdRole, QStringLiteral("feature"));
        item->setData(0, kFeatureRole, f.id);
        tip = f.type == doc::FeatureType::Import ? tr("%1\nImported from %2").arg(name, f.import.sourceFile)
                                                 : tr("%1\nDouble-click to edit.").arg(name);
    }
    if (f.route && f.routed) {
        const auto length = [&](double mm) { return QString::fromStdString(units::formatLength(mm, model.units)); };
        tip = tr("%1 — Tools > Wire Cut Lengths").arg(name);
        for (const auto& w : f.route->wires) {
            const auto c = f.routed->cuts.value(w.id);
            tip += tr("\n%1   %2 + %3 + %4, slack %5%, step %6 → cut %7")
                       .arg(w.name, length(c.length), length(c.settings.start), length(c.settings.end),
                            QString::number(c.settings.slack), length(c.settings.step), length(c.cutLength));
        }
    }
    if (f.type == doc::FeatureType::Board && f.board) {
        tip = tr("%1\nBoard snapshot with %n part(s)", nullptr, int(f.board->placements.size())).arg(name);
        if (f.board->link) {
            tip += "\n" + QString::fromStdString(f.board->link->path);
            const auto status = board::sourceStatus(*f.board);
            if (!status.isEmpty()) {
                item->setText(0, tr("%1 (check source)").arg(name));
                tip += "\n" + status;
            }
            for (const auto& line : board::messages(*f.board)) tip += "\n" + line;
        }
        for (const auto& p : f.board->placements) {
            auto* child = new QTreeWidgetItem(item);
            const auto id = doc::boardPartId(f.id, p.identity());
            auto ref = QString::fromStdString(p.reference);
            if (p.guessed) ref = tr("%1 (guessed)").arg(ref);
            child->setText(0, p.value.empty() ? ref : tr("%1 · %2").arg(ref, QString::fromStdString(p.value)));
            child->setIcon(0, icon(QStringLiteral("tree-body"), ref));
            child->setToolTip(0, p.bottom ? tr("Bottom of the board") : tr("Top of the board"));
            if (const auto* body = model.body(id)) {
                child->setData(0, kIdRole, QStringLiteral("body"));
                child->setData(0, kBodyRole, id);
                if (!body->visible) child->setForeground(0, disabled);
            } else {
                child->setDisabled(true);
            }
        }
    }
    item->setIcon(0, icon(iconFor(f), name));
    item->setFlags(item->flags() | Qt::ItemIsEditable);
    switch (f.state) {
    case doc::FeatureState::Ok: break;
    case doc::FeatureState::Warning:
        item->setForeground(0, QColor(0xD0, 0x8A, 0x10));
        tip += QStringLiteral("\n") + f.message;
        break;
    case doc::FeatureState::Error:
        item->setForeground(0, QColor(0xD0, 0x30, 0x30));
        tip += QStringLiteral("\n") + f.message;
        break;
    case doc::FeatureState::Suppressed:
        item->setForeground(0, disabled);
        tip += tr("\n(suppressed)");
        break;
    case doc::FeatureState::RolledBack:
        item->setForeground(0, disabled);
        tip += tr("\n(rolled back)");
        break;
    }
    item->setToolTip(0, tip);
    return item;
}

void FeatureTreePanel::showFeatureMenu(QTreeWidgetItem* item, const QPoint& globalPos) {
    const QUuid id = featureId(item);
    const doc::Feature* f = m_document ? m_document->model().feature(id) : nullptr;
    if (!f) {
        return;
    }
    const doc::PartModel& model = m_document->model();
    const int index = model.featureIndex(id);
    QMenu menu(this);
    QAction* flat = nullptr;
    QAction* exportFlat = nullptr;
    if (f->type == doc::FeatureType::SheetMetal && f->sheet.kind == doc::SheetKind::Flat &&
        f->state == doc::FeatureState::Ok && f->after && f->after->flat) {
        flat = menu.addAction(tr("Show / hide flat pattern"));
        exportFlat = menu.addAction(tr("Export flat DXF…"));
    }
    QAction* edit = nullptr;
    if (f->type != doc::FeatureType::Import && f->type != doc::FeatureType::Sketch && f->type != doc::FeatureType::Board &&
        f->type != doc::FeatureType::Route) {
        edit = menu.addAction(icon(iconFor(*f)), tr("Edit Feature"));
    }
    QAction* rename = menu.addAction(tr("Rename"));
    rename->setShortcut(Qt::Key_F2);
    QAction* suppress = menu.addAction(f->suppressed ? tr("Unsuppress") : tr("Suppress"));
    menu.addSeparator();
    QAction* rollHere = menu.addAction(tr("Roll Back"));
    rollHere->setToolTip(tr("Move the rollback bar above this feature"));
    QAction* rollEnd = menu.addAction(tr("Roll to End"));
    rollEnd->setEnabled(model.rollback >= 0);
    menu.addSeparator();
    QAction* remove = menu.addAction(tr("Delete"));
    remove->setShortcut(QKeySequence::Delete);
    const bool suppressed = f->suppressed;
    QAction* chosen = menu.exec(globalPos);
    if (!chosen) {
        return;
    }
    if (chosen == flat) {
        emit flatPatternRequested(id);
    } else if (chosen == exportFlat) {
        const auto pattern = f->after->flat;
        const auto path = QFileDialog::getSaveFileName(this, tr("Export flat pattern"), {}, tr("DXF (*.dxf)"));
        if (!path.isEmpty()) {
            const auto bytes = drawing::dxfOf(*pattern);
            QSaveFile file(path);
            if (bytes.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
                !file.commit()) {
                QMessageBox::warning(this, tr("Flat pattern"), tr("Cannot save the DXF. Check the file path."));
            }
        }
    } else if (chosen == edit) {
        emit featureEditRequested(id);
    } else if (chosen == rename) {
        m_updating = true;
        item->setText(0, model.feature(id)->name);
        m_updating = false;
        m_tree->editItem(item);
    } else if (chosen == suppress) {
        emit featureSuppressRequested(id, !suppressed);
    } else if (chosen == rollHere) {
        emit rollbackRequested(index);
    } else if (chosen == rollEnd) {
        emit rollbackRequested(-1);
    } else if (chosen == remove) {
        emit featureDeleteRequested(id);
    }
}

QList<QUuid> FeatureTreePanel::selectedBodies() const {
    QList<QUuid> ids;
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) {
        const QUuid id = bodyId(item);
        if (!id.isNull()) {
            ids << id;
        }
    }
    return ids;
}

void FeatureTreePanel::setSelectedBodies(const QList<QUuid>& ids) {
    m_updating = true;
    m_tree->clearSelection();
    for (auto* folder : {m_bodies, m_surfaces}) {
        for (int i = 0; i < folder->childCount(); ++i) {
            auto* item = folder->child(i);
            item->setSelected(ids.contains(bodyId(item)));
        }
    }
    m_updating = false;
}

void FeatureTreePanel::showContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if (m_document && item && item == m_equations) {
        QMenu menu(this);
        QAction* edit = menu.addAction(icon(QStringLiteral("equations")), tr("Edit Equations…"));
        if (menu.exec(m_tree->viewport()->mapToGlobal(pos)) == edit) {
            emit equationsEditRequested();
        }
        return;
    }
    if (m_document && item && item == m_material) {
        QMenu menu(this);
        QAction* edit = menu.addAction(icon(QStringLiteral("tree-material")), tr("Edit Material…"));
        QAction* remove = menu.addAction(tr("Remove Material"));
        remove->setEnabled(m_document->model().material.isSet());
        QAction* chosen = menu.exec(m_tree->viewport()->mapToGlobal(pos));
        if (chosen == edit) {
            emit materialEditRequested();
        } else if (chosen == remove) {
            emit materialRemoveRequested();
        }
        return;
    }
    if (m_document && !featureId(item).isNull()) {
        showFeatureMenu(item, m_tree->viewport()->mapToGlobal(pos));
        return;
    }
    if (const QUuid sid = sketchId(item); m_document && !sid.isNull()) {
        const doc::SketchFeature* sketch = m_document->model().sketch(sid);
        if (!sketch) {
            return;
        }
        QMenu menu(this);
        QAction* edit = menu.addAction(icon(QStringLiteral("sketch")), tr("Edit Sketch"));
        QAction* rename = menu.addAction(tr("Rename"));
        rename->setShortcut(Qt::Key_F2);
        QAction* toggle = menu.addAction(sketch->visible ? tr("Hide") : tr("Show"));
        menu.addSeparator();
        QAction* remove = menu.addAction(tr("Delete"));
        remove->setShortcut(QKeySequence::Delete);
        const bool visible = sketch->visible;
        QAction* chosen = menu.exec(m_tree->viewport()->mapToGlobal(pos));
        if (chosen == edit) {
            emit sketchEditRequested(sid);
        } else if (chosen == rename) {
            m_updating = true;
            item->setText(0, m_document->model().sketch(sid)->name);
            m_updating = false;
            m_tree->editItem(item);
        } else if (chosen == toggle) {
            emit sketchVisibilityRequested(sid, !visible);
        } else if (chosen == remove) {
            emit sketchDeleteRequested(sid);
        }
        return;
    }
    if (!m_document || !item || bodyId(item).isNull()) {
        return;
    }
    if (!item->isSelected()) {
        m_tree->setCurrentItem(item);
    }
    const QList<QUuid> ids = selectedBodies();
    const doc::Body* first = m_document->model().body(bodyId(item));
    const bool visible = first && first->visible;

    QMenu menu(this);
    QAction* rename = menu.addAction(tr("Rename"));
    rename->setShortcut(Qt::Key_F2);
    rename->setEnabled(ids.size() == 1);
    QAction* toggle = menu.addAction(visible ? tr("Hide") : tr("Show"));
    QAction* color = menu.addAction(tr("Appearance…"));
    menu.addSeparator();
    QAction* remove = menu.addAction(tr("Delete"));
    remove->setShortcut(QKeySequence::Delete);

    QAction* chosen = menu.exec(m_tree->viewport()->mapToGlobal(pos));
    if (chosen == rename) {
        m_tree->editItem(item);
    } else if (chosen == toggle) {
        emit visibilityRequested(ids, !visible);
    } else if (chosen == color) {
        emit colorRequested(ids);
    } else if (chosen == remove) {
        emit deleteRequested(ids);
    }
}

bool FeatureTreePanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_tree && event->type() == QEvent::KeyPress) { // the inline editor gets its own keys
        const auto* key = static_cast<QKeyEvent*>(event);
        const QList<QUuid> ids = selectedBodies();
        if (!ids.isEmpty() && key->key() == Qt::Key_Delete) {
            emit deleteRequested(ids);
            return true;
        }
        if (const QUuid sid = selectedSketch(); !sid.isNull() && key->key() == Qt::Key_Delete) {
            emit sketchDeleteRequested(sid);
            return true;
        }
        if (const QUuid fid = selectedFeature(); !fid.isNull() && key->key() == Qt::Key_Delete) {
            emit featureDeleteRequested(fid);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void FeatureTreePanel::applyFilter(const QString& text) {
    // An item stays visible if it or any child matches; parents of matches stay visible too.
    std::function<bool(QTreeWidgetItem*)> visit = [&](QTreeWidgetItem* item) {
        bool any = text.isEmpty() || item->text(0).contains(text, Qt::CaseInsensitive);
        for (int i = 0; i < item->childCount(); ++i) {
            any = visit(item->child(i)) || any;
        }
        if (item != m_root) {
            item->setHidden(!any || ((item == m_bodies || item == m_surfaces) && item->childCount() == 0));
        }
        return any;
    };
    visit(m_root);
}

QString featureIconName(const doc::Feature& f) { return iconFor(f); }

} // namespace bl::ui
