#include "ui/Manufacturing.h"

#include "assembly/AssemblyDocument.h"
#include "doc/Board.h"
#include "doc/Document.h"
#include "exchange/Slicer.h"
#include "ui/DocumentView.h"

#include <AIS_PointCloud.hxx>
#include <BRep_Tool.hxx>
#include <Graphic3d_ArrayOfPoints.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <gp_Lin.hxx>
#include <Prs3d_PointAspect.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace bl::ui {
namespace {

template<class F>
void attempt(QWidget* parent, F action) {
    try {
        action();
    } catch (const Standard_Failure& e) {
        QMessageBox::warning(parent, QObject::tr("Manufacturing"), QString::fromUtf8(e.what()));
    } catch (const std::exception& e) {
        QMessageBox::warning(parent, QObject::tr("Manufacturing"), QString::fromUtf8(e.what()));
    }
}

void replace(DocumentView* view, doc::Scan scan) {
    view->document()->transact(QObject::tr("Point cloud"), [&](auto& model) {
        model.scan = std::move(scan);
        return true;
    });
}

class ScanDialog : public QDialog {
public:
    explicit ScanDialog(DocumentView* view) : QDialog(view), m_view(view) {
        setWindowTitle(tr("Point Cloud"));
        setAttribute(Qt::WA_DeleteOnClose);
        auto* layout = new QVBoxLayout(this);
        auto button = [&](QString name, auto action) {
            auto* b = new QPushButton(name);
            layout->addWidget(b);
            connect(b, &QPushButton::clicked, this, [this, action] { attempt(this, action); });
            return b;
        };
        m_info = new QLabel;
        layout->addWidget(m_info);
        button(tr("Insert or replace…"), [this] {
            const auto path = QFileDialog::getOpenFileName(this, tr("Insert Point Cloud"), {},
                tr("Point clouds (*.xyz *.txt *.ply *.pcd)"));
            if (path.isEmpty()) return;
            replace(m_view, doc::readCloud(path));
            m_view->viewer()->fitAll();
        });
        m_pick = button(tr("Pick pairs"), [this] {
            m_source.reset();
            m_pairs.clear();
            prompt();
        });
        m_pick->setCheckable(true);
        m_align = button(tr("Align and refine"), [this] {
            if (m_source || (!m_pairs.empty() && m_pairs.size() < 3)) {
                m_info->setText(tr("Complete at least three point pairs first."));
                return;
            }
            const auto aligned = doc::alignCloud(model(), m_pairs, 40);
            replace(m_view, aligned.scan);
            m_view->viewer()->fitAll();
            QString text = tr("Within %1 mm (RMS), at most %2 mm").arg(aligned.rms, 0, 'g', 3).arg(aligned.maximum, 0, 'g', 3);
            if (aligned.outliers > 0) {
                text += tr("\n%n stray point(s) left out", nullptr, int(aligned.outliers));
            }
            if (!aligned.settled) {
                text += tr("\nStill moving: align again to go on.");
            }
            if (!aligned.doubt.isEmpty()) {
                text += QLatin1Char('\n') + aligned.doubt;
            }
            m_info->setWordWrap(true);
            m_info->setText(text);
        });
        m_compare = button(tr("Compare to faces"), [this] {
            auto c = doc::compareCloud(model());
            m_view->displayScan(&c);
            m_info->setText(tr("Blue 0 to red %1 mm\nMean %2 mm, RMS %3 mm\nUp to %4 mm outside and %5 mm inside")
                                .arg(c.maximum, 0, 'g', 5).arg(c.mean, 0, 'g', 5).arg(c.rms, 0, 'g', 5).arg(c.outside, 0, 'g', 5).arg(c.inside, 0, 'g', 5));
        });
        button(tr("Restore point colours"), [this] { m_view->displayScan(); });
        m_remove = button(tr("Remove scan"), [this] { replace(m_view, {}); });
        connect(view->document(), &doc::DocumentBase::modelChanged, this, [this] { reset(); });
        view->viewer()->installEventFilter(this);
        reset();
    }

private:
    const doc::PartModel& model() const { return m_view->document()->model(); }

    void reset() {
        m_source.reset();
        m_pairs.clear();
        m_pick->setChecked(false);
        for (auto* b : {m_align, m_compare, m_pick, m_remove}) b->setEnabled(bool(model().scan));
        prompt();
    }

