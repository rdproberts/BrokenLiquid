#include "ui/electrical/ConnectionCommand.h"

#include "doc/Connection.h"
#include "doc/Document.h"
#include "doc/FindPins.h"
#include "doc/PointFile.h"
#include "doc/Rebuild.h"
#include "ui/AxisPointCommand.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/electrical/ConnectionMarker.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>
#include <QSpinBox>
#include <QTableWidget>

#include <algorithm>

namespace bl::ui {
namespace {

const Quantity_Color kPreview(0.96, 0.78, 0.24, Quantity_TOC_sRGB);

QSpinBox* addCount(PanelGroup* group, const QString& label, int value, int least = 1) {
    auto* box = new QSpinBox;
    box->setRange(least, doc::kMostPins);
    box->setValue(value);
    group->addRow(label, box);
    return box;
}

// The diameter of a round face or edge, 0 for anything else.
double roundness(const TopoDS_Shape& shape) {
    if (shape.ShapeType() == TopAbs_EDGE) {
        const BRepAdaptor_Curve c(TopoDS::Edge(shape));
        return c.GetType() == GeomAbs_Circle ? 2.0 * c.Circle().Radius() : 0.0;
    }
    if (shape.ShapeType() == TopAbs_FACE) {
        const BRepAdaptor_Surface s(TopoDS::Face(shape));
        return s.GetType() == GeomAbs_Cylinder ? 2.0 * s.Cylinder().Radius() : 0.0;
    }
    return 0.0;
}

} // namespace

ConnectionCommand::ConnectionCommand(CommandHost& host, doc::ConnectionKind kind, const QUuid& editing)
    : InteractiveCommand(host), m_editing(editing) {
    m_params.kind = kind;
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    int index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing);
    if (f) {
        m_params = f->connection;
        index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = index > 0 && m.features[static_cast<size_t>(index - 1)].after
                   ? m.features[static_cast<size_t>(index - 1)].after
                   : empty;
    if (f) {
        m_outByHand = true;
        m_upByHand = !(doc::upFor(m_params, *m_before) == m_params.up);
    }
}

void ConnectionCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    m_selecting = true;
    view->viewer()->clearSelection();
    view->viewer()->setSelectionFilter(true, true, true);
    if (!m_editing.isNull()) {
        // Show the model as the feature found it, so its corners, edges and faces can be picked.
        std::vector<doc::Body> bodies;
        const doc::PartModel& m = m_host.activeDocument()->model();
        for (const doc::BuiltBody& b : m_before->bodies) {
            doc::Body body;
            body.id = b.id;
            body.shape = b.shape.shape;
            body.named = b.shape;
            if (const doc::Body* shown = m.body(b.id)) {
                body.color = shown->color;
                body.visible = shown->visible;
            }
            bodies.push_back(std::move(body));
        }
        view->setBodiesOverride(std::move(bodies));
    }
    m_selecting = false;
    changed();
}

void ConnectionCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

void ConnectionCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    std::ranges::fill(m_box, nullptr);
    panel.setMessage(isClip() ? tr("Click the hole or the ring that the wires pass through.")
                              : tr("Click the end of the first pin or the edge of its hole. For more pins, click the one "
                                   "in the far corner and say how many there are."));

    const auto source = m_host.activeDocument()->filePath();
    const bool canStore = doc::pointSource(source) && (m_editing.isNull() || !m_params.beside.isEmpty());
    if (!isClip() || canStore) {
        auto* group = panel.addGroup(tr("Connector"));
        if (!isClip()) {
            auto* find = new QPushButton(tr("Find pins…"));
            group->addRow({}, find);
            connect(find, &QPushButton::clicked, this, [this] { findPins(); });
        }
        if (canStore) {
            auto* keep = group->addCheck(tr("Save points separately"), !m_params.beside.isEmpty() && QFileInfo(m_params.beside) == QFileInfo(source));
            keep->setToolTip(tr("Save on OK beside the source, or in your points folder if it is read-only. "
                                "Keep positions as numbers and leave the source file alone."));
            keep->setEnabled(m_editing.isNull());
            connect(keep, &QCheckBox::toggled, this, [this, source](bool on) {
                m_params.beside = on ? source : QString();
                preview();
            });
        }
    }
    addPlace(panel.addGroup(isClip() ? tr("Place") : tr("First Pin")), First, tr("Face, edge or corner"), m_params.at);
    if (!isClip()) {
        addPins();
    }
    PanelGroup* directions = panel.addGroup(tr("Directions"));
    addDirection(directions, Out, isClip() ? tr("Along") : tr("Out"), m_params.out, m_outByHand);
    addDirection(directions, Up, tr("Up"), m_params.up, m_upByHand);

    const Units& units = m_host.activeDocument()->units();
    PanelGroup* wires = panel.addGroup(tr("Wires"));
    LengthField* straight = wires->addLength(tr("Straight for"), m_params.straight, units);
    straight->setRange(0.0, 1e5);
    straight->setToolTip(isClip() ? tr("How far wires run straight on both sides of the clip")
                                  : tr("How far a wire runs straight before it bends"));
    connect(straight, &LengthField::valueChanged, this, [this](double mm) {
        m_params.straight = mm;
        preview();
    });
    if (isClip()) {
        LengthField* largest = wires->addLength(tr("Largest bundle"), m_params.largest, units);
        largest->setRange(0.0, 1e5);
        largest->setToolTip(tr("The thickest bundle the clip holds. 0: not known"));
        connect(largest, &LengthField::valueChanged, this, [this](double mm) {
            m_params.largest = mm;
            preview();
        });
    } else {
        auto* allowance = wires->addLength(tr("Insertion allowance"), m_params.allowance, units);
        allowance->setRange(0, 1e5);
        allowance->setToolTip(tr("Extra wire inside this connector, beyond the pin position"));
        connect(allowance, &LengthField::valueChanged, this, [this](double mm) {
            m_params.allowance = mm;
            preview();
        });
    }
    m_building = false;
    updateBoxes();
}

void ConnectionCommand::addPlace(PanelGroup* group, Box box, const QString& hint, doc::PointParams& place) {
    const doc::PartModel& model = m_host.activeDocument()->model();
    const Units& units = m_host.activeDocument()->units();
    m_box[box] = group->addSelectionBox(hint, 1);
    connect(m_box[box], &SelectionBox::activated, this, [this, box] { setActiveBox(box); });
    if (!m_before->points.empty()) {
        QStringList names{tr("Click or type")};
        std::vector<QUuid> ids{QUuid()};
        int current = 0;
        for (const doc::BuiltPoint& p : m_before->points) {
            if (const doc::Feature* f = model.feature(p.id)) {
                if (place.kind == doc::PointKind::Reference && place.ref.feature == p.id) {
                    current = static_cast<int>(ids.size());
                }
                ids.push_back(p.id);
                names << f->name;
            }
        }
        QComboBox* at = group->addChoice(tr("At"), names, current);
        connect(at, &QComboBox::currentIndexChanged, this, [this, ids, &place](int i) {
            doc::fix(place, *m_before);
            if (i > 0) {
                place.kind = doc::PointKind::Reference;
                place.ref = {};
                place.ref.feature = ids[static_cast<size_t>(i)];
            }
            buildPanel();
            changed();
        });
    }
    if (place.ref.edge || place.ref.face) {
        QCheckBox* follow = group->addCheck(tr("Follow the model"), place.kind == doc::PointKind::Reference);
        follow->setToolTip(tr("On: it moves with the face or edge that was clicked. Off: it stays at these numbers, "
                              "whatever happens to the body, which is right for a body that came from a file."));
        connect(follow, &QCheckBox::toggled, this, [this, &place](bool on) {
            place.kind = on ? doc::PointKind::Reference : doc::PointKind::Coordinates;
            buildPanel();
            changed();
        });
    }
    if (place.kind == doc::PointKind::Coordinates) {
        const std::pair<const char*, double*> axes[]{{"X", &place.x}, {"Y", &place.y}, {"Z", &place.z}};
        for (const auto& [name, value] : axes) {
            LengthField* field = group->addLength(QString::fromLatin1(name), *value, units);
            connect(field, &LengthField::valueChanged, this, [this, value = value](double mm) {
                *value = mm;
                changed();
            });
        }
    }
    const auto drop = [this, box, &place] {
        place = {};
        m_activeBox = box;
        buildPanel();
        changed();
    };
    connect(m_box[box], &SelectionBox::clearRequested, this, drop);
    connect(m_box[box], &SelectionBox::removeRequested, this, drop);
}

