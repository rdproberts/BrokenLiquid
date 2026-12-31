#include "ui/DrawingCommands.h"

#include "drawing/DrawingRebuild.h"
#include "sketch/Geometry.h"
#include "ui/DocumentView.h"
#include "ui/DrawingDialogs.h"
#include "ui/PropertyPanel.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace bl::ui {

using drawing::Box2;
using drawing::Curve2;
using drawing::DrawingModel;
using drawing::P2;
using drawing::Sheet;
using drawing::Side;
using drawing::View;
using drawing::ViewKind;

namespace {

QStringList orientationNames() {
    return {QObject::tr("Front"), QObject::tr("Back"),   QObject::tr("Left"),     QObject::tr("Right"),
            QObject::tr("Top"),   QObject::tr("Bottom"), QObject::tr("Isometric")};
}

QStringList turnNames() { return {QStringLiteral("0°"), QStringLiteral("90°"), QStringLiteral("180°"), QStringLiteral("270°")}; }

// Opens the model for a view that is not in the drawing yet. False, with the reason in the view, if it cannot.
bool load(View& view, const QString& file, assembly::PartCache& cache) {
    QApplication::setOverrideCursor(Qt::BusyCursor);
    const assembly::PartCache::Entry& entry = cache.get(file);
    QApplication::restoreOverrideCursor();
    view.file = QFileInfo(file).absoluteFilePath();
    view.fileId = entry.part ? entry.part->fileId : QUuid();
    view.part = entry.part;
    view.assembly = entry.assembly;
    view.projection.reset();
    view.made = {};
    view.state = entry.part ? drawing::ViewState::Ok : drawing::ViewState::Failed;
    view.message = entry.part ? QString() : entry.error;
    return entry.part != nullptr;
}

drawing::Item inView(const View& view, const Curve2& curve) {
    return {drawing::Layer::Cutting, {}, -1, curve.placed(view.drawnScale, view.toSheet({}))};
}

// The view a place is in or close to: cutting lines usually begin beside the outline.
QUuid viewAround(const Sheet& sheet, const SheetHit& hit) {
    if (!hit.view.isNull()) {
        return hit.view;
    }
    QUuid found;
    double best = 15.0;
    for (const View& v : sheet.views) {
        const Box2 box = v.box();
        if (box.isEmpty()) {
            continue;
        }
        const double away = std::hypot(std::max({box.x0 - hit.at.x, hit.at.x - box.x1, 0.0}), std::max({box.y0 - hit.at.y, hit.at.y - box.y1, 0.0}));
        if (away < best) {
            best = away;
            found = v.id;
        }
    }
    return found;
}

// Around a point of a view.
drawing::Item mark(P2 at) { return {drawing::Layer::Cutting, {}, -1, Curve2::circle(at, 1.0)}; }

} // namespace

// --- SheetCommand -----------------------------------------------------------------------------------

void SheetCommand::start() {
    DocumentView* view = m_host.activeView();
    if (!view || !view->drawing()) {
        return;
    }
    m_document = view->drawing();
    m_sheets = view->sheets();
    m_sheets->setTool(this);
    begin();
}

void SheetCommand::cancel() {
    if (m_document) {
        m_document->cancelPreview();
    }
}

const Sheet& SheetCommand::committed() const {
    return m_document->committed().sheets[static_cast<size_t>(m_document->sheetIndex())];
}

void SheetCommand::preview(const std::function<void(DrawingModel&, Sheet&)>& change) {
    const size_t index = static_cast<size_t>(m_document->sheetIndex());
    m_document->preview([&](DrawingModel& m) { change(m, m.sheets[index]); });
}

// --- ViewLook ---------------------------------------------------------------------------------------

