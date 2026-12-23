#include "ui/AnalysisCommand.h"

#include "doc/Document.h"
#include "render/AnalysisDisplay.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PrimitiveCommand.h"
#include "ui/PropertyPanel.h"
#include "ui/SectionCommand.h"

#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace bl::ui {
namespace {

QString swatch(const QColor& c) {
    return QStringLiteral("<span style='background-color:%1'>&nbsp;&nbsp;&nbsp;</span>").arg(c.name());
}

} // namespace

void AnalysisCommand::start() {
    const auto& model = m_host.activeDocument()->model();
    auto& panel = m_host.panel();
    m_controls = panel.addGroup(tr("Display"));
    m_mode = m_controls->addChoice(tr("Show"), {tr("Zebra stripes"), tr("Curvature map"),
                                               tr("Curvature comb"), tr("Draft analysis"),
                                               tr("Minimum distance"), tr("Deviation")});
    for (int i = 0; i < 2; ++i) {
        auto* box = m_controls->addChoice(i == 0 ? tr("First") : tr("Second"), {});
        m_body[i] = box;
        for (const auto& body : model.bodies) {
            box->addItem(body.name, body.id);
        }
        box->setCurrentIndex(i);
        connect(box, &QComboBox::currentIndexChanged, this, [this, i] {
            m_next = 1 - i;
            preview();
        });
    }
    const auto number = [&](const QString& label, double initial, double lo, double hi, int decimals) {
        auto* spin = new QDoubleSpinBox;
        spin->setDecimals(decimals);
        spin->setRange(lo, hi);
        spin->setValue(initial);
        spin->setKeyboardTracking(false);
        m_controls->addRow(label, spin);
        connect(spin, &QDoubleSpinBox::valueChanged, this, &AnalysisCommand::preview);
        return spin;
    };
    m_width = number(tr("Stripe width"), 20, 2, 128, 0);
    m_direction = number(tr("Direction (°)"), 0, -180, 180, 1);
    m_curvature = m_controls->addChoice(tr("Curvature"), {tr("Mean"), tr("Gaussian"),
                                                         tr("Smallest"), tr("Largest")});
    m_scale = number(tr("Comb scale (%)"), 100, 1, 1000, 0);
    m_pull = m_controls->addChoice(tr("Pull"), {tr("Z / Front"), tr("Y / Top"), tr("X / Right")});
    m_directions = {gp_Dir(0, 0, 1), gp_Dir(0, 1, 0), gp_Dir(1, 0, 0)};
    const auto addDirection = [&](const QUuid& id, const gp_Dir& dir) {
        if (auto* f = model.feature(id)) {
            m_pull->addItem(model.featureName(*f));
            m_directions.push_back(dir);
        }
    };
    for (const auto& plane : model.planes) {
        addDirection(plane.id, plane.axes.Direction());
    }
    for (const auto& axis : model.axes) {
        addDirection(axis.id, axis.axis.Direction());
    }
    m_angle = number(tr("Draft (°)"), 3, 0, 89.99, 2);
    m_result = panel.addGroup(tr("Result"))->addText();
    m_result->setTextFormat(Qt::RichText);
    connect(m_mode, &QComboBox::currentIndexChanged, this, &AnalysisCommand::changeMode);
    connect(m_curvature, &QComboBox::currentIndexChanged, this, &AnalysisCommand::preview);
    connect(m_pull, &QComboBox::currentIndexChanged, this, &AnalysisCommand::preview);
    changeMode();
}

void AnalysisCommand::changeMode() {
    const int mode = m_mode->currentIndex();
    auto* form = m_controls->form();
    form->setRowVisible(m_width, mode == Zebra);
    form->setRowVisible(m_direction, mode == Zebra);
    form->setRowVisible(m_curvature, mode == Curvature);
    form->setRowVisible(m_scale, mode == Comb);
    form->setRowVisible(m_pull, mode == Draft);
    form->setRowVisible(m_angle, mode == Draft);
    form->setRowVisible(m_body[0], mode != Comb && mode != Zebra);
    form->setRowVisible(m_body[1], mode == Distance || mode == Deviation);
    for (int i = 0; i < 2; ++i) {
        if (!m_picks[i].IsNull()) {
            QSignalBlocker block(m_body[i]);
            m_body[i]->removeItem(m_body[i]->count() - 1);
            m_body[i]->setCurrentIndex(i);
            m_picks[i].Nullify();
        }
    }
    m_next = 0;
    auto* viewer = m_host.activeView()->viewer();
    viewer->clearSelection();
    viewer->setSelectionFilter(mode == Distance || mode == Draft, mode == Distance || mode == Comb, false);
    preview();
}