// Keep the candidate visible in the part until it is accepted or cancelled.
void ConnectionCommand::findPins(bool demo) {
    const auto groups = doc::findPins(*m_before);
    if (groups.empty()) {
        m_host.showStatus(tr("No repeated round or square ends found. Pick the first and last pins instead."), 7000);
        return;
    }
    const auto saved = m_params;
    const auto use = [&](int i, const std::vector<int>& omit, bool flip) {
        m_params = groups[size_t(i)].take(omit, flip, saved.order);
        m_params.straight = saved.straight;
        m_params.allowance = saved.allowance;
        m_params.firstNumber = saved.firstNumber;
        m_params.beside = saved.beside;
        m_params.pins = saved.pins; // names and signals go by the count
        preview();
    };
    if (demo) {
        use(0, {}, false);
    } else {
        QDialog dialog(&m_host.panel());
        dialog.setWindowTitle(tr("Find pins"));
        auto* form = new QVBoxLayout(&dialog);
        auto* list = new QListWidget;
        for (const auto& g : groups) {
            auto kind = g.hole ? g.round ? tr("round holes") : tr("square holes")
                               : g.round ? tr("round ends") : tr("square ends");
            auto layout = g.ring ? tr("ring") : tr("%1 × %2").arg(g.rows).arg(g.columns);
            const auto& first = g.ends.front().at;
            list->addItem(tr("%1 %2, %3, pitch %4 mm\nFirst at (%5, %6, %7) mm")
                              .arg(g.ends.size()).arg(kind, layout).arg(g.pitch, 0, 'g', 5)
                              .arg(first.X()).arg(first.Y()).arg(first.Z()));
        }
        form->addWidget(list);
        auto* reverse = new QCheckBox(tr("Reverse the wire direction"));
        form->addWidget(reverse);
        form->addWidget(new QLabel(tr("Clear pins to leave them out. The remaining pins are counted in order.")));
        auto* pins = new QListWidget;
        form->addWidget(pins);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        form->addWidget(buttons);
        auto show = [&] {
            std::vector<int> omit;
            for (int i = 0; i < pins->count(); ++i)
                if (pins->item(i)->checkState() != Qt::Checked) omit.push_back(i);
            bool any = int(omit.size()) < pins->count();
            buttons->button(QDialogButtonBox::Ok)->setEnabled(any);
            if (any) use(list->currentRow(), omit, reverse->isChecked());
        };
        connect(list, &QListWidget::currentRowChanged, &dialog, [&](int i) {
            if (i < 0) return;
            QSignalBlocker block(pins);
            pins->clear();
            const auto& group = groups[size_t(i)];
            for (const auto& end : group.ends) {
                auto label = tr("Row %1, column %2     (%3, %4, %5) mm")
                    .arg(end.row + 1).arg(end.column + 1).arg(end.at.X()).arg(end.at.Y()).arg(end.at.Z());
                auto* item = new QListWidgetItem(label, pins);
                item->setCheckState(Qt::Checked);
            }
            show();
        });
        connect(pins, &QListWidget::itemChanged, &dialog, show);
        connect(reverse, &QCheckBox::toggled, &dialog, show);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        list->setCurrentRow(0);
        dialog.move(m_host.panel().mapToGlobal(QPoint(0, 0)));
        if (!dialog.exec()) {
            m_params = saved;
            preview();
            return;
        }
    }
    m_outByHand = m_upByHand = true;
    m_activeBox = First;
    buildPanel();
    preview();
}