void ViewLook::build(PanelGroup* group, const View& view, drawing::DraftingStandard standard, const QString& unset,
                     const std::function<void()>& changed) {
    m_scale = group->addChoice(QObject::tr("Scale"), {});
    fillScales(m_scale, standard, view.scale, unset);
    m_hidden = group->addCheck(QObject::tr("Hidden lines"), view.hiddenLines);
    m_tangent = group->addCheck(QObject::tr("Smooth edges"), view.tangentLines);
    QObject::connect(m_scale, &QComboBox::currentTextChanged, m_scale, changed);
    QObject::connect(m_hidden, &QCheckBox::toggled, m_hidden, changed);
    QObject::connect(m_tangent, &QCheckBox::toggled, m_tangent, changed);
}

void ViewLook::suit(drawing::Orientation orientation) {
    const QSignalBlocker quietHidden(m_hidden), quietTangent(m_tangent);
    m_hidden->setChecked(orientation != drawing::Orientation::Isometric);
    m_tangent->setChecked(orientation == drawing::Orientation::Isometric);
}

void ViewLook::apply(View& view) const {
    view.scale = scaleOf(m_scale);
    view.hiddenLines = m_hidden->isChecked();
    view.tangentLines = m_tangent->isChecked();
}

// --- Model View -------------------------------------------------------------------------------------

void ModelViewCommand::begin() {
    m_at = drawing::formatOf(document().model(), committed()).area.middle();
    m_placing = m_view.id;

    PropertyPanel& panel = m_host.panel();
    PanelGroup* model = panel.addGroup(tr("Model"));
    m_model = model->addChoice(QString(), {});
    m_model->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const QString& file : m_files) {
        m_model->addItem(QFileInfo(file).fileName(), file);
        m_model->setItemData(m_model->count() - 1, QDir::toNativeSeparators(file), Qt::ToolTipRole);
    }
    auto* browseButton = new QPushButton(tr("Browse…"));
    model->addRow(QString(), browseButton);
    connect(browseButton, &QPushButton::clicked, this, &ModelViewCommand::browse);
    connect(m_model, &QComboBox::currentIndexChanged, this, [this] { useFile(m_model->currentData().toString()); });
    m_exploded = model->addChoice(tr("Exploded"), {});
    m_exploded->setToolTip(tr("One of the assembly's exploded views, drawn with its explode lines"));
    connect(m_exploded, &QComboBox::currentIndexChanged, this, [this] {
        m_view.exploded = m_exploded->currentData().toUuid();
        drawing::showExploded(m_view, m_assembled);
        m_view.projection.reset();
        m_view.made = {};
        show();
    });

    PanelGroup* view = panel.addGroup(tr("View"));
    m_flat = view->addChoice(tr("Sheet metal"), {tr("Folded"), tr("Flat pattern"), tr("Flat with bend table")});
    m_flat->setEnabled(false);
    connect(m_flat, &QComboBox::currentIndexChanged, this, &ModelViewCommand::show);
    m_orientation = view->addChoice(tr("Seen from"), orientationNames(), static_cast<int>(m_view.orientation));
    m_turns = view->addChoice(tr("Turned left"), turnNames());
    connect(m_orientation, &QComboBox::currentIndexChanged, this, [this](int orientation) {
        m_look.suit(static_cast<drawing::Orientation>(orientation));
        show();
    });
    connect(m_turns, &QComboBox::currentIndexChanged, this, &ModelViewCommand::show);
    m_look.build(panel.addGroup(tr("Display")), m_view, document().model().standard, tr("The sheet's"), [this] { show(); });
    m_look.suit(m_view.orientation);

    if (m_files.isEmpty()) {
        panel.setMessage(tr("Choose the part or assembly to show."));
        QTimer::singleShot(0, this, &ModelViewCommand::browse);
    } else {
        useFile(m_files.front());
    }
}

void ModelViewCommand::browse() {
    const QString path =
        QFileDialog::getOpenFileName(&m_host.panel(), tr("Model View"), m_files.isEmpty() ? QString() : QFileInfo(m_files.front()).absolutePath(),
                                     tr("Parts and assemblies (*.blpart *.blasm)"));
    if (path.isEmpty()) {
        return;
    }
    const QSignalBlocker quiet(m_model);
    m_model->insertItem(0, QFileInfo(path).fileName(), QFileInfo(path).absoluteFilePath());
    m_model->setCurrentIndex(0);
    useFile(path);
}

