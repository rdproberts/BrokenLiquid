#include "doc/Document.h"
#include "doc/RouteBranches.h"
#include "route/Path.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/FeatureTreePanel.h"
#include "ui/MainWindow.h"
#include "ui/electrical/RouteStrokes.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <algorithm>
#include <cmath>

namespace bl::ui {

void MainWindow::registerRouteBranches() {
    m_registry->add(
        {"route.branches", tr("Branches and Splices…"), tr("Change the paths of wires in a harness"), "pipe"},
        [this] { editRouteBranches(); });
    m_registry->add(
        {"route.along", tr("Route Along Paths…"), tr("Route wires through clips and sketch lines"), "pipe"},
        [this] { routeAlongPaths(); });
}

void MainWindow::updateRouteBranches() {
    const auto* part = activeDocument();
    const bool offer =
        part && std::ranges::any_of(part->model().features, [](const auto& f) { return bool(f.routed); });
    auto* action = m_registry->action("route.branches");
    const bool changed = action->isVisible() != offer;
    for (auto* item : {action, m_registry->action("route.along")}) {
        item->setVisible(offer);
        item->setEnabled(offer && !m_command);
    }
    if (changed && m_search)
        refreshCommandSearch();
}

QUuid MainWindow::chooseRoute(const QString& title, QUuid edit) {
    auto* part = activeDocument();
    if (!part)
        return {};
    const auto selected = edit.isNull() ? m_tree->selectedFeature() : edit;
    QStringList names;
    QList<QUuid> ids;
    for (const auto& f : part->model().features) {
        if (!f.routed)
            continue;
        names << f.name;
        ids << f.id;
    }
    if (ids.isEmpty())
        return {};
    auto id = ids.front();
    if (ids.contains(selected))
        id = selected;
    else if (ids.size() > 1) {
        const auto name = QInputDialog::getItem(this, title, tr("Route"), names, 0, false);
        if (name.isEmpty())
            return {};
        id = ids[names.indexOf(name)];
    }
    return id;
}

void MainWindow::editRouteBranches(QUuid edit) {
    const auto title = tr("Branches and Splices (Preview)");
    auto id = chooseRoute(title, edit);
    if (id.isNull())
        return;
    auto* part = activeDocument();
    const auto* feature = part->model().feature(id);
    const auto source = feature->route;
    const auto built = feature->routed;
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto* form = new QFormLayout(&dialog);
    enum Action { Pull, Divide, Slide, Split, Join, Splice, Remove, Add };
    auto* action = new QComboBox;
    action->addItems({tr("Pull a branch from a trunk"), tr("Add a junction"), tr("Slide a junction"),
                      tr("Separate a wire"), tr("Join parallel runs"), tr("Add a splice"),
                      tr("Remove a splice"), tr("Add another wire of this type")});
    form->addRow(feature->name, action);
    auto* segment = new QComboBox;
    auto* other = new QComboBox;
    auto* start = new QComboBox;
    auto* end = new QComboBox;
    auto* joint = new QComboBox;
    auto* wire = new QComboBox;
    auto* position = new QDoubleSpinBox;
    position->setRange(.01, 99.99);
    position->setSuffix(tr(" %"));
    position->setValue(50);
    auto* kind = new QLineEdit(tr("Crimp"));
    const auto distance = [&] {
        auto* size = new QDoubleSpinBox;
        size->setDecimals(3);
        size->setRange(-1e6, 1e6);
        size->setSuffix(tr(" mm"));
        return size;
    };
    auto* length = distance();
    length->setMinimum(0);
    length->setSpecialValueText(tr("Enter length"));
    auto *x = distance(), *y = distance(), *z = distance();
    form->addRow(tr("Junction or splice"), joint);
    form->addRow(tr("Segment"), segment);
    form->addRow(tr("Run to merge into it"), other);
    form->addRow(tr("Wire"), wire);
    form->addRow(tr("From"), start);
    form->addRow(tr("To"), end);
    form->addRow(tr("Along segment"), position);
    form->addRow(tr("Kind"), kind);
    form->addRow(tr("Splice length"), length);
    form->addRow(tr("X"), x);
    form->addRow(tr("Y"), y);
    form->addRow(tr("Z"), z);
    const auto nodeNumber = [&](QUuid node) {
        return 1 + (std::ranges::find(source->nodes, node, &doc::RouteNode::id) - source->nodes.begin());
    };
    for (const auto& n : source->nodes) {
        const auto p = built->nodes.value(n.id).at;
        const auto text = tr("%1   (%2, %3, %4) %5")
                              .arg(nodeNumber(n.id))
                              .arg(p.X(), 0, 'f', 2)
                              .arg(p.Y(), 0, 'f', 2)
                              .arg(p.Z(), 0, 'f', 2)
                              .arg(n.spliceKind.isEmpty() ? n.pin : n.spliceKind);
        if (n.kind == doc::RouteNode::Kind::Junction || n.kind == doc::RouteNode::Kind::Splice)
            joint->addItem(text, n.id);
        if (std::ranges::any_of(source->segments, [&](const auto& s) {
                return s.nodes.front() == n.id || s.nodes.back() == n.id;
            })) {
            start->addItem(text, n.id);
            end->addItem(text, n.id);
        }
    }
    end->setCurrentIndex(1);
    for (const auto& s : source->segments) {
        const auto text = tr("S%1   %2 → %3    Ø%4 mm   (%5)")
                              .arg(segment->count() + 1)
                              .arg(nodeNumber(s.nodes.front()))
                              .arg(nodeNumber(s.nodes.back()))
                              .arg(built->diameters.value(s.id), 0, 'f', 2)
                              .arg(s.wires.size());
        segment->addItem(text, s.id);
        other->addItem(text, s.id);
    }
    auto* note = new QLabel;
    note->setWordWrap(true);
    form->addRow(note);
    // Where the chosen place is along its segment: from the junction when that slides.
    const auto along = [&]() -> std::optional<route::Sample> {
        const auto& s = source->segments.at(segment->currentIndex());
        const auto path = built->paths.value(s.id);
        const int op = action->currentIndex();
        if (!path || (op != Pull && op != Divide && op != Slide && op != Splice))
            return {};
        const double part = position->value() / 100;
        const bool back = op == Slide && s.nodes.back() == joint->currentData().toUuid();
        return path->at((back ? 1 - part : part) * path->length);
    };
    bool placed = false; // the new point was typed in
    auto* viewer = m_activeView->viewer();
    const auto clear = qScopeGuard([viewer = QPointer(viewer)] {
        if (viewer)
            viewer->clearTemporary();
    });
    const auto pnt = [](const route::Vector& v) { return gp_Pnt(v.x(), v.y(), v.z()); };
    // The chosen runs and places over the model, as their numbers alone say little.
    const auto show = [&] {
        const int op = action->currentIndex();
        const auto at = along();
        if (!placed && (op == Pull || op == Split)) {
            const auto path = built->paths.value(source->segments.at(segment->currentIndex()).id);
            const auto from = at ? *at : path->at(path->length / 2);
            const auto up = std::abs(from.tangent.y()) < .9 ? route::Vector::UnitY() : route::Vector::UnitX();
            const route::Vector away = (up - from.tangent * up.dot(from.tangent)).normalized();
            const route::Vector to = from.point + away * (op == Pull ? 40. : 15.) +
                                     (op == Pull ? route::Vector(from.tangent * 40) : route::Vector::Zero());
            for (auto [field, value] : {std::pair{x, to.x()}, {y, to.y()}, {z, to.z()}}) {
                const QSignalBlocker quiet(field);
                field->setValue(value);
            }
        }
        if (!viewer->isGlReady())
            return;
        const double unit = viewer->pixelSize();
        Handle(RouteStrokes) draw = new RouteStrokes;
        draw->strokes.reserve(3);
        const auto run = [&](RouteStrokes::Stroke& stroke, QUuid id) {
            const auto line = built->paths.value(id)->polyline(std::max(.01, unit * .35));
            for (size_t i = 1; i < line.size(); ++i)
                stroke.line(pnt(line[i - 1]), pnt(line[i]));
        };
        auto& chosen = draw->strokes.emplace_back(QColor(250, 187, 44), 5.f);
        if (op != Remove && op != Add)
            run(chosen, segment->currentData().toUuid());
        if (op == Join)
            run(draw->strokes.emplace_back(QColor(255, 90, 16), 5.f), other->currentData().toUuid());
        auto& marks = draw->strokes.emplace_back(QColor(57, 206, 248), 3.f);
        const auto mark = [&](QUuid node) {
            if (built->nodes.contains(node))
                marks.cross(built->nodes.value(node).at, 9 * unit);
        };
        if (op == Slide || op == Remove)
            mark(joint->currentData().toUuid());
        if (op == Add) {
            mark(start->currentData().toUuid());
            mark(end->currentData().toUuid());
        }
        if (at)
            marks.cross(pnt(at->point), 6 * unit);
        if (op == Pull || op == Split) {
            const gp_Pnt to(x->value(), y->value(), z->value());
            marks.cross(to, 9 * unit);
            const auto& nodes = source->segments.at(segment->currentIndex()).nodes;
            if (at)
                marks.line(pnt(at->point), to);
            else
                for (auto tip : {nodes.front(), nodes.back()})
                    marks.line(built->nodes.value(tip).at, to);
        }
        viewer->clearTemporary();
        viewer->showTemporary(draw, false);
    };
    const auto refresh = [&] {
        const int op = action->currentIndex();
        form->setRowVisible(joint, op == Slide || op == Remove);
        form->setRowVisible(segment, op != Remove && op != Add);
        form->setRowVisible(other, op == Join);
        form->setRowVisible(wire, op == Pull || op == Split || op == Add);
        form->setRowVisible(start, op == Add);
        form->setRowVisible(end, op == Add);
        form->setRowVisible(position, op == Slide || op == Pull || op == Divide || op == Splice);
        form->setRowVisible(kind, op == Splice);
        form->setRowVisible(length, op == Splice);
        for (auto* axis : {x, y, z})
            form->setRowVisible(axis, op == Pull || op == Split);
        wire->clear();
        const auto& wires = source->segments.at(segment->currentIndex()).wires;
        int i = 0;
        for (const auto& w : source->wires) {
            ++i;
            if (op != Add && std::ranges::find(wires, w.id) == wires.end())
                continue;
            const auto way = built->ways.value(w.id);
            wire->addItem(tr("W%1   %2    %3 ± %4 mm")
                              .arg(i)
                              .arg(w.name)
                              .arg(way.length, 0, 'f', 2)
                              .arg(way.offsetError, 0, 'f', 2),
                          w.id);
        }
        note->setText(op == Slide ? tr("Choose an adjoining segment. Distance is measured from the junction.")
                      : op == Pull
                          ? tr("Enter the new end point. This replaces the rest of the wire after the split.")
                      : op == Split ? tr("Enter a guide point for the separate run. Both ends stay in place.")
                                    : tr("Wire lengths follow the centreline. The estimate allows for a "
                                         "fixed offset in each bundle only."));
        dialog.adjustSize();
        show();
    };
    connect(action, &QComboBox::currentIndexChanged, &dialog, refresh);
    connect(segment, &QComboBox::currentIndexChanged, &dialog, refresh);
    for (auto* box : {other, joint, start, end})
        connect(box, &QComboBox::currentIndexChanged, &dialog, show);
    connect(position, &QDoubleSpinBox::valueChanged, &dialog, show);
    for (auto* axis : {x, y, z})
        connect(axis, &QDoubleSpinBox::valueChanged, &dialog, [&] {
            placed = true;
            show();
        });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    refresh();
    // Beside what it changes, not over it.
    dialog.move(m_activeView->mapToGlobal(QPoint(std::max(0, m_activeView->width() - dialog.width() - 24), 24)));
    while (dialog.exec() == QDialog::Accepted) {
        auto g = *source;
        const auto s = segment->currentData().toUuid(), w = wire->currentData().toUuid();
        const auto j = joint->currentData().toUuid();
        const double fraction = position->value() / 100;
        doc::RouteNode point;
        point.at = {x->value(), y->value(), z->value()};
        try {
            switch (action->currentIndex()) {
            case Pull:
                doc::pullBranch(g, *built, s, fraction, point, w);
                break;
            case Divide:
                doc::divideRoute(g, *built, s, fraction);
                break;
            case Slide:
                doc::slideJunction(g, *built, j, s, fraction);
                break;
            case Split:
                doc::separateRun(g, s, w, point);
                break;
            case Join:
                doc::joinRuns(g, s, other->currentData().toUuid());
                break;
            case Splice:
                if (kind->text().trimmed().isEmpty()) {
                    QMessageBox::warning(this, title, tr("Enter a splice kind."));
                    continue;
                }
                doc::divideRoute(g, *built, s, fraction, kind->text().trimmed(), length->value());
                break;
            case Remove:
                doc::removeSplice(g, j);
                break;
            case Add: {
                auto copy = g.wires.at(wire->currentIndex());
                copy.id = QUuid::createUuid();
                doc::addRouteWire(g, copy, start->currentData().toUuid(), end->currentData().toUuid());
                break;
            }
            }
            doc::editRoute(*part, id, std::move(g));
            return;
        } catch (const std::exception& e) {
            QMessageBox::warning(this, title, QString::fromUtf8(e.what()));
        }
    }
}

} // namespace bl::ui