void ConnectionCommand::addPins() {
    PanelGroup* group = m_host.panel().addGroup(tr("Pins"));
    QSpinBox* perRow = addCount(group, tr("In a row"), m_params.perRow);
    QSpinBox* rows = addCount(group, tr("Rows"), m_params.rows);
    if (!m_params.seats.empty()) {
        perRow->setEnabled(false);
        rows->setEnabled(false);
        group->addText(tr("%1 measured pins. Find pins again to change the group.").arg(m_params.seats.size()));
    }
    // The table and the box of the far corner come and go with the number of pins; the box typed in stays.
    const auto counted = [this](int doc::ConnectionParams::*what, int value) {
        const int before = doc::pinCount(m_params);
        m_params.*what = value;
        if ((before > 1) != (doc::pinCount(m_params) > 1)) {
            m_activeBox = doc::pinCount(m_params) > 1 ? Last : First;
        }
        buildPanel();
        changed();
    };
    connect(perRow, &QSpinBox::editingFinished, this, [this, perRow, counted] {
        if (!m_building && perRow->value() != m_params.perRow) {
            counted(&doc::ConnectionParams::perRow, perRow->value());
        }
    });
    connect(rows, &QSpinBox::editingFinished, this, [this, rows, counted] {
        if (!m_building && rows->value() != m_params.rows) {
            counted(&doc::ConnectionParams::rows, rows->value());
        }
    });
    const int count = doc::pinCount(m_params);
    if (count > 1 && m_params.seats.empty()) {
        addPlace(group, Last, m_params.rows > 1 ? tr("The pin in the far corner") : tr("The last pin"), m_params.corner);
    }
    if (m_params.rows > 1) {
        QComboBox* order = group->addChoice(tr("Counted"), {tr("Row by row"), tr("From row to row (zigzag)"), tr("Round, there and back")},
                                            static_cast<int>(m_params.order));
        connect(order, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_params.order = static_cast<doc::PinOrder>(std::clamp(i, 0, 2));
            preview();
        });
    }
    QSpinBox* first = addCount(group, tr("First number"), m_params.firstNumber, 0);
    connect(first, &QSpinBox::valueChanged, this, [this](int value) {
        m_params.firstNumber = value;
        preview();
    });

    // What each pin is called and carries. An empty number is counted.
    auto* table = new QTableWidget(std::min(count, 1000), 3);
    table->setObjectName(QStringLiteral("connectionPins"));
    table->setHorizontalHeaderLabels({tr("Number"), tr("Name"), tr("Signal")});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setFixedHeight(std::min(table->rowCount() + 1, 9) * table->verticalHeader()->defaultSectionSize() + 4);
    for (int i = 0; i < table->rowCount(); ++i) {
        const doc::PinData pin = static_cast<size_t>(i) < m_params.pins.size() ? m_params.pins[static_cast<size_t>(i)] : doc::PinData{};
        auto* number = new QTableWidgetItem(pin.number.isEmpty() ? QString::number(m_params.firstNumber + i) : pin.number);
        table->setItem(i, 0, number);
        table->setItem(i, 1, new QTableWidgetItem(pin.name));
        table->setItem(i, 2, new QTableWidgetItem(pin.signal));
    }
    connect(first, &QSpinBox::valueChanged, table, [this, table](int value) {
        const QSignalBlocker quiet(table);
        for (int i = 0; i < table->rowCount(); ++i) {
            if (static_cast<size_t>(i) >= m_params.pins.size() || m_params.pins[static_cast<size_t>(i)].number.isEmpty()) {
                table->item(i, 0)->setText(QString::number(value + i));
            }
        }
    });
    connect(table, &QTableWidget::cellChanged, this, [this, table](int row, int column) {
        if (m_params.pins.size() <= static_cast<size_t>(row)) {
            m_params.pins.resize(static_cast<size_t>(row) + 1);
        }
        doc::PinData& pin = m_params.pins[static_cast<size_t>(row)];
        const QString text = table->item(row, column)->text().trimmed();
        const QString counted = QString::number(m_params.firstNumber + row);
        if (column == 0) {
            pin.number = text == counted ? QString() : text;
            if (text.isEmpty()) {
                const QSignalBlocker quiet(table);
                table->item(row, 0)->setText(counted);
            }
        } else {
            (column == 1 ? pin.name : pin.signal) = text;
        }
        preview();
    });
    group->addRow({}, table);
}

void ConnectionCommand::addDirection(PanelGroup* group, Box box, const QString& label, doc::Heading& heading, bool& byHand) {
    QStringList names{tr("From the picks"), tr("X axis"), tr("Y axis"), tr("Z axis"), tr("Clicked edge or face")};
    int current = byHand ? 4 : 0;
    for (int i = 0; i < 3 && byHand; ++i) {
        std::array<double, 3> unit{};
        unit[static_cast<size_t>(i)] = 1.0;
        if (!heading.ref && heading.along == unit) {
            current = i + 1;
        }
    }
    QComboBox* along = group->addChoice(label, names, current);
    connect(along, &QComboBox::currentIndexChanged, this, [this, box, &heading, &byHand](int i) {
        byHand = i > 0;
        if (i >= 1 && i <= 3) {
            heading = {};
            heading.along = {};
            heading.along[static_cast<size_t>(i - 1)] = 1.0;
        }
        m_activeBox = i == 4 ? box : m_activeBox;
        buildPanel();
        changed();
    });
    m_box[box] = group->addSelectionBox(tr("Edge or face"), 1);
    m_box[box]->setVisible(current == 4);
    connect(m_box[box], &SelectionBox::activated, this, [this, box] { setActiveBox(box); });
    QCheckBox* flip = group->addCheck(tr("Flip"), heading.flip);
    connect(flip, &QCheckBox::toggled, this, [this, &heading, &byHand](bool on) {
        heading.flip = on;
        byHand = true; // what was found stays, the other way round
        buildPanel();
        changed();
    });
}