void ModelViewCommand::useFile(const QString& file) {
    if (file.isEmpty()) {
        return;
    }
    if (load(m_view, file, document().cache())) {
        m_assembled = m_view.part;
        m_flat->setEnabled(m_view.part && m_view.part->flat);
        if (!m_flat->isEnabled()) {
            const QSignalBlocker block(m_flat);
            m_flat->setCurrentIndex(0);
        }
        // An assembly's exploded views: as assembled, or one of them (the one it shows, to start with).
        const QSignalBlocker quiet(m_exploded);
        m_exploded->clear();
        m_view.exploded = {};
        if (m_view.assembly && !m_view.assembly->explodedViews.empty()) {
            m_exploded->addItem(tr("As assembled"), QUuid());
            for (const assembly::ExplodedView& e : m_view.assembly->explodedViews) {
                m_exploded->addItem(e.name, e.id);
                if (e.id == m_view.assembly->exploded) {
                    m_exploded->setCurrentIndex(m_exploded->count() - 1);
                    m_view.exploded = e.id;
                }
            }
            drawing::showExploded(m_view, m_assembled);
        }
        m_exploded->setEnabled(m_exploded->count() > 0);
        m_host.panel().setMessage(tr("Click on the sheet where the view goes."));
        show();
    } else {
        document().cancelPreview();
        m_host.panel().setMessage(m_view.message);
    }
}

void ModelViewCommand::show() {
    if (!m_view.part) {
        return;
    }
    m_view.flatPattern = m_flat->currentIndex() > 0;
    m_view.bendTable = m_flat->currentIndex() == 2;
    m_orientation->setEnabled(!m_view.flatPattern);
    m_view.orientation = static_cast<drawing::Orientation>(m_orientation->currentIndex());
    m_view.turns = m_turns->currentIndex();
    m_look.apply(m_view);
    // Its middle goes to the mouse: known once it is projected.
    for (int i = 0; i < 2; ++i) {
        const std::shared_ptr<const drawing::Projection> before = m_view.projection;
        preview([this](DrawingModel& m, Sheet& s) {
            View v = m_view;
            if (v.projection && !v.projection->box.isEmpty()) {
                v.at = m_at - v.projection->box.middle() * v.drawnScale;
            }
            drawing::addView(m, s, std::move(v));
        });
        if (const View* shown = document().sheet().view(m_view.id)) {
            m_view = *shown;
        }
        if (before == m_view.projection && before) {
            break;
        }
    }
}

void ModelViewCommand::sheetMoved(const SheetHit& hit) {
    m_at = hit.at;
    show();
}

void ModelViewCommand::sheetClicked(const SheetHit& hit) {
    if (m_view.part) {
        m_at = hit.at;
        show();
        emit finishRequested();
    }
}

bool ModelViewCommand::accept() {
    if (!m_view.part) {
        m_host.showStatus(tr("Choose a part or assembly first."));
        return false;
    }
    show();
    const View placed = m_view;
    document().cancelPreview();
    const size_t index = static_cast<size_t>(document().sheetIndex());
    document().transact(tr("Model View"), [&](DrawingModel& m) { // not endPreview(): the title block may want the mass
        drawing::addView(m, m.sheets[index], placed);
        return true;
    });
    return true;
}

// --- Projected View ---------------------------------------------------------------------------------

void ProjectedViewCommand::begin() {
    PropertyPanel& panel = m_host.panel();
    PanelGroup* group = panel.addGroup(tr("View"));
    m_info = group->addText();
    View look;
    look.hiddenLines = look.tangentLines = true;
    if (const View* v = committed().view(m_parent)) {
        look.hiddenLines = v->hiddenLines;
        look.tangentLines = v->tangentLines;
    } else if (committed().views.size() == 1) {
        m_parent = committed().views.front().id;
    } else {
        m_parent = {};
    }
    m_look.build(panel.addGroup(tr("Display")), look, document().model().standard, tr("Its parent's"), [this] {
        if (document().previewing()) {
            show(sheetView().toSheet(QPointF(sheetView().mapFromGlobal(QCursor::pos()))));
        }
    });
    setParent(m_parent);
}

