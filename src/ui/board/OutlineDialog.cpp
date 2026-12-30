#include "ui/board/OutlineDialog.h"

#include "board/Design.h"
#include "board/Lengths.h"
#include "board/Parts.h"
#include "core/Settings.h"
#include "doc/EdgeProjection.h"
#include "doc/PartModel.h"
#include "sketch/Sketch.h"
#include "ui/PropertyPanel.h"
#include "ui/Theme.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

using board::FormLoop;
using planar::Point;

// --- the picture --------------------------------------------------------------------------------------------

FormPicture::FormPicture(const board::Design& design, QWidget* parent) : QWidget(parent), m_design(design) { setMinimumSize(420, 320); }

void FormPicture::set(const board::FormStart* start) {
    m_shape = {};
    m_areas.clear();
    if (start && start->sketch) {
        m_shape = board::shapeOf(*start->sketch, start->holes);
        for (const board::FormStart::Area& area : start->areas) {
            auto& rings = m_areas.emplace_back();
            for (const FormLoop& loop : board::closedLoops(*area.sketch)) {
                rings.push_back(loop.ring);
            }
        }
    }
    update();
}

void FormPicture::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(18, 24, 33));
    p.drawRoundedRect(rect(), 6, 6);
    const auto add = [](QPainterPath& path, const planar::Ring& ring) {
        QPolygonF points;
        for (const Point at : ring) {
            points << QPointF(planar::toMm(at.x), planar::toMm(at.y));
        }
        path.addPolygon(points);
        path.closeSubpath();
    };
    QPainterPath edge, holes, areas, loose, parts;
    edge.setFillRule(Qt::OddEvenFill), areas.setFillRule(Qt::OddEvenFill);
    for (const FormLoop& loop : m_shape.loops) {
        add(loop.kind == FormLoop::Kind::Hole ? holes : edge, loop.ring);
    }
    for (const board::FormLine& line : m_shape.loose) {
        const auto points = line.centre ? line.clockwise ? board::arcPoints(*line.centre, line.to, line.from) : board::arcPoints(*line.centre, line.from, line.to)
                                        : std::vector<Point>{line.from, line.to};
        QPolygonF along;
        for (const Point at : points) {
            along << QPointF(planar::toMm(at.x), planar::toMm(at.y));
        }
        loose.addPolygon(along);
    }
    for (const auto& rings : m_areas) {
        for (const planar::Ring& ring : rings) {
            add(areas, ring);
        }
    }
    const board::Parts all(m_design);
    for (const board::Placement& placed : m_design.layout.placements) {
        const QList<Point> around = all.courtyard(placed);
        add(parts, planar::Ring(around.begin(), around.end()));
    }
    const QRectF shape = edge.boundingRect() | holes.boundingRect() | loose.boundingRect();
    const QColor muted(140, 155, 172);
    if (shape.isEmpty()) {
        p.setPen(muted);
        p.drawText(rect(), Qt::AlignCenter, tr("Nothing is chosen yet."));
        return;
    }
    const QRectF within = shape | areas.boundingRect() | parts.boundingRect();
    const QRectF room = QRectF(rect()).adjusted(28, 24, -28, -44);
    const double scale = std::min({room.width() / std::max(within.width(), 0.01), room.height() / std::max(within.height(), 0.01), 40.0});
    p.save();
    p.translate(room.center());
    p.scale(scale, -scale);
    p.translate(-within.center());
    const auto thin = [scale](const QColor& c, double pixels, Qt::PenStyle style = Qt::SolidLine) { return QPen(c, pixels / scale, style); };
    p.setPen(Qt::NoPen);
    p.fillPath(edge, QColor(24, 80, 74));
    p.setBrush(Qt::NoBrush);
    p.setPen(thin(QColor(150, 170, 185, 150), 1.0));
    p.drawPath(parts);
    p.setPen(thin(QColor(240, 200, 80), 1.6));
    p.drawPath(edge);
    p.setPen(thin(QColor(255, 92, 72), 1.6));
    p.drawPath(loose);
    p.setPen(thin(QColor(240, 200, 80), 1.6));
    p.setBrush(QColor(12, 16, 22));
    p.drawPath(holes);
    p.setBrush(QColor(255, 120, 90, 45));
    p.setPen(thin(QColor(255, 120, 90), 1.2, Qt::DashLine));
    p.drawPath(areas);
    p.restore();
    const board::BoardUnit unit = m_design.units.system == UnitSystem::Inch ? board::BoardUnit::Mil : board::BoardUnit::Millimetre;
    p.setPen(muted);
    p.drawText(QRectF(rect()).adjusted(12, 0, -12, -10), Qt::AlignHCenter | Qt::AlignBottom,
               tr("%1 × %2").arg(board::shown(planar::fromMm(shape.width()), unit, false), board::shown(planar::fromMm(shape.height()), unit)));
}

// --- the dialog ---------------------------------------------------------------------------------------------