void ConnectionCommand::updateBoxes() {
    const doc::PartModel& model = m_host.activeDocument()->model();
    const doc::PointParams* places[]{&m_params.at, &m_params.corner};
    for (int i = 0; i < 2; ++i) {
        if (m_box[i]) {
            const QString text = pointRefText(places[i]->ref, model);
            m_box[i]->setEntries(text.isEmpty() ? QStringList{} : QStringList{text});
        }
    }
    const doc::Heading* headings[]{&m_params.out, &m_params.up};
    for (int i = 0; i < 2; ++i) {
        const auto& ref = headings[i]->ref;
        m_box[Out + i]->setEntries(!ref ? QStringList{} : ref->edge ? QStringList{tr("Edge<1>")} : ref->face ? QStringList{tr("Face<1>")} : QStringList{});
    }
    for (int k = 0; k < BoxCount; ++k) {
        if (m_box[k]) {
            m_box[k]->setActive(k == m_activeBox);
        }
    }
}

void ConnectionCommand::setActiveBox(Box box) {
    m_activeBox = box;
    updateBoxes();
}

void ConnectionCommand::setPins(int perRow, int rows, doc::PinOrder order) {
    m_params.perRow = perRow;
    m_params.rows = rows;
    m_params.order = order;
    buildPanel();
    changed();
}

bool ConnectionCommand::pickShape(const QUuid& bodyId, const TopoDS_Shape& shape) {
    const auto body = std::ranges::find(m_before->bodies, bodyId, &doc::BuiltBody::id);
    if (body == m_before->bodies.end() || shape.IsNull()) {
        return false;
    }
    const doc::PartModel& model = m_host.activeDocument()->model();
    QString why;
    if (m_activeBox == First || m_activeBox == Last) {
        doc::PointParams place;
        place.kind = doc::PointKind::Reference;
        const std::optional<doc::PointRef> r = pointRefFor(*body, shape);
        if (r) {
            place.ref = *r;
        }
        const std::optional<gp_Pnt> at = r ? doc::pointOf(place, *m_before, &why) : std::nullopt;
        if (!at) {
            m_host.showStatus(why.isEmpty() ? tr("That gives no point: pick a face, an edge or a corner.") : why, 6000);
            return false;
        }
        m_params.seats.clear();
        place.x = at->X(), place.y = at->Y(), place.z = at->Z();
        if (doc::namedByFile(model, *r)) {
            place.kind = doc::PointKind::Coordinates;
        }
        if (m_activeBox == Last) {
            m_params.corner = place;
        } else {
            m_params.at = place;
            if (isClip() && m_params.largest == 0.0) {
                m_params.largest = roundness(shape);
            }
            if (!isClip() && m_params.corner == doc::PointParams{}) { // on to the last pin, should there be more
                m_activeBox = Last;
            }
        }
    } else {
        doc::AxisRef r;
        if (shape.ShapeType() == TopAbs_EDGE) {
            r.edge = kernel::edgeReferenceTo(body->shape, TopoDS::Edge(shape));
        } else if (shape.ShapeType() == TopAbs_FACE) {
            r.face = kernel::referenceTo(body->shape, TopoDS::Face(shape));
        } else {
            m_host.showStatus(tr("Pick an edge or a face for a direction."), 6000);
            return false;
        }
        if (!doc::resolveAxis(r, *m_before, &why)) {
            m_host.showStatus(why, 6000);
            return false;
        }
        doc::Heading& heading = m_activeBox == Out ? m_params.out : m_params.up;
        heading.ref = r;
        if (doc::namedByFile(model, r)) {
            doc::fix(heading, *m_before);
        }
        (m_activeBox == Out ? m_outByHand : m_upByHand) = true;
    }
    if (m_activeBox == Last && m_params.corner.ref.isSet() && doc::pinCount(m_params) == 1) {
        m_params.perRow = 2; // there is another pin: the number of them is still to be said
    }
    buildPanel();
    changed();
    return true;
}