void ProjectedViewCommand::setParent(const QUuid& parent) {
    document().cancelPreview();
    m_parent = parent;
    m_shown = {};
    m_placing = {};
    const View* v = committed().view(parent);
    if (v && v->kind == ViewKind::Harness) {
        m_parent = {};
        m_host.panel().setMessage(tr("Choose a model view to project."));
        return;
    }
    m_info->setText(v ? tr("From %1").arg(v->name) : tr("From: not picked yet"));
    m_host.panel().setMessage(v ? tr("Click beside the view, where the new one goes. Esc picks another view.")
                                : tr("Click the view to look at from the side."));
    repaint();
}

void ProjectedViewCommand::show(P2 at) {
    const View* parent = committed().view(m_parent);
    if (!parent) {
        return;
    }
    const Box2 box = parent->box();
    if (box.isEmpty() || box.contains(at)) { // which side is not clear
        document().cancelPreview();
        return;
    }
    const P2 d = at - box.middle();
    const double across = d.x / std::max(0.5 * box.width(), 1.0), up = d.y / std::max(0.5 * box.height(), 1.0);
    const Side side = std::abs(across) >= std::abs(up) ? (across > 0.0 ? Side::Right : Side::Left) : (up > 0.0 ? Side::Above : Side::Below);
    std::optional<View>& kept = m_shown[static_cast<size_t>(side)];
    if (!kept) {
        kept.emplace();
        kept->kind = ViewKind::Projected;
        kept->parent = m_parent;
        kept->side = side;
    }
    m_look.apply(*kept);
    m_placing = kept->id;
    for (int i = 0; i < 2; ++i) {
        const std::shared_ptr<const drawing::Projection> before = kept->projection;
        preview([&](DrawingModel& m, Sheet& s) {
            View v = *kept;
            v.at = at;
            if (v.projection && !v.projection->box.isEmpty()) {
                v.at = at - v.projection->box.middle() * v.drawnScale;
            }
            drawing::addView(m, s, std::move(v)); // refresh() lines it up with its parent
        });
        if (const View* shown = document().sheet().view(kept->id)) {
            *kept = *shown;
        }
        if (before == kept->projection && before) {
            break;
        }
    }
}

void ProjectedViewCommand::sheetMoved(const SheetHit& hit) {
    if (!m_parent.isNull()) {
        show(hit.at);
    }
}

void ProjectedViewCommand::sheetClicked(const SheetHit& hit) {
    if (m_parent.isNull()) {
        if (!hit.view.isNull()) {
            setParent(hit.view);
        }
        return;
    }
    show(hit.at);
    if (document().previewing()) {
        document().endPreview(tr("Projected View"));
        m_shown = {};
        m_placing = {};
        m_host.showStatus(tr("Placed. Click for another one, or OK."));
    }
}

void ProjectedViewCommand::sheetLeft() { document().cancelPreview(); }

bool ProjectedViewCommand::escapePressed() {
    if (m_parent.isNull() || committed().views.size() < 2) {
        return false;
    }
    setParent({});
    return true;
}

bool ProjectedViewCommand::accept() {
    document().cancelPreview(); // what was clicked is placed already
    return true;
}

// --- Section View -----------------------------------------------------------------------------------

void SectionViewCommand::begin() {
    PropertyPanel& panel = m_host.panel();
    PanelGroup* group = panel.addGroup(tr("Section"));
    m_label = new QLineEdit(drawing::nextLabel(document().model()));
    m_label->setMaxLength(4);
    group->addRow(tr("Letter"), m_label);
    m_flip = group->addCheck(tr("Look the other way"), false);
    View look;
    look.hiddenLines = look.tangentLines = false;
    m_look.build(panel.addGroup(tr("Display")), look, document().model().standard, tr("Its parent's"), [this] { show(m_at); });
    connect(m_label, &QLineEdit::textChanged, this, [this] { show(m_at); });
    connect(m_flip, &QCheckBox::toggled, this, [this] { show(m_at); });
    prompt();
}