OutlineDialog::OutlineDialog(const board::Design& design, std::vector<Part> parts, QWidget* parent) : QDialog(parent), m_design(design), m_parts(std::move(parts)) {
    setWindowTitle(tr("New Outline"));
    auto* all = new QVBoxLayout(this);
    auto* across = new QHBoxLayout;
    auto* left = new QVBoxLayout;
    m_from = new QComboBox(this);
    m_from->addItems({tr("Rectangle"), tr("DXF file"), tr("Board file"), tr("Face of a part")}); // in the order of From
    auto* top = new QFormLayout;
    top->addRow(tr("From"), m_from);
    left->addLayout(top);
    m_pages = new QStackedWidget(this);
    left->addWidget(m_pages, 1);

    auto* rectangle = new QWidget(this);
    auto* numbers = new QFormLayout(rectangle);
    numbers->setContentsMargins(0, 0, 0, 0);
    const board::RectangleForm usual;
    const auto field = [&](const QString& name, planar::Length value, const QString& tip) {
        auto* box = new LengthField(rectangle);
        box->setUnits(m_design.units);
        box->setRange(0.0, planar::toMm(board::kBoardLimit));
        box->setValue(planar::toMm(value));
        box->setToolTip(tip);
        numbers->addRow(name, box);
        connect(box, &LengthField::valueChanged, this, &OutlineDialog::work);
        return box;
    };
    m_width = field(tr("Width"), usual.width, tr("From the left edge to the right one"));
    m_height = field(tr("Height"), usual.height, tr("From the lower edge to the upper one"));
    m_radius = field(tr("Corner radius"), usual.radius, tr("0: sharp corners"));
    m_hole = field(tr("Hole diameter"), usual.hole, tr("One hole in each corner. 0: no holes"));
    m_inset = field(tr("Holes from the edge"), usual.inset, tr("From the edges to the middle of the holes"));
    m_pages->addWidget(rectangle);
    m_pages->addWidget(filePage(From::Dxf));
    m_pages->addWidget(filePage(From::BoardFile));

    auto* faces = new QWidget(this);
    auto* rows = new QVBoxLayout(faces);
    rows->setContentsMargins(0, 0, 0, 0);
    m_part = new QComboBox(faces);
    for (const Part& part : m_parts) {
        m_part->addItem(part.name);
    }
    m_sides = new QListWidget(faces);
    rows->addWidget(m_part);
    rows->addWidget(new QLabel(m_parts.empty() ? tr("Open the part first.") : tr("Its flat faces:"), faces));
    rows->addWidget(m_sides, 1);
    m_part->setVisible(!m_parts.empty());
    m_sides->setVisible(!m_parts.empty());
    if (m_parts.empty()) {
        rows->addStretch(1);
    }
    connect(m_part, &QComboBox::currentIndexChanged, this, &OutlineDialog::choosePart);
    connect(m_sides, &QListWidget::currentRowChanged, this, &OutlineDialog::work);
    m_pages->addWidget(faces);

    across->addLayout(left, 2);
    m_picture = new FormPicture(m_design, this);
    across->addWidget(m_picture, 5);
    all->addLayout(across, 1);
    m_said = new QLabel(this);
    m_said->setWordWrap(true);
    m_said->setMinimumHeight(3 * fontMetrics().height()); // so that nothing jumps when it says something
    m_said->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    all->addWidget(m_said);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_ok = buttons->addButton(tr("Use as Outline"), QDialogButtonBox::AcceptRole);
    m_ok->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    all->addWidget(buttons);
    connect(m_from, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_pages->setCurrentIndex(index);
        work();
    });
    choosePart();
    resize(860, 500);
}

QWidget* OutlineDialog::filePage(From from) {
    const bool dxf = from == From::Dxf;
    auto* page = new QWidget(this);
    auto* rows = new QVBoxLayout(page);
    rows->setContentsMargins(0, 0, 0, 0);
    auto* choose = new QPushButton(tr("Choose File…"), page);
    auto* name = new QLabel(tr("No file is chosen."), page);
    name->setWordWrap(true);
    auto* what = new QLabel(dxf ? tr("Lines, arcs and curves of the drawing become the outline. The outermost closed line is the edge.")
                                : tr("Outline, cut-outs, holes and keep-outs of the board are taken over. Parts and copper are not."),
                            page);
    what->setWordWrap(true);
    rows->addWidget(choose, 0, Qt::AlignLeft);
    rows->addWidget(name);
    rows->addWidget(what);
    rows->addStretch(1);
    (dxf ? m_dxfName : m_boardName) = name;
    connect(choose, &QPushButton::clicked, this, [this, from, dxf] {
        const QString folder = QString::fromStdString(Settings::global().get<std::string>("files.lastDir", ""));
        const QString file = QFileDialog::getOpenFileName(this, dxf ? tr("DXF File") : tr("Board File"), folder,
                                                          dxf ? tr("DXF drawings (*.dxf)") : tr("Board files (*_pcb *.emn *.bdf);;All files (*)"));
        if (!file.isEmpty()) {
            begin(from, file);
        }
    });
    return page;
}