    void prompt() {
        if (m_pick->isChecked()) {
            m_info->setText(m_source ? tr("Pick the matching vertex or point on a face.")
                                     : tr("%1 pairs. Pick a scan point.").arg(m_pairs.size()));
        } else {
            const auto& scan = model().scan;
            m_info->setText(scan ? tr("%1 · %2 points\nPick at least three pairs or refine the current pose.")
                                       .arg(scan->name).arg(scan->points.size())
                                 : tr("Insert a reference scan in millimetres."));
        }
    }

    // The scan is excluded from ordinary modelling selections. During alignment
    // each click snaps to a sample or vertex within a small screen radius.
    bool eventFilter(QObject* object, QEvent* e) override {
        if (object != m_view->viewer() || !m_pick->isChecked() || !model().scan ||
            (e->type() != QEvent::MouseButtonPress && e->type() != QEvent::MouseButtonRelease)) return false;
        auto* mouse = static_cast<QMouseEvent*>(e);
        if (mouse->button() != Qt::LeftButton) return false;
        if (e->type() == QEvent::MouseButtonRelease) return true;
        const double scale = m_view->viewer()->devicePixelRatioF();
        std::optional<gp_Pnt> best;
        double limit = 12;
        const auto& view = m_view->viewer()->view();
        const auto consider = [&](const gp_Pnt& p) {
            int x, y;
            view->Convert(p.X(), p.Y(), p.Z(), x, y);
            const double distance = std::hypot(x / scale - mouse->position().x(),
                                               y / scale - mouse->position().y());
            if (distance < limit) {
                best = p;
                limit = distance;
            }
        };
        if (!m_source) {
            for (const auto& p : model().scan->points) consider(p.point);
            m_source = best;
        } else {
            for (const auto& b : model().bodies) {
                if (!b.visible || b.shape.IsNull()) continue;
                for (TopExp_Explorer it(b.shape, TopAbs_VERTEX); it.More(); it.Next()) {
                    consider(BRep_Tool::Pnt(TopoDS::Vertex(it.Current())));
                }
            }
            if (!best) {
                double x, y, z, dx, dy, dz;
                view->ConvertWithProj(qRound(mouse->position().x() * scale),
                                      qRound(mouse->position().y() * scale), x, y, z, dx, dy, dz);
                gp_Dir direction(dx, dy, dz);
                if (direction.Dot(view->Camera()->Direction()) < 0) direction.Reverse();
                const gp_Lin ray(gp_Pnt(x, y, z), direction);
                double nearest = Precision::Infinite();
                for (const auto& b : model().bodies) {
                    if (!b.visible || b.shape.IsNull()) continue;
                    IntCurvesFace_ShapeIntersector hit;
                    hit.Load(b.shape, Precision::Confusion());
                    hit.PerformNearest(ray, -Precision::Infinite(), nearest);
                    if (hit.IsDone() && hit.NbPnt() && hit.WParameter(1) < nearest) {
                        nearest = hit.WParameter(1);
                        best = hit.Pnt(1);
                    }
                }
            }
            if (best) {
                m_pairs.emplace_back(*m_source, *best);
                m_source.reset();
            }
        }
        prompt();
        return true;
    }

    DocumentView* m_view;
    QLabel* m_info;
    QPushButton *m_pick, *m_align, *m_compare, *m_remove;
    std::optional<gp_Pnt> m_source;
    doc::PointPairs m_pairs;
};

} // namespace

void DocumentView::displayScan(const doc::Comparison* comparison) {
    m_scanCompared = comparison != nullptr;
    const auto& ctx = m_viewer->context();
    if (!m_scanObject.IsNull()) {
        ctx->Remove(m_scanObject, false);
        m_scanObject.Nullify();
    }
    m_scan = m_document->model().scan;
    if (m_scan) {
        Handle(Graphic3d_ArrayOfPoints) points = new Graphic3d_ArrayOfPoints(int(m_scan->points.size()), true);
        size_t index = 0;
        for (const auto& p : m_scan->points) {
            auto color = p.color.isValid() ? p.color : QColor(0, 150, 220);
            if (comparison) {
                const double t = std::abs(comparison->distances[index++]) / std::max(1e-9, comparison->maximum);
                color = QColor::fromHsvF(float((1 - t) * 2 / 3), 1, 1);
            }
            points->AddVertex(p.point, Quantity_Color(color.redF(), color.greenF(), color.blueF(),
                                                      Quantity_TOC_sRGB));
        }
        Handle(AIS_PointCloud) object = new AIS_PointCloud;
        object->SetPoints(points);
        object->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_POINT, Quantity_NOC_WHITE, 3));
        ctx->Display(object, AIS_PointCloud::DM_Points, -1, false);
        m_scanObject = object;
    }
    m_viewer->redraw();
}

