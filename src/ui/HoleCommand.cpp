#include "ui/HoleCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace bl::ui {
namespace {

Quantity_Color rgb(int r, int g, int b) { return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB); }

// Metric clearance holes (normal fit) and the recesses for socket head and countersunk screws.
struct HoleSize {
    const char* name;
    double clearance, counterbore, counterboreDepth, countersink;
};
constexpr HoleSize kSizes[] = {
    {"M2", 2.4, 4.4, 2.4, 4.6},       {"M2.5", 2.9, 5.4, 2.9, 5.7},     {"M3", 3.4, 6.5, 3.4, 6.9},
    {"M4", 4.5, 8.0, 4.4, 9.2},       {"M5", 5.5, 10.0, 5.4, 11.4},     {"M6", 6.6, 11.0, 6.4, 13.7},
    {"M8", 9.0, 15.0, 8.6, 18.2},     {"M10", 11.0, 18.0, 10.6, 22.7},  {"M12", 13.5, 20.0, 12.6, 27.2},
    {"M16", 17.5, 26.0, 16.6, 34.0},  {"M20", 22.0, 33.0, 20.6, 40.7},
};

bool sameSize(double a, double b) { return std::abs(a - b) < 1e-6; }

// The model state a feature at `index` of the history builds on.
const doc::BuildState* stateFor(const doc::PartModel& m, int index) {
    static const doc::BuildState empty;
    if (index <= 0 || m.features.empty()) {
        return &empty;
    }
    const doc::Feature& f = m.features[static_cast<size_t>(std::min<int>(index, static_cast<int>(m.features.size())) - 1)];
    return f.after ? f.after.get() : &empty;
}

} // namespace

HoleCommand::HoleCommand(CommandHost& host, const QUuid& sketch, const QUuid& editing)
    : InteractiveCommand(host), m_editing(editing) {
    m_params.sketch = sketch;
    if (const doc::Document* d = host.activeDocument(); d && !editing.isNull()) {
        if (const doc::Feature* f = d->model().feature(editing)) {
            m_params = f->hole;
        }
    }
}

void HoleCommand::start() {
    buildPanel();
    preview();
}

void HoleCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

int HoleCommand::sizeIndex() const {
    for (size_t i = 0; i < std::size(kSizes); ++i) {
        const HoleSize& s = kSizes[i];
        const bool match = sameSize(m_params.diameter, s.clearance) &&
                           (m_params.type != doc::HoleType::Counterbore ||
                            (sameSize(m_params.counterboreDiameter, s.counterbore) &&
                             sameSize(m_params.counterboreDepth, s.counterboreDepth))) &&
                           (m_params.type != doc::HoleType::Countersink || sameSize(m_params.countersinkDiameter, s.countersink));
        if (match) {
            return static_cast<int>(i) + 1;
        }
    }
    return 0;
}

void HoleCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    const Units u = m_host.units();
    const doc::Document* d = m_host.activeDocument();
    const doc::SketchFeature* sketch = d ? d->model().sketch(m_params.sketch) : nullptr;
    panel.setMessage(tr("Drills a hole at each point of %1 (or at the centres of its circles), into the material. "
                        "Add points to the sketch for more holes.")
                         .arg(sketch ? sketch->name : tr("(no sketch)")));

    PanelGroup* kind = panel.addGroup(tr("Hole Type"));
    m_type = kind->addChoice(tr("Type"), {tr("Simple"), tr("Counterbore"), tr("Countersink")},
                             static_cast<int>(m_params.type));
    connect(m_type, &QComboBox::currentIndexChanged, this,
            [this](int i) { setType(static_cast<doc::HoleType>(std::clamp(i, 0, 2))); });
    QStringList sizes{tr("Custom")};
    for (const HoleSize& s : kSizes) {
        sizes << tr("%1 clearance").arg(QLatin1String(s.name));
    }
    m_size = kind->addChoice(tr("Size"), sizes, sizeIndex());
    m_size->setToolTip(tr("Fills in the hole and the recess for a metric screw; change any value for a custom size"));
    connect(m_size, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i > 0 && i <= static_cast<int>(std::size(kSizes))) {
            setSize(QLatin1String(kSizes[i - 1].name));
        }
    });

    PanelGroup* size = panel.addGroup(tr("Size"));
    const auto length = [&](const QString& label, double& value, double min) {
        LengthField* field = size->addLength(label, value, u);
        field->setRange(min, 1e5);
        connect(field, &LengthField::valueChanged, this, [this, &value](double mm) {
            if (mm > 0.0) {
                value = mm;
                if (m_size) {
                    const QSignalBlocker block(m_size);
                    m_size->setCurrentIndex(sizeIndex());
                }
                preview();
            }
        });
    };
    length(tr("Diameter"), m_params.diameter, 0.01);
    if (m_params.type == doc::HoleType::Counterbore) {
        length(tr("Counterbore diameter"), m_params.counterboreDiameter, 0.01);
        length(tr("Counterbore depth"), m_params.counterboreDepth, 0.01);
    } else if (m_params.type == doc::HoleType::Countersink) {
        length(tr("Countersink diameter"), m_params.countersinkDiameter, 0.01);
        auto* angle = new QDoubleSpinBox;
        angle->setRange(1.0, 179.0);
        angle->setDecimals(std::clamp(u.angleDecimals, 0, 4));
        angle->setSuffix(QStringLiteral("°"));
        angle->setValue(m_params.countersinkAngle);
        size->addRow(tr("Countersink angle"), angle);
        connect(angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) {
            m_params.countersinkAngle = degrees;
            preview();
        });
    }

    PanelGroup* end = panel.addGroup(tr("End Condition"));
    m_end = end->addChoice(tr("End"), {tr("Blind"), tr("Through All")}, m_params.throughAll ? 1 : 0);
    connect(m_end, &QComboBox::currentIndexChanged, this, [this](int i) { setThroughAll(i == 1); });
    m_depth = end->addLength(tr("Depth"), m_params.depth, u);
    m_depth->setRange(0.01, 1e5);
    m_depth->setEnabled(!m_params.throughAll);
    connect(m_depth, &LengthField::valueChanged, this, [this](double mm) { setDepth(mm); });
    auto* tip = new QDoubleSpinBox;
    tip->setRange(0.0, 179.0);
    tip->setDecimals(std::clamp(u.angleDecimals, 0, 4));
    tip->setSuffix(QStringLiteral("°"));
    tip->setSpecialValueText(tr("Flat"));
    tip->setValue(m_params.tipAngle);
    tip->setEnabled(!m_params.throughAll);
    tip->setToolTip(tr("The angle across the point a drill leaves at the bottom; 0 for a flat bottom"));
    end->addRow(tr("Drill point"), tip);
    connect(tip, &QDoubleSpinBox::valueChanged, this, [this](double degrees) {
        m_params.tipAngle = degrees;
        preview();
    });
    m_reverse = end->addCheck(tr("Reverse direction"), m_params.reverse);
    m_reverse->setToolTip(tr("Drill out of the sketch's side instead of into the material behind it"));
    connect(m_reverse, &QCheckBox::toggled, this, [this](bool on) { setReverse(on); });
    m_building = false;
}