void SectionViewCommand::prompt() {
    m_host.panel().setMessage(m_points == 0   ? tr("Click a point of the cutting line on a view. Holes and corners attract it.")
                              : m_points == 1 ? tr("Click a second point. The cut goes through the whole model.")
                                              : tr("Click where the section view goes."));
}

P2 SectionViewCommand::pointFor(const SheetHit& hit) const {
    const View* v = committed().view(m_parent.isNull() ? viewAround(committed(), hit) : m_parent);
    if (!v) {
        return {};
    }
    P2 at = hit.at;
    if (hit.snap && hit.view == v->id) {
        at = *hit.snap;
    } else if (hit.line >= 0 && hit.view == v->id && v->projection) { // on a circle: through its middle
        const Curve2& c = v->projection->lines[static_cast<size_t>(hit.line)].curve;
        if (c.type == Curve2::Type::Arc) {
            at = v->toSheet(c.center);
        }
    }
    P2 p = v->fromSheet(at);
    if (m_points == 1) { // nearly level or upright is meant to be
        const P2 d = p - m_from;
        if (std::abs(d.y) < 0.12 * std::abs(d.x)) {
            p.y = m_from.y;
        } else if (std::abs(d.x) < 0.12 * std::abs(d.y)) {
            p.x = m_from.x;
        }
    }
    return p;
}

void SectionViewCommand::sheetMoved(const SheetHit& hit) {
    m_at = hit.at;
    if (m_points == 1) {
        m_to = pointFor(hit);
        repaint();
    } else if (m_points == 2) {
        show(hit.at);
    }
}

void SectionViewCommand::sheetClicked(const SheetHit& hit) {
    if (m_points == 0) {
        const QUuid parent = viewAround(committed(), hit);
        if (parent.isNull()) {
            return;
        }
        if (committed().view(parent)->kind == ViewKind::Harness) {
            m_host.panel().setMessage(tr("Choose a model view for a section."));
            return;
        }
        m_from = m_to = pointFor(hit);
        m_parent = parent;
        m_points = 1;
    } else if (m_points == 1) {
        const P2 to = pointFor(hit);
        if (sketch::length(to - m_from) * committed().view(m_parent)->drawnScale < 0.5) {
            return; // a double click
        }
        m_to = to;
        m_points = 2;
        m_shown = {};
    } else {
        show(hit.at);
        emit finishRequested();
        return;
    }
    prompt();
}

void SectionViewCommand::show(P2 at) {
    const View* parent = committed().view(m_parent);
    if (m_points < 2 || !parent) {
        return;
    }
    // The cut is seen from the side the view is put on (first angle: the one across), unless asked otherwise.
    const P2 a = parent->toSheet(m_from), along = sketch::normalized(parent->toSheet(m_to) - a);
    const double side = sketch::dot(at - a, sketch::perpendicular(along));
    const bool straight = std::min(std::abs(along.x), std::abs(along.y)) < 1e-9;
    bool reversed = side < 0.0;
    if (straight && document().model().firstAngle) {
        reversed = !reversed;
    }
    reversed = reversed != m_flip->isChecked();
    std::optional<View>& kept = m_shown[reversed ? 1 : 0];
    if (!kept) {
        kept.emplace();
        kept->kind = ViewKind::Section;
        kept->parent = m_parent;
        kept->from = reversed ? m_to : m_from;
        kept->to = reversed ? m_from : m_to;
    }
    kept->label = m_label->text().trimmed().isEmpty() ? drawing::nextLabel(document().committed()) : m_label->text().trimmed();
    m_look.apply(*kept);
    m_placing = kept->id;
    for (int i = 0; i < 2; ++i) {
        const std::shared_ptr<const drawing::Projection> before = kept->projection;
        preview([&](DrawingModel& m, Sheet& s) {
            View v = *kept;
            v.at = at;
            if (v.projection && !v.projection->box.isEmpty()) {
                v.at = at - v.projection->box.middle() * v.drawnScale;
            }
            drawing::addView(m, s, std::move(v));
        });
        if (const View* shown = document().sheet().view(kept->id)) {
            *kept = *shown;
        }
        if (before == kept->projection && before) {
            break;
        }
    }
}

