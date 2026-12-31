#include "assembly/AssemblyDocument.h"
#include "electrical/Harness.h"
#include "ui/MainWindow.h"
#include "ui/electrical/ConnectionGrid.h"
#include "ui/electrical/RouteStrokes.h"

#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
using namespace electrical;

QString listOf(const doc::PartModel& part) {
    QStringList lines;
    for (const auto& item : harnessItems(part)) {
        const auto name = item.maker.isEmpty() ? item.name : item.maker + " " + item.name;
        lines << QObject::tr("%1   %2 × %3").arg(item.kind).arg(item.count).arg(name) +
                     (item.length ? QObject::tr("   %1 mm").arg(item.length) : QString{});
    }
    return lines.join('\n');
}

class HarnessPanel : public QDockWidget {
public:
    HarnessPanel(MainWindow* window, WiringDocument* d, DocumentView* owner,
                 std::function<void(const Harness&)> refresh)
        : QDockWidget(tr("Harness (Preview)"), window), project(d), view(owner) {
        setObjectName(QStringLiteral("HarnessPanel"));
        setAttribute(Qt::WA_DeleteOnClose);
        auto* page = new QWidget;
        auto* layout = new QVBoxLayout(page);
        auto* bar = new QHBoxLayout;
        layout->addLayout(bar);
        auto* editor = connectionGrid(*d, page);
        layout->addWidget(editor);
        grid = editor->findChild<QTableView*>();
        status = new QLabel;
        status->setTextFormat(Qt::PlainText);
        layout->addWidget(status);
        setWidget(page);
        device = new QComboBox;
        component = new QComboBox;
        harness = new QComboBox;
        harness->setEditable(true);
        const auto button = [&](const QString& label, auto action) {
            auto* b = new QPushButton(label);
            bar->addWidget(b);
            connect(b, &QPushButton::clicked, this, [this, action] {
                try {
                    action();
                } catch (const std::exception& e) {
                    status->setText(QString::fromUtf8(e.what()));
                }
            });
        };
        bar->addWidget(device);
        bar->addWidget(component);
        button(tr("Match"), [this] {
            bindDevice(*project, device->currentText(), view->assembly()->model(), component->currentText());
        });
        button(tr("Match All"), [this] {
            const auto left = bindDevices(*project, view->assembly()->model());
            if (!left.isEmpty())
                status->setText(tr("Choose the component yourself for %1.").arg(left.join(", ")));
        });
        connect(device, &QComboBox::currentIndexChanged, this, [this] { suggest(); });
        bar->addSpacing(12);
        bar->addWidget(harness);
        auto* diameter = new QDoubleSpinBox;
        diameter->setRange(0, 1000);
        diameter->setSpecialValueText(tr("From type"));
        diameter->setSuffix(tr(" mm"));
        diameter->setToolTip(tr("Outside diameter for wires without one in the table"));
        bar->addWidget(diameter);
        button(tr("Make Harness"), [this, diameter] {
            const auto name = harness->currentText().trimmed();
            if (name.isEmpty()) {
                status->setText(tr("Type a harness name."));
                return;
            }
            const auto path = QFileDialog::getSaveFileName(
                this, tr("New harness part"),
                QFileInfo(view->assembly()->filePath()).absolutePath() + "/" + name + ".blpart",
                tr("Part (*.blpart)"));
            if (path.isEmpty() || !project || !view)
                return;
            // A group of the table has its wires. The rows chosen are those of a new one.
            const auto& groups = project->project().harnesses;
            const bool known = std::ranges::find(groups, name, &Harness::name) != groups.end();
            const auto wires = known ? QSet<QUuid>() : chosen();
            QStringList numbers;
            for (const auto& w : project->project().wires)
                if (wires.contains(w.id))
                    numbers << w.number;
            makeHarness(*project, *view->assembly(), name, numbers, path, diameter->value());
            view->viewer()->fitAll();
        });
        button(tr("Update Harness"), [this, refresh] {
            for (const auto& h : project->project().harnesses)
                if (h.name == harness->currentText() && !h.part.id.isNull()) {
                    refresh(h);
                    return;
                }
            status->setText(tr("Choose a harness with a part."));
        });
        button(tr("Parts List"), [this] {
            for (const auto& c : view->assembly()->model().components) {
                const auto* f = c.part ? harnessFeature(*c.part) : nullptr;
                if (f && f->route->snapshot->project == project->fileId() &&
                    f->route->snapshot->name == harness->currentText()) {
                    QMessageBox::information(this, tr("Harness parts"), listOf(*c.part));
                    return;
                }
            }
            status->setText(tr("Choose a harness with a part."));
        });
        connect(grid->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { draw(); });
        connect(d, &doc::DocumentBase::modelChanged, this, [this] { reload(); });
        connect(owner->assembly(), &doc::DocumentBase::modelChanged, this, [this] { reload(); });
        connect(owner->viewer(), &render::OcctViewer::selectionChanged, this, [this] { pick(); });
        connect(owner->viewer(), &render::OcctViewer::glReady, this, [this] { draw(); });
        connect(this, &QDockWidget::visibilityChanged, this, [this] { draw(); });
        connect(owner, &QObject::destroyed, this, &QWidget::close);
        connect(d, &QObject::destroyed, this, &QWidget::close);
        reload();
    }