void HoleCommand::setType(doc::HoleType type) {
    m_params.type = type;
    buildPanel();
    preview();
}

void HoleCommand::setSize(const QString& name) {
    for (const HoleSize& s : kSizes) {
        if (name == QLatin1String(s.name)) {
            m_params.diameter = s.clearance;
            m_params.counterboreDiameter = s.counterbore;
            m_params.counterboreDepth = s.counterboreDepth;
            m_params.countersinkDiameter = s.countersink;
            buildPanel();
            preview();
            return;
        }
    }
}

void HoleCommand::setThroughAll(bool on) {
    m_params.throughAll = on;
    buildPanel();
    preview();
}

void HoleCommand::setDepth(double mm) {
    if (mm <= 0.0) {
        return;
    }
    m_params.depth = mm;
    if (m_depth && m_depth->value() != mm) {
        const QSignalBlocker block(m_depth);
        m_depth->setValue(mm);
    }
    preview();
}

void HoleCommand::setReverse(bool on) {
    m_params.reverse = on;
    if (m_reverse && m_reverse->isChecked() != on) {
        const QSignalBlocker block(m_reverse);
        m_reverse->setChecked(on);
    }
    preview();
}

doc::PartModel HoleCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->hole = m_params;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Hole;
        f.name = tr("Hole%1").arg(++next.holeCount);
        f.hole = m_params;
        *featureId = f.id;
        if (next.rollback >= 0 && next.rollback <= static_cast<int>(next.features.size())) {
            next.features.insert(next.features.begin() + next.rollback, f);
            ++next.rollback;
        } else {
            next.features.push_back(f);
        }
        if (doc::SketchFeature* s = next.sketch(m_params.sketch)) {
            s->visible = false; // the holes show where the points are
        }
    }
    doc::rebuild(next, &d->model());
    return next;
}

void HoleCommand::preview() {
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    m_holes = 0;
    const doc::PartModel& m = d->model();
    const doc::SketchFeature* sketch = m.sketch(m_params.sketch);
    if (!sketch) {
        showPreviewMessage(tr("The sketch for the holes is gone."));
        return;
    }
    const int index = m_editing.isNull() ? (m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size()))
                                         : m.featureIndex(m_editing);
    QString why;
    const std::vector<kernel::NamedShape> tools =
        doc::holeTools(*sketch, m_params, *stateFor(m, index), "preview", nullptr, &why);
    if (tools.empty()) {
        showPreviewMessage(why.isEmpty() ? tr("No hole meets a body.") : why);
        return;
    }
    QUuid id;
    const doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    showPreviewMessage(f ? f->message : QString());
    BRep_Builder builder;
    TopoDS_Compound shapes;
    builder.MakeCompound(shapes);
    for (const kernel::NamedShape& tool : tools) {
        builder.Add(shapes, tool.shape);
    }
    m_holes = static_cast<int>(tools.size());
    Handle(AIS_Shape) shown = new AIS_Shape(shapes);
    shown->SetColor(rgb(235, 110, 70));
    shown->SetTransparency(0.45);
    shown->SetDisplayMode(AIS_Shaded);
    view->viewer()->showTemporary(shown);
}

void HoleCommand::finish() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
    }
}

bool HoleCommand::accept() {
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

void HoleCommand::cancel() { finish(); }

} // namespace bl::ui