bool SectionViewCommand::escapePressed() {
    if (m_points == 0) {
        return false;
    }
    document().cancelPreview();
    m_placing = {};
    if (--m_points == 0) {
        m_parent = {};
    }
    prompt();
    repaint();
    return true;
}

bool SectionViewCommand::accept() {
    if (m_points < 2 || !document().previewing()) {
        m_host.showStatus(tr("Pick two points of the cutting line first."));
        return false;
    }
    document().endPreview(tr("Section View"));
    return true;
}

std::vector<drawing::Item> SectionViewCommand::overlay() const {
    const View* parent = committed().view(m_parent);
    if (m_points != 1 || !parent) {
        return {};
    }
    View cut;
    cut.from = m_from;
    cut.to = m_to;
    if (sketch::length(m_to - m_from) * parent->drawnScale < 0.5) {
        return {mark(parent->toSheet(m_from))};
    }
    const drawing::CuttingLine line = drawing::cuttingLine(*parent, cut);
    return {mark(parent->toSheet(m_from)), {drawing::Layer::Centre, {}, -1, Curve2::line(line.from, line.to)}};
}

// --- Detail View ------------------------------------------------------------------------------------

void DetailViewCommand::begin() {
    PropertyPanel& panel = m_host.panel();
    PanelGroup* group = panel.addGroup(tr("Detail"));
    m_label = new QLineEdit(drawing::nextLabel(document().model()));
    m_label->setMaxLength(4);
    group->addRow(tr("Letter"), m_label);
    m_scale = group->addChoice(tr("Scale"), {});
    fillScales(m_scale, document().model().standard, std::nullopt, tr("Twice its parent's"));
    connect(m_label, &QLineEdit::textChanged, this, [this] { show(m_at); });
    connect(m_scale, &QComboBox::currentTextChanged, this, [this] { show(m_at); });
    prompt();
}

void DetailViewCommand::prompt() {
    m_host.panel().setMessage(m_step == 0   ? tr("Click the middle of what to show larger, on a view.")
                              : m_step == 1 ? tr("Click how far the circle reaches.")
                                            : tr("Click where the detail view goes."));
}

void DetailViewCommand::sheetMoved(const SheetHit& hit) {
    m_at = hit.at;
    if (m_step == 1) {
        m_radius = sketch::length(committed().view(m_parent)->fromSheet(hit.at) - m_center);
        repaint();
    } else if (m_step == 2) {
        show(hit.at);
    }
}

void DetailViewCommand::sheetClicked(const SheetHit& hit) {
    if (m_step == 0) {
        const View* v = committed().view(hit.view);
        if (v && v->kind == ViewKind::Harness) {
            m_host.panel().setMessage(tr("Choose a model view for a detail."));
            return;
        }
        if (!v || v->kind == ViewKind::Detail) {
            m_host.showStatus(v ? tr("A detail view cannot show a detail view: pick the view it came from.") : tr("Click on a view."));
            return;
        }
        m_parent = hit.view;
        m_center = v->fromSheet(hit.snap.value_or(hit.at));
        m_step = 1;
    } else if (m_step == 1) {
        const View* v = committed().view(m_parent);
        const double radius = sketch::length(v->fromSheet(hit.at) - m_center);
        if (radius * v->drawnScale < 1.0) {
            return;
        }
        m_radius = radius;
        m_step = 2;
    } else {
        show(hit.at);
        emit finishRequested();
        return;
    }
    prompt();
}