    void select(const QSet<QUuid>& ids) {
        if (!project)
            return;
        QItemSelection rows;
        for (int i = 0; i < grid->model()->rowCount(); ++i) {
            const auto index = grid->model()->index(i, 0);
            const auto id = index.data(Qt::UserRole).toUuid();
            if (ids.contains(id))
                rows.select(index, index);
        }
        grid->selectionModel()->select(rows, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        if (!rows.isEmpty())
            grid->scrollTo(rows.front().topLeft());
    }

private:
    QSet<QUuid> chosen() const {
        QSet<QUuid> ids;
        for (const auto& index : grid->selectionModel()->selectedIndexes()) {
            const auto id = index.data(Qt::UserRole).toUuid();
            if (!id.isNull())
                ids.insert(id);
        }
        return ids;
    }

    void suggest() {
        if (!project || !view)
            return;
        const auto choices = connectors(view->assembly()->model());
        for (const auto& item : project->project().devices)
            if (item.tag == device->currentText()) {
                const auto path = item.component.isEmpty() ? suggestion(item, choices) : item.component;
                component->setCurrentIndex(-1);
                for (const auto& c : choices)
                    if (path == c.path)
                        component->setCurrentText(c.name);
            }
    }

    void reload() {
        if (!view || !project || view->assembly()->fileId() != project->project().assembly.id) {
            close();
            return;
        }
        const auto& m = view->assembly()->model();
        const auto& p = project->project();
        scene = harnessView(p, m);
        const auto tag = device->currentText(), name = harness->currentText();
        component->clear();
        for (const auto& c : connectors(m))
            component->addItem(c.name);
        device->clear();
        for (const auto& item : p.devices)
            device->addItem(item.tag);
        if (!tag.isEmpty())
            device->setCurrentText(tag);
        suggest();
        harness->clear();
        for (const auto& h : p.harnesses)
            harness->addItem(h.name);
        if (!name.isEmpty())
            harness->setCurrentText(name);
        status->setText(
            tr("%1 unrouted   ·   Match devices, then choose a table group or select rows and type a new "
               "name.")
                .arg(scene.unrouted.size()) +
            (scene.stale.isEmpty() ? QString{} : tr("   Out of date — %1").arg(scene.stale.join(", "))));
        draw();
    }

    void pick() {
        if (!view || !project || !isVisible() || !view->viewer()->isGlReady())
            return;
        QSet<QUuid> ids;
        for (const auto& hit : view->viewer()->selection()) {
            const auto owner = view->bodyOf(hit.object);
            const auto* c = view->assembly()->model().component(owner);
            if (!c)
                continue;
            auto wires = scene.rows.value(owner);
            if (const auto* f = c->part ? harnessFeature(*c->part) : nullptr) {
                harness->setCurrentText(f->route->snapshot->name);
                wires.intersect(wiresAt(*c->part, hit.local));
            } else {
                component->setCurrentText(c->name);
            }
            ids.unite(wires);
        }
        select(ids);
    }

    void draw() {
        if (!view || !view->viewer() || !view->viewer()->isGlReady())
            return;
        auto* viewer = view->viewer();
        if (!overlay.IsNull())
            viewer->removeTemporary(overlay);
        overlay.Nullify();
        if (!isVisible() || !project)
            return;
        const auto marked = scene.highlight(chosen());
        overlay = new RouteStrokes;
        for (int i = 0; i < scene.lines.size(); ++i) {
            const auto& line = scene.lines[i];
            const bool hot = marked.contains(i);
            if ((!line.segment.isNull() && !hot) || line.points.empty())
                continue;
            auto& stroke =
                overlay->strokes.emplace_back(hot ? QColor(255, 156, 28) : line.colour, hot ? 5.f : 1.5f);
            for (size_t j = 1; j < line.points.size(); ++j)
                stroke.line(line.points[j - 1], line.points[j]);
        }
        if (!overlay->strokes.empty())
            viewer->showTemporary(overlay);
    }
    QPointer<WiringDocument> project;
    QPointer<DocumentView> view;
    QTableView* grid;
    QComboBox *device, *component, *harness;
    QLabel* status;
    HarnessView scene;
    Handle(RouteStrokes) overlay;
};
} // namespace