void editScan(DocumentView* view) {
    if (!view || !view->document()) return;
    for (auto* child : view->children()) {
        if (auto* existing = dynamic_cast<ScanDialog*>(child)) {
            existing->raise();
            existing->activateWindow();
            return;
        }
    }
    (new ScanDialog(view))->show();
}

void importBoard(DocumentView* view) {
    if (!view || !view->document()) return;
    attempt(view, [&] {
        const auto paths = QFileDialog::getOpenFileNames(view, QObject::tr("Choose Gerber Layers"), {},
            QObject::tr("Board layers (*.gbr *.gko *.gm1 *.ger *.gml *.pho);;All files (*)"));
        if (paths.isEmpty()) return;
        int choice = 0;
        if (paths.size() > 1) {
            QStringList layers;
            for (const auto& path : paths) {
                const auto function = doc::boardLayer(path);
                if (function.startsWith("Profile", Qt::CaseInsensitive)) choice = int(layers.size());
                layers << QStringLiteral("%1  %2").arg(QFileInfo(path).fileName(), function);
            }
            bool ok = false; // Cancel still returns the chosen item
            const auto layer = QInputDialog::getItem(view, QObject::tr("Import Board"),
                QObject::tr("Outline layer"), layers, choice, false, &ok);
            if (!ok || layer.isEmpty()) return;
            choice = int(layers.indexOf(layer));
        }
        const auto drill = QFileDialog::getOpenFileName(view, QObject::tr("Choose Drills or Cancel to Skip"),
            {}, QObject::tr("Drill files (*.drl *.xln *.txt *.exc);;All files (*)"));
        auto profile = doc::readBoard(paths[choice], drill);
        view->document()->transact(QObject::tr("Import Board"), [&](auto& model) {
            doc::insertBoard(model, std::move(profile));
            return true;
        });
        view->viewer()->fitAll();
    });
}

void sendModel(DocumentView* view) {
    if (!view || (!view->document() && !view->assembly())) return;
    const auto handlers = exchange::slicers();
    QStringList choices;
    for (const auto& h : handlers) {
        choices << (h.name.isEmpty() ? QObject::tr("System default") : h.slicer ? h.name : QObject::tr("%1 (other program)").arg(h.name));
    }
    const auto last = std::ranges::find(handlers, exchange::lastSlicer(), &exchange::Handler::name);
    const auto title = QObject::tr("Send to Slicer");
    bool ok = false; // Cancel still returns the chosen item
    const auto name = QInputDialog::getItem(view, title, QObject::tr("Open the 3MF with"), choices,
        last == handlers.end() ? 0 : int(last - handlers.begin()), false, &ok);
    if (!ok || name.isEmpty()) return;
    const QPointer<QWidget> parent(view);
    const auto why = exchange::sendToSlicerInBackground(view->document() ? &view->document()->model() : nullptr,
        view->assembly() ? &view->assembly()->model() : nullptr, handlers[choices.indexOf(name)],
        [parent, title](const QString& failed) { QMessageBox::warning(parent, title, failed); });
    if (!why.isEmpty()) QMessageBox::warning(view, title, why);
}

void demoScan(DocumentView* view) {
    auto scan = std::make_shared<doc::PointCloud>();
    scan->name = QObject::tr("Measured corners");
    for (const auto& b : view->document()->model().bodies) {
        for (TopExp_Explorer it(b.shape, TopAbs_VERTEX); it.More(); it.Next()) {
            const auto p = BRep_Tool::Pnt(TopoDS::Vertex(it.Current()));
            scan->points.push_back({p.Translated(gp_Vec(0, 0, 0.01 * (scan->points.size() % 20)))});
        }
    }
    replace(view, scan);
    const auto c = doc::compareCloud(view->document()->model());
    view->displayScan(&c);
    spdlog::info("part-scan: {} points, max {:.4f}, mean {:.4f}, rms {:.4f} mm",
                 c.distances.size(), c.maximum, c.mean, c.rms);
}

} // namespace bl::ui