void AnalysisCommand::selectionChanged() {
    if (!m_result) {
        return;
    }
    auto* view = m_host.activeView();
    const auto picks = view->viewer()->selection();
    if (picks.empty()) {
        return;
    }
    const auto& pick = picks.back();
    const auto id = view->bodyOf(pick.object);
    if (id.isNull() || pick.shape.IsNull()) {
        return;
    }
    const int mode = m_mode->currentIndex();
    if (mode == Draft) {
        const auto plane = kernel::planeOfFace(pick.shape);
        if (!plane) {
            m_host.showStatus(tr("Pick a flat face for the pull direction."));
            return;
        }
        if (m_pull->findData(true) < 0) {
            m_pull->addItem(tr("Picked face"), true);
            m_directions.push_back(plane->Axis().Direction());
        }
        m_directions.back() = plane->Axis().Direction();
        QSignalBlocker block(m_pull);
        m_pull->setCurrentIndex(m_pull->count() - 1);
    } else if (mode == Comb && pick.shape.ShapeType() == TopAbs_EDGE) {
        m_edge = pick.shape;
    } else if (mode == Distance) {
        auto* box = m_body[m_next];
        QSignalBlocker block(box);
        auto& shape = m_picks[m_next];
        if (!shape.IsNull()) {
            box->removeItem(box->count() - 1);
        }
        shape = pick.shape;
        const QString label = shape.ShapeType() == TopAbs_EDGE ? tr("Edge on %1") : tr("Face on %1");
        box->addItem(label.arg(box->itemText(box->findData(id))));
        box->setCurrentIndex(box->count() - 1);
        m_next = 1 - m_next;
    } else if (mode == Curvature || mode == Deviation) {
        auto* box = m_body[mode == Curvature ? 0 : m_next];
        QSignalBlocker block(box);
        box->setCurrentIndex(box->findData(id));
        m_next = 1 - m_next;
    }
    view->viewer()->clearSelection();
    preview();
}

TopoDS_Shape AnalysisCommand::operand(int index) const {
    const auto id = m_body[index]->currentData().toUuid();
    if (const auto* body = m_host.activeDocument()->model().body(id)) {
        return body->shape;
    }
    return m_picks[index];
}

void AnalysisCommand::preview() {
    m_ready = false;
    m_host.activeView()->viewer()->clearTemporary();
    try {
        draw(static_cast<Mode>(m_mode->currentIndex()));
    } catch (const Standard_Failure&) {
        m_result->setText(tr("The shape could not be measured. Check the geometry."));
    } catch (const std::exception& e) {
        m_result->setText(tr(e.what()).toHtmlEscaped());
    }
}

void AnalysisCommand::draw(Mode mode) {
    auto* view = m_host.activeView();
    auto* viewer = view->viewer();
    const auto length = [&](double mm) {
        return QString::fromStdString(units::formatLength(mm, m_host.units()));
    };
    auto& panel = m_host.panel();
    panel.setMessage({});
    if (mode == Zebra) {
        BRep_Builder builder;
        TopoDS_Compound visible;
        builder.MakeCompound(visible);
        bool any = false;
        for (const auto& body : m_host.activeDocument()->model().bodies) {
            if (body.visible) {
                builder.Add(visible, body.shape);
                any = true;
            }
        }
        if (!any) {
            m_result->setText(tr("Show a body to inspect its reflections."));
            return;
        }
        viewer->showTemporary(render::zebra(visible, static_cast<int>(m_width->value()), m_direction->value()));
        m_result->setText(tr("Turn the part and follow the reflected stripes across adjoining faces."));
    } else if (mode == Comb) {
        panel.setMessage(tr("Pick a model edge. Longer teeth indicate higher curvature."));
        if (m_edge.IsNull()) {
            m_result->setText(tr("No edge picked."));
            return;
        }
        const auto teeth = kernel::curvatureComb(TopoDS::Edge(m_edge), 48);
        double peak = 0;
        for (const auto& tooth : teeth) {
            peak = std::max(peak, tooth.curvature.Magnitude());
        }
        Bnd_Box box;
        const double size = view->bounds(box) ? std::sqrt(box.SquareExtent()) : 10;
        const double scale = peak > 0 ? size * 0.001 * m_scale->value() / peak : 0;
        viewer->showTemporary(render::combLines(teeth, scale));
        m_result->setText(tr("Peak curvature %1 mm⁻¹").arg(peak, 0, 'g', 5));
    } else if (mode == Distance) {
        panel.setMessage(m_next == 0 ? tr("Choose bodies or pick the first face or edge.")
                                     : tr("Choose bodies or pick the second face or edge."));
        const auto a = operand(0), b = operand(1);
        if (a.IsNull() || b.IsNull()) {
            m_result->setText(tr("Choose two bodies, faces or edges."));
            return;
        }
        const auto pair = kernel::measurePair(a, b);
        if (!pair.valid) {
            m_result->setText(tr("The closest points could not be found."));
            return;
        }
        viewer->showTemporary(render::closestPoints(pair));
        m_result->setText(tr("Minimum distance <b>%1</b>").arg(length(pair.distance)));
    } else if (mode == Draft) {
        panel.setMessage(tr("Choose a pull direction or pick a flat face to use its outward normal."));
        const auto shape = operand(0);
        const auto groups = kernel::draftAnalysis(shape, m_directions[m_pull->currentIndex()], m_angle->value());
        viewer->showTemporary(render::draftMap(shape, groups));
        const QString labels[] = {tr("Positive"), tr("Negative"), tr("Too little"), tr("Straddling")};
        QStringList rows;
        for (size_t i = 0; i < groups.size(); ++i) {
            rows << QStringLiteral("%1 %2 <b>%3</b>").arg(swatch(render::draftColor(i)), labels[i])
                        .arg(groups[i].size());
        }
        m_result->setText(rows.join(QStringLiteral("<br>")));
    } else {
        const bool deviation = mode == Deviation;
        const auto kind = static_cast<kernel::CurvatureKind>(m_curvature->currentIndex());
        if (deviation) {
            panel.setMessage(tr("Distances are sampled on the first body to the surface of the second. Less than zero is inside it."));
        }
        const auto field = deviation ? kernel::deviation(operand(0), operand(1), true)
                                     : kernel::curvatureMap(operand(0), kind);
        viewer->showTemporary(render::colorMap(field));
        const auto format = [&](double value) {
            if (deviation) {
                return length(value);
            }
            return (kind == kernel::CurvatureKind::Gaussian ? tr("%1 mm⁻²") : tr("%1 mm⁻¹"))
                .arg(value, 0, 'g', 5);
        };
        const bool uniform = field.maximum - field.minimum <= 1e-12;
        QString scale;
        for (int i = 0; i <= 8; ++i) {
            scale += swatch(render::scaleColor(uniform ? 0.5 : i / 8.0));
        }
        QString result = tr("%1<br>Low %2<br>High %3").arg(scale, format(field.minimum), format(field.maximum));
        if (deviation) {
            result += tr("<br>Mean %1<br>RMS %2").arg(length(field.mean), length(field.rms));
        }
        m_result->setText(result);
    }
    m_ready = true;
}