void OutlineDialog::begin(From from, const QString& file) {
    if (!file.isEmpty()) {
        (from == From::Dxf ? m_dxf : m_board) = file;
        (from == From::Dxf ? m_dxfName : m_boardName)->setText(QFileInfo(file).fileName());
    }
    m_from->setCurrentIndex(static_cast<int>(from));
    work();
}

std::vector<OutlineDialog::Part::Side> OutlineDialog::flatSides(const doc::PartModel& part, const std::vector<TopoDS_Face>& selected) {
    struct Found {
        Part::Side side;
        bool chosen;
        double area;
    };
    std::vector<Found> found;
    for (const doc::Body& body : part.bodies) {
        TopTools_IndexedMapOfShape faces;
        TopExp::MapShapes(body.shape, TopAbs_FACE, faces);
        for (int i = 1; i <= faces.Extent(); ++i) {
            const TopoDS_Face face = TopoDS::Face(faces(i));
            if (!kernel::planeOfFace(face)) {
                continue;
            }
            GProp_GProps mass;
            BRepGProp::SurfaceProperties(face, mass);
            const bool chosen = std::ranges::any_of(selected, [&](const TopoDS_Face& s) { return s.IsSame(face); });
            found.push_back({{body.name, face}, chosen, mass.Mass()});
        }
    }
    std::ranges::stable_sort(found, [](const Found& a, const Found& b) { return std::pair(a.chosen, a.area) > std::pair(b.chosen, b.area); });
    if (found.size() > 100) { // the rest are chamfers and ribs
        found.resize(100);
    }
    std::vector<Part::Side> out;
    for (Found& f : found) {
        const QString area = tr("%1 mm²").arg(f.area, 0, 'f', f.area < 10.0 ? 2 : 0);
        out.push_back({f.chosen ? tr("%1, %2 (selected)").arg(f.side.name, area) : tr("%1, %2").arg(f.side.name, area), f.side.face});
    }
    return out;
}

void OutlineDialog::choosePart() {
    {
        const QSignalBlocker quiet(m_sides);
        m_sides->clear();
        if (const int part = m_part->currentIndex(); part >= 0) {
            for (const Part::Side& side : m_parts[static_cast<std::size_t>(part)].sides) {
                m_sides->addItem(side.name);
            }
            m_sides->setCurrentRow(0);
        }
    }
    work();
}

void OutlineDialog::work() {
    m_start = {};
    QString wrong; // why it cannot be taken
    switch (static_cast<From>(m_from->currentIndex())) {
    case From::Rectangle: {
        const board::RectangleForm form{planar::fromMm(m_width->value()), planar::fromMm(m_height->value()), planar::fromMm(m_radius->value()),
                                        planar::fromMm(m_hole->value()), planar::fromMm(m_inset->value())};
        m_inset->setEnabled(form.hole > 0);
        wrong = board::problemWith(form);
        if (wrong.isEmpty()) {
            m_start.sketch = std::make_shared<sketch::Sketch>(board::rectangleOf(form));
        }
        break;
    }
    case From::Dxf:
        if (!m_dxf.isEmpty()) {
            m_start = board::formFromFile(m_dxf);
        }
        break;
    case From::BoardFile:
        if (!m_board.isEmpty()) {
            m_start = board::formFromFile(m_board);
        }
        break;
    case From::Face:
        if (const int part = m_part->currentIndex(), side = m_sides->currentRow(); part >= 0 && side >= 0) {
            m_start = board::formFromSketch(doc::outlineOf(m_parts[static_cast<std::size_t>(part)].sides[static_cast<std::size_t>(side)].face));
        }
        break;
    }
    QStringList said;
    if (wrong.isEmpty()) {
        wrong = m_start.error;
    }
    if (!wrong.isEmpty()) {
        said << wrong;
    }
    said += m_start.notes;
    if (m_start.sketch) {
        // It may be taken as it is and put right in the sketch, so what is wrong with it does not stop anybody.
        if (const board::FormShape shape = board::shapeOf(*m_start.sketch, m_start.holes); !shape.faults.isEmpty()) {
            board::Design shown;
            shown.units = m_design.units;
            shown.form.shape = std::make_shared<const board::FormShape>(shape);
            for (const board::Fault& fault : shape.faults.first(std::min<qsizetype>(2, shape.faults.size()))) {
                said << board::textOf(fault, shown);
            }
            if (shape.faults.size() > 2) {
                said << tr("And %n more. All are marked in the layout.", nullptr, static_cast<int>(shape.faults.size() - 2));
            }
        }
        if (!m_design.form.outline.isNull()) {
            said << tr("It takes the place of the outline there is.");
        }
    }
    m_said->setText(said.join(QLatin1Char('\n')));
    m_ok->setEnabled(m_start.sketch != nullptr);
    m_picture->set(m_start.sketch ? &m_start : nullptr);
}

} // namespace bl::ui