void DetailViewCommand::show(P2 at) {
    if (m_step < 2) {
        return;
    }
    if (m_placing.isNull()) {
        m_placing = QUuid::createUuid();
    }
    preview([&](DrawingModel& m, Sheet& s) {
        View v;
        v.id = m_placing;
        v.kind = ViewKind::Detail;
        v.parent = m_parent;
        v.center = m_center;
        v.radius = m_radius;
        v.at = at;
        v.scale = scaleOf(m_scale);
        v.label = m_label->text().trimmed().isEmpty() ? drawing::nextLabel(m) : m_label->text().trimmed();
        if (const View* parent = s.view(m_parent)) {
            v.hiddenLines = parent->hiddenLines;
            v.tangentLines = parent->tangentLines;
        }
        drawing::addView(m, s, std::move(v));
    });
}

bool DetailViewCommand::escapePressed() {
    if (m_step == 0) {
        return false;
    }
    document().cancelPreview();
    m_placing = {};
    if (--m_step == 0) {
        m_parent = {};
    }
    prompt();
    repaint();
    return true;
}

bool DetailViewCommand::accept() {
    if (m_step < 2 || !document().previewing()) {
        m_host.showStatus(tr("Click the middle and the size of the circle first."));
        return false;
    }
    document().endPreview(tr("Detail View"));
    return true;
}

std::vector<drawing::Item> DetailViewCommand::overlay() const {
    const View* parent = committed().view(m_parent);
    if (m_step != 1 || !parent) {
        return {};
    }
    std::vector<drawing::Item> out{mark(parent->toSheet(m_center))};
    if (m_radius > 0.0) {
        out.push_back(inView(*parent, Curve2::circle(m_center, m_radius)));
    }
    return out;
}

// --- View Properties --------------------------------------------------------------------------------

QString ViewPropertiesCommand::title() const { return tr("View Properties"); }

void ViewPropertiesCommand::configurationChoices(const View& view) {
    const QSignalBlocker block(m_configuration);
    m_configuration->clear();
    m_configuration->addItem(tr("Follow part"), QString());
    const auto& source = document().cache().get(view.file);
    if (source.part && !source.assembly) {
        for (const auto& row : source.part->configurations) {
            m_configuration->addItem(row.name, row.name);
        }
    }
    if (m_configuration->findData(view.configuration) < 0) {
        m_configuration->addItem(tr("%1 (missing)").arg(view.configuration), view.configuration);
    }
    m_configuration->setCurrentIndex(m_configuration->findData(view.configuration));
    m_configuration->setEnabled(!source.assembly);
}

void ViewPropertiesCommand::begin() {
    const View* v = committed().view(m_id);
    if (!v) {
        return;
    }
    const auto changed = [this] { show(); };
    PropertyPanel& panel = m_host.panel();
    if (!v->message.isEmpty()) {
        panel.setMessage(v->message);
    }
    PanelGroup* group = panel.addGroup(v->name);
    if (v->kind == ViewKind::Model) {
        m_fileText = group->addText(QFileInfo(v->file).fileName());
        m_fileText->setToolTip(QDir::toNativeSeparators(v->file));
        auto* replace = new QPushButton(tr("Other Model…"));
        group->addRow(QString(), replace);
        connect(replace, &QPushButton::clicked, this, &ViewPropertiesCommand::replaceModel);
        m_configuration = group->addChoice(tr("Configuration"), {});
        configurationChoices(*v);
        connect(m_configuration, &QComboBox::currentIndexChanged, this, changed);
        m_orientation = group->addChoice(tr("Seen from"), orientationNames(), static_cast<int>(v->orientation));
        m_turns = group->addChoice(tr("Turned left"), turnNames(), v->turns);
        connect(m_orientation, &QComboBox::currentIndexChanged, this, changed);
        connect(m_turns, &QComboBox::currentIndexChanged, this, changed);
    } else if (const View* parent = committed().view(v->parent)) {
        group->addText(tr("From %1").arg(parent->name));
    }
    if (v->kind == ViewKind::Section || v->kind == ViewKind::Detail) {
        m_label = new QLineEdit(v->label);
        m_label->setMaxLength(4);
        group->addRow(tr("Letter"), m_label);
        connect(m_label, &QLineEdit::textChanged, this, changed);
    }
    if (v->kind == ViewKind::Section) {
        m_flip = group->addCheck(tr("Look the other way"), false);
        connect(m_flip, &QCheckBox::toggled, this, changed);
        if (v->assembly) {
            m_cutAll = group->addCheck(tr("Cut shafts and fasteners"), v->cutAll);
            m_cutAll->setToolTip(tr("Off: screws, nuts, washers, pins and shafts stay whole where the cut runs along them"));
            connect(m_cutAll, &QCheckBox::toggled, this, changed);
        }
    }
    if (v->kind == ViewKind::Section || v->kind == ViewKind::Projected) {
        m_aligned = group->addCheck(tr("In line with its parent"), v->aligned);
        connect(m_aligned, &QCheckBox::toggled, this, changed);
    }
    if (v->kind == ViewKind::Detail) {
        m_radius = group->addLength(tr("Circle radius"), v->radius, m_host.units());
        m_radius->setRange(1e-3, 1e6);
        connect(m_radius, &LengthField::valueChanged, this, changed);
    }
    m_look.build(panel.addGroup(tr("Display")), *v, document().model().standard,
                 v->kind == ViewKind::Model    ? tr("The sheet's")
                 : v->kind == ViewKind::Detail ? tr("Twice its parent's")
                                               : tr("Its parent's"),
                 changed);
}