void MainWindow::showHarnessPanel() {
    using namespace electrical;
    auto* d = activeView() ? qobject_cast<WiringDocument*>(activeView()->base()) : nullptr;
    auto* assembly = activeAssembly();
    auto* part = activeDocument();
    auto* saved = part ? harnessFeature(part->model()) : nullptr;
    if (!d) {
        for (auto* other : views()) {
            auto* candidate = qobject_cast<WiringDocument*>(other->base());
            if (candidate && ((assembly && candidate->project().assembly.id == assembly->fileId()) ||
                              (saved && saved->route->snapshot->project == candidate->fileId()))) {
                if (d) {
                    showStatus(tr("Open the project tab and choose Harness there."));
                    return;
                }
                d = candidate;
            }
        }
    }
    if (saved) {
        QString title = tr("Saved harness snapshot");
        if (d)
            title =
                harnessStale(d->project(), part->model()) ? tr("Harness out of date") : tr("Harness parts");
        QMessageBox::information(this, title,
                                 listOf(part->model()) + "\n\n" +
                                     (d ? tr("Use Update Harness in the assembly to bring in table changes.")
                                        : tr("Open the wiring project to compare this snapshot.")));
        return;
    }
    if (!d || d->project().assembly.id.isNull()) {
        showStatus(tr("Open the wiring project and use Link Assembly first."));
        return;
    }
    QSet<QUuid> selected;
    if (activeView()->base() == d)
        if (auto* table = activeView()->findChild<QTableView*>("connectionGrid"))
            for (const auto& index : table->selectionModel()->selectedIndexes()) {
                const auto id = index.data(Qt::UserRole).toUuid();
                if (!id.isNull())
                    selected.insert(id);
            }
    QPointer<DocumentView> owner;
    for (auto* other : views())
        if (other->assembly() && other->assembly()->fileId() == d->project().assembly.id)
            owner = other;
    if (!owner && d->assemblyProblem().isEmpty()) {
        openFile(d->project().assembly.path);
        if (activeAssembly() && activeAssembly()->fileId() == d->project().assembly.id)
            owner = activeView();
    }
    if (!owner) {
        showStatus(tr("Open the linked assembly first."));
        return;
    }
    m_documents->setCurrentWidget(owner);
    if (auto* old = findChild<QDockWidget*>("HarnessPanel")) {
        old->setObjectName({});
        old->close();
    }
    const auto refresh = [this, owner, doc = QPointer<WiringDocument>(d)](Harness h) {
        if (!owner || !doc)
            return;
        QPointer<bl::doc::Document> opened;
        for (auto* other : views())
            if (other->document() && other->document()->fileId() == h.part.id)
                opened = other->document();
        if (!opened) {
            openFile(h.part.path);
            opened = activeDocument();
            m_documents->setCurrentWidget(owner);
        }
        if (!opened || opened->fileId() != h.part.id)
            throw std::runtime_error(tr("Open the linked harness part first.").toStdString());
        refreshHarness(doc->project(), *owner->assembly(), *opened);
        showStatus(tr("Harness updated. Save the part to keep these changes."));
    };
    auto* panel = new HarnessPanel(this, d, owner, refresh);
    addDockWidget(Qt::BottomDockWidgetArea, panel);
    panel->select(selected);
    connect(m_documents, &QTabWidget::currentChanged, panel,
            [this, panel, owner] { panel->setVisible(owner && activeView() == owner); });
    const auto scene = harnessView(d->project(), owner->assembly()->model());
    spdlog::info("Harness panel: {} wires, {} unrouted, {} lines, {} out of date", d->project().wires.size(),
                 scene.unrouted.size(), scene.lines.size(), scene.stale.size());
}
} // namespace bl::ui