void AnalysisCommand::cancel() {
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
    }
}

bool AnalysisCommand::demo(const TopoDS_Shape& edge) {
    m_edge = edge;
    for (auto mode : {Zebra, Curvature, Comb, Distance, Deviation, Draft}) {
        m_mode->setCurrentIndex(mode);
        if (!m_ready) {
            spdlog::warn("Analysis display failed: {}", m_result->text().toStdString());
            return false;
        }
    }
    return true;
}

void MainWindow::runAnalysisDemo() {
    auto* document = activeDocument();
    if (!document) {
        return;
    }
    for (auto kind : {doc::PrimitiveKind::Cylinder, doc::PrimitiveKind::Box}) {
        doc::PrimitiveParams params;
        params.kind = kind;
        params.merge = false;
        params.x = kind == doc::PrimitiveKind::Box ? 22 : 0;
        startCommand(std::make_unique<PrimitiveCommand>(*this, kind));
        if (auto* cmd = dynamic_cast<PrimitiveCommand*>(m_command.get())) {
            cmd->setParams(params);
            finishCommand(true);
        }
    }
    const auto& bodies = document->model().bodies;
    if (bodies.size() != 2) {
        return;
    }
    activeView()->viewer()->fitAll();
    startCommand(std::make_unique<SectionCommand>(*this));
    auto* names = panel().findChild<QComboBox*>(QStringLiteral("sectionNames"));
    auto* save = panel().findChild<QPushButton*>(QStringLiteral("saveSection"));
    auto* remove = panel().findChild<QPushButton*>(QStringLiteral("deleteSection"));
    if (!names || !save || !remove) {
        return;
    }
    const auto name = tr("Centre cut");
    names->setEditText(name);
    save->click();
    if (!document->model().sections.contains(name)) {
        return;
    }
    names->setCurrentIndex(names->findText(name));
    names->activated(names->currentIndex());
    remove->click();
    finishCommand(true);
    if (!activeView()->section() || document->model().sections.contains(name)) {
        return;
    }
    toggleSection();
    spdlog::info("part-analysis: saved, recalled and deleted a section");
    startCommand(std::make_unique<AnalysisCommand>(*this));
    auto* tool = dynamic_cast<AnalysisCommand*>(m_command.get());
    TopExp_Explorer edges(bodies.front().shape, TopAbs_EDGE);
    if (tool && edges.More() && tool->demo(edges.Current())) {
        spdlog::info("part-analysis: checked six analysis displays on two bodies");
    }
}

} // namespace bl::ui