void ConnectionCommand::selectionChanged() {
    DocumentView* view = m_selecting ? nullptr : m_host.activeView();
    const std::vector<render::OcctViewer::Pick> picks = view ? view->viewer()->selection() : std::vector<render::OcctViewer::Pick>{};
    if (picks.empty()) {
        return;
    }
    const render::OcctViewer::Pick pick = picks.back();
    m_selecting = true;
    view->viewer()->clearSelection();
    m_selecting = false;
    pickShape(view->bodyOf(pick.object), pick.shape);
}

void ConnectionCommand::changed() {
    if (m_building || m_done) {
        return;
    }
    if (!m_outByHand && m_params.at.ref.isSet()) {
        if (std::optional<doc::Heading> out = doc::outOf(m_params.at.ref, *m_before)) {
            if (m_params.at.kind == doc::PointKind::Coordinates) {
                doc::fix(*out, *m_before);
            }
            m_params.out = *out;
        }
    }
    if (!m_upByHand) {
        m_params.up = doc::upFor(m_params, *m_before);
    }
    preview();
}

doc::ConnectionParams ConnectionCommand::resolvedPins() const {
    auto params = m_params;
    if (!params.beside.isEmpty()) {
        doc::fix(params.at, *m_before);
        doc::fix(params.corner, *m_before);
        doc::fix(params.out, *m_before);
        doc::fix(params.up, *m_before);
    }
    if (m_params.at.ref.isSet() && m_params.corner.ref.isSet() && params.at.kind == doc::PointKind::Coordinates &&
        params.corner.kind == doc::PointKind::Coordinates) doc::measurePins(params, *m_before);
    if (!params.beside.isEmpty()) {
        // What was on pins and has not been moved still belongs there, although they are gone.
        const doc::Feature* f = m_editing.isNull() ? nullptr : m_host.activeDocument()->model().feature(m_editing);
        const bool there = f && f->connection.onEnds && f->connection.at == params.at && f->connection.corner == params.corner &&
                           f->connection.seats == params.seats;
        params.onEnds = there || doc::onPinEnds(params, *m_before);
    }
    return params;
}

doc::PartModel ConnectionCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    auto params = resolvedPins();
    for (doc::PointParams* place : {&params.at, &params.corner}) {
        if (place->kind == doc::PointKind::Coordinates) {
            place->ref = {}; // only the numbers count
        }
    }
    if (static_cast<int>(params.pins.size()) > doc::pinCount(params)) {
        params.pins.resize(static_cast<size_t>(doc::pinCount(params)));
    }
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->connection = params;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Connection;
        f.name = isClip() ? tr("Clip%1").arg(++next.clipCount) : tr("Connection%1").arg(++next.connectionCount);
        f.connection = params;
        *featureId = f.id;
        if (next.rollback >= 0 && next.rollback <= static_cast<int>(next.features.size())) {
            next.features.insert(next.features.begin() + next.rollback, f);
            ++next.rollback;
        } else {
            next.features.push_back(f);
        }
    }
    doc::rebuild(next, &d->model());
    return next;
}

void ConnectionCommand::preview() {
    DocumentView* view = m_host.activeView();
    if (!view || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    QString why;
    const auto built = doc::connectionOf(resolvedPins(), *m_before, &why);
    showPreviewMessage(why);
    if (built) {
        Bnd_Box box;
        for (const doc::BuiltBody& b : m_before->bodies) {
            BRepBndLib::Add(b.shape.shape, box);
        }
        view->viewer()->showTemporary(new ConnectionMarker(*built, box, kPreview, true));
    }
}

void ConnectionCommand::finish() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        m_selecting = true;
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool ConnectionCommand::accept() {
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
    const QString name = f->name;
    if (!d->transact(m_editing.isNull() ? tr("New %1").arg(name) : tr("Edit %1").arg(name), [&next](doc::PartModel& m) {
            m = next;
            return true;
        }) && !d->editError().isEmpty()) {
        m_host.showStatus(d->editError(), 8000);
        return false;
    }
    finish();
    m_host.showStatus(m_editing.isNull() ? tr("%1 added.").arg(name) : tr("%1 changed.").arg(name));
    return true;
}

void ConnectionCommand::cancel() { finish(); }

} // namespace bl::ui