void ViewPropertiesCommand::replaceModel() {
    const View* v = committed().view(m_id);
    const QString path = QFileDialog::getOpenFileName(&m_host.panel(), tr("Other Model"), v ? QFileInfo(v->file).absolutePath() : QString(),
                                                      tr("Parts and assemblies (*.blpart *.blasm)"));
    if (path.isEmpty()) {
        return;
    }
    View probe;
    if (!load(probe, path, document().cache())) {
        m_host.panel().setMessage(probe.message);
        return;
    }
    m_file = probe.file;
    configurationChoices(probe);
    m_fileText->setText(QFileInfo(path).fileName());
    m_fileText->setToolTip(QDir::toNativeSeparators(path));
    m_host.panel().setMessage(tr("Annotations find their edges again where the models share them; the others are marked red."));
    show();
}

void ViewPropertiesCommand::show() {
    preview([this](DrawingModel&, Sheet& s) {
        View* v = s.view(m_id);
        if (!v) {
            return;
        }
        // The middle stays where it is when the view turns or grows.
        const P2 middle = v->projection && !v->projection->box.isEmpty() ? v->toSheet(v->projection->box.middle()) : v->at;
        const bool turned = m_orientation && (static_cast<int>(v->orientation) != m_orientation->currentIndex() ||
                                              v->turns != m_turns->currentIndex());
        if (!m_file.isEmpty()) {
            load(*v, m_file, document().cache());
        }
        if (m_orientation) {
            v->configuration = m_configuration->currentData().toString();
            v->orientation = static_cast<drawing::Orientation>(m_orientation->currentIndex());
            v->turns = m_turns->currentIndex();
        }
        if (m_label && !m_label->text().trimmed().isEmpty()) {
            v->label = m_label->text().trimmed();
        }
        if (m_flip && m_flip->isChecked()) {
            std::swap(v->from, v->to);
        }
        if (m_cutAll) {
            v->cutAll = m_cutAll->isChecked();
        }
        if (m_aligned) {
            v->aligned = m_aligned->isChecked();
        }
        if (m_radius) {
            v->radius = m_radius->value();
        }
        m_look.apply(*v);
        if (v->kind == ViewKind::Model && !turned && m_file.isEmpty() && v->projection) {
            v->at = middle - v->projection->box.middle() * v->scale.value_or(s.scale);
        }
    });
}

bool ViewPropertiesCommand::accept() {
    const View* now = document().previewing() ? document().sheet().view(m_id) : nullptr;
    if (!now) {
        return true; // nothing changed
    }
    const View changed = *now;
    document().cancelPreview();
    const size_t index = static_cast<size_t>(document().sheetIndex());
    document().transact(tr("Edit View"), [&](DrawingModel& m) {
        if (View* v = m.sheets[index].view(m_id)) {
            *v = changed;
        }
        return true;
    });
    return true;
}

} // namespace bl::ui
