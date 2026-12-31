#include "ui/AnnotationCommands.h"

#include "drawing/Annotations.h"
#include "drawing/AutoDimension.h"
#include "sketch/Geometry.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>

#include <algorithm>
#include <cmath>

namespace bl::ui {

using drawing::Anchor;
using drawing::Annotation;
using drawing::AnnotationType;
using drawing::Curve2;
using drawing::DimensionType;
using drawing::DrawingModel;
using drawing::P2;
using drawing::Sheet;
using drawing::Tolerance;
using drawing::View;

namespace {

// Adds the annotation with its text at `at` on the sheet, whatever it holds on to.
void addAt(const DrawingModel& model, Sheet& sheet, Annotation n, P2 at) {
    n.place = {};
    sheet.annotations.push_back(std::move(n));
    drawing::resolveAnnotations(model, sheet);
    Annotation& added = sheet.annotations.back();
    added.place = at - drawing::originOf(sheet, added);
}

// Where the text of one that is there is.
P2 textOfAt(const Sheet& sheet, const Annotation& n) { return drawing::originOf(sheet, n) + n.place; }

// What was clicked: the line, or its end when the click was close to that.
std::optional<Anchor> anchorOn(const View* view, const SheetHit& hit) {
    if (!view || hit.line < 0 || view->id != hit.view) {
        return std::nullopt;
    }
    if (hit.snap) {
        return drawing::anchorFor(*view, hit.line, view->fromSheet(*hit.snap), 0.1 / view->drawnScale);
    }
    return drawing::anchorFor(*view, hit.line);
}

QDoubleSpinBox* addNumber(PanelGroup* group, const QString& label, double value, double lowest, double highest, int decimals) {
    auto* box = new QDoubleSpinBox;
    box->setDecimals(decimals);
    box->setRange(lowest, highest);
    box->setValue(value);
    group->addRow(label, box);
    return box;
}

QSpinBox* addCount(PanelGroup* group, const QString& label, int value) {
    auto* box = new QSpinBox;
    box->setRange(1, 999);
    box->setValue(value);
    group->addRow(label, box);
    return box;
}

QDoubleSpinBox* addTextHeight(PanelGroup* group, double value) {
    auto* box = addNumber(group, QObject::tr("Text height"), value, 0.0, 100.0, 1);
    box->setSuffix(QObject::tr(" mm"));
    box->setSingleStep(0.5);
    box->setSpecialValueText(QObject::tr("Standard"));
    return box;
}

} // namespace

// --- Dimension --------------------------------------------------------------------------------------

namespace {

const std::vector<DimensionType>& dimensionTypes() { // as the panel lists them, after Automatic
    static const std::vector<DimensionType> types{DimensionType::Horizontal, DimensionType::Vertical, DimensionType::Aligned,
                                                  DimensionType::Angle,      DimensionType::Radius,   DimensionType::Diameter,
                                                  DimensionType::OrdinateX,  DimensionType::OrdinateY, DimensionType::Chamfer};
    return types;
}

bool isOrdinate(DimensionType type) { return type == DimensionType::OrdinateX || type == DimensionType::OrdinateY; }

} // namespace

void DimensionCommand::begin() {
    PropertyPanel& panel = m_host.panel();
    PanelGroup* measure = panel.addGroup(tr("Measure"));
    m_type = measure->addChoice(QString(), {tr("Automatic"), tr("Horizontal"), tr("Vertical"), tr("Aligned"), tr("Angle"), tr("Radius"),
                                            tr("Diameter"), tr("Ordinate, along X"), tr("Ordinate, along Y"), tr("Chamfer")});
    m_count = addCount(measure, tr("How many"), 1);
    m_count->setToolTip(tr("\"4×\" in front: how many of these there are"));

    PanelGroup* text = panel.addGroup(tr("Text"));
    m_prefix = new QLineEdit;
    text->addRow(tr("Before"), m_prefix);
    m_suffix = new QLineEdit;
    text->addRow(tr("After"), m_suffix);
    m_text = new QLineEdit;
    m_text->setPlaceholderText(QStringLiteral("<DIM>"));
    m_text->setToolTip(tr("Shown instead of the value; <DIM> stands for it"));
    text->addRow(tr("Instead"), m_text);
    m_decimals = text->addChoice(tr("Decimals"), {tr("The drawing's"), QStringLiteral("0"), QStringLiteral("1"), QStringLiteral("2"),
                                                  QStringLiteral("3"), QStringLiteral("4"), QStringLiteral("5"), QStringLiteral("6")});

    PanelGroup* tolerance = panel.addGroup(tr("Tolerance"));
    m_tolerance = tolerance->addChoice(QString(), {tr("None"), tr("Symmetric"), tr("Deviation"), tr("Limits"), tr("Reference")});
    m_upper = addNumber(tolerance, tr("Upper"), 0.1, -1e4, 1e4, 4);
    m_lower = addNumber(tolerance, tr("Lower"), -0.1, -1e4, 1e4, 4);

    const Annotation* editing = committed().annotation(m_editing);
    if (editing) {
        m_view = editing->view;
        m_first = editing->anchors[0];
        if (editing->anchors[1].kind != Anchor::Kind::None) {
            m_second = editing->anchors[1];
        }
        m_at = textOfAt(committed(), *editing);
        fill(*editing);
    } else {
        Annotation fresh;
        const bool inch = document().model().units.system == UnitSystem::Inch;
        fresh.tolerance.upper = inch ? 0.005 * 25.4 : 0.1;
        fresh.tolerance.lower = -fresh.tolerance.upper;
        fill(fresh);
        m_type->setCurrentIndex(0);
    }
    const auto update = [this] { changed(); };
    for (QComboBox* box : {m_type, m_decimals, m_tolerance}) {
        connect(box, &QComboBox::currentIndexChanged, this, update);
    }
    for (QLineEdit* edit : {m_prefix, m_suffix, m_text}) {
        connect(edit, &QLineEdit::textChanged, this, update);
    }
    for (QDoubleSpinBox* box : {m_upper, m_lower}) {
        connect(box, &QDoubleSpinBox::valueChanged, this, update);
    }
    connect(m_count, &QSpinBox::valueChanged, this, update);
    prompt();
}

void DimensionCommand::prompt() {
    QString text;
    if (!m_editing.isNull()) {
        const Annotation* n = committed().annotation(m_editing);
        text = n && !n->message.isEmpty() ? n->message : tr("Click on the sheet to put the text there.");
    } else if (!m_first) {
        text = tr("Click an edge, a circle or the end of an edge.");
    } else if (!m_second) {
        text = m_first->at == Anchor::At::Whole
                   ? tr("Click where the text goes, or a second edge or point. Esc picks another one.")
                   : tr("Click a second edge or point. Esc picks another one.");
    } else {
        text = tr("Click where the text goes. Esc picks another second one.");
    }
    m_host.panel().setMessage(text);
}

// The tolerance fields are in the drawing's unit, or degrees.
void DimensionCommand::unitsFor(DimensionType type) {
    const double factor = type == DimensionType::Angle ? 1.0 : units::lengthFactor(document().model().units.system);
    const QString suffix = type == DimensionType::Angle
                               ? QStringLiteral("°")
                               : QLatin1Char(' ') + QString::fromUtf8(units::lengthSymbol(document().model().units.system));
    const QSignalBlocker quietUpper(m_upper), quietLower(m_lower);
    for (QDoubleSpinBox* box : {m_upper, m_lower}) {
        const double value = box->value() * m_factor / factor;
        box->setSuffix(suffix);
        box->setDecimals(factor > 1.0 ? 4 : 3);
        box->setSingleStep(factor > 1.0 ? 0.001 : 0.01);
        box->setValue(value);
    }
    m_factor = factor;
}

void DimensionCommand::fill(const Annotation& n) {
    m_filling = true;
    const auto& types = dimensionTypes();
    m_type->setCurrentIndex(static_cast<int>(std::find(types.begin(), types.end(), n.dimension) - types.begin()) + 1);
    m_count->setValue(n.count);
    m_prefix->setText(n.prefix);
    m_suffix->setText(n.suffix);
    m_text->setText(n.text);
    m_decimals->setCurrentIndex(std::clamp(n.decimals, -1, 6) + 1);
    m_tolerance->setCurrentIndex(static_cast<int>(n.tolerance.kind));
    m_factor = 1.0; // as stored
    if (n.tolerance.kind != Tolerance::Kind::None || n.tolerance.upper != 0.0 || n.tolerance.lower != 0.0) {
        m_upper->setValue(n.tolerance.upper);
        m_lower->setValue(n.tolerance.lower);
    }
    unitsFor(n.dimension);
    m_filling = false;
    enableTolerance();
}

void DimensionCommand::enableTolerance() {
    const auto kind = static_cast<Tolerance::Kind>(m_tolerance->currentIndex());
    const bool two = kind == Tolerance::Kind::Deviation || kind == Tolerance::Kind::Limits;
    m_upper->setEnabled(two || kind == Tolerance::Kind::Symmetric);
    m_lower->setEnabled(two);
}

void DimensionCommand::readInto(Annotation& n) const {
    n.count = m_count->value();
    n.prefix = m_prefix->text();
    n.suffix = m_suffix->text();
    n.text = m_text->text();
    n.decimals = m_decimals->currentIndex() - 1;
    n.tolerance.kind = static_cast<Tolerance::Kind>(m_tolerance->currentIndex());
    const bool one = n.tolerance.kind == Tolerance::Kind::Symmetric;
    const bool two = n.tolerance.kind == Tolerance::Kind::Deviation || n.tolerance.kind == Tolerance::Kind::Limits;
    n.tolerance.upper = one || two ? m_upper->value() * m_factor : 0.0;
    n.tolerance.lower = two ? m_lower->value() * m_factor : 0.0;
}

void DimensionCommand::changed() {
    if (m_filling) {
        return;
    }
    enableTolerance();
    if (!m_editing.isNull() || document().previewing()) {
        show(m_at);
    }
}

bool DimensionCommand::show(P2 at, const Anchor* extra) {
    m_at = at;
    const View* v = committed().view(m_view);
    if (!v || !m_first) {
        return false;
    }
    const Anchor* second = m_second ? &*m_second : extra;
    std::optional<DimensionType> type;
    if (m_type->currentIndex() > 0) {
        type = dimensionTypes()[static_cast<size_t>(m_type->currentIndex() - 1)];
    } else {
        type = drawing::dimensionFor(*v, *m_first, second, v->fromSheet(at));
    }
    if (!type) {
        document().cancelPreview();
        return false;
    }
    unitsFor(*type);
    if (m_editing.isNull() && m_placing.isNull()) {
        m_placing = QUuid::createUuid();
    }
    const QUuid id = m_editing.isNull() ? m_placing : m_editing;
    preview([&](DrawingModel& m, Sheet& s) {
        if (!m_editing.isNull()) { // it keeps its place in the order
            if (Annotation* n = s.annotation(m_editing)) {
                n->dimension = *type;
                readInto(*n);
                drawing::resolveAnnotations(m, s);
                n->place = at - drawing::originOf(s, *n);
            }
            return;
        }
        Annotation n;
        n.id = id;
        n.type = AnnotationType::Dimension;
        n.view = m_view;
        n.anchors[0] = *m_first;
        if (second) {
            n.anchors[1] = *second;
        }
        n.dimension = *type;
        readInto(n);
        addAt(m, s, std::move(n), at);
    });
    const Annotation* shown = document().sheet().annotation(id);
    const bool fits = shown && shown->state != drawing::AnnotationState::Dangling;
    if (!fits && m_editing.isNull()) {
        document().cancelPreview();
        showPreviewMessage(tr("What is picked has no such dimension."));
        return false;
    }
    showPreviewMessage(fits ? QString() : shown ? shown->message : QString());
    return fits;
}

void DimensionCommand::sheetMoved(const SheetHit& hit) {
    if (!m_editing.isNull() || !m_first) {
        return;
    }
    if (!m_second && hit.line >= 0) {
        const std::optional<Anchor> other = anchorOn(committed().view(m_view), hit);
        if (other && *other != *m_first && show(hit.at, &*other)) {
            return;
        }
    }
    if (m_second || m_first->at == Anchor::At::Whole) {
        show(hit.at);
    } else {
        document().cancelPreview();
    }
}

void DimensionCommand::sheetClicked(const SheetHit& hit) {
    if (!m_editing.isNull()) {
        show(hit.at);
        return;
    }
    if (!m_first) {
        if (const std::optional<Anchor> a = anchorOn(committed().view(hit.view), hit)) {
            m_view = hit.view;
            m_first = a;
            prompt();
        }
        return;
    }
    if (!m_second && hit.line >= 0) {
        const std::optional<Anchor> other = anchorOn(committed().view(m_view), hit);
        if (other && *other != *m_first && show(hit.at, &*other)) {
            m_second = other;
            sheetView().setTool(this); // lines no longer light up
            prompt();
            return;
        }
    }
    place(hit.at);
}

bool DimensionCommand::pick(const QUuid& view, int line, std::optional<P2> end) {
    const View* v = committed().view(view);
    if (!v || (m_first && view != m_view)) {
        return false;
    }
    const std::optional<Anchor> a = drawing::anchorFor(*v, line, end, 0.1 / v->drawnScale);
    if (!a) {
        return false;
    }
    m_view = view;
    (m_first ? m_second : m_first) = a;
    prompt();
    return true;
}

bool DimensionCommand::place(P2 at) {
    if (!show(at)) {
        return false;
    }
    const Annotation* shown = document().sheet().annotation(m_placing);
    const bool ordinate = shown && isOrdinate(shown->dimension);
    document().endPreview(tr("Dimension"));
    m_placing = {};
    m_second.reset();
    if (!ordinate) { // those go on from the same datum
        m_first.reset();
    }
    sheetView().setTool(this);
    prompt();
    return true;
}

void DimensionCommand::sheetLeft() {
    if (m_editing.isNull()) {
        document().cancelPreview();
    }
}

bool DimensionCommand::escapePressed() {
    if (!m_editing.isNull() || !m_first) {
        return false;
    }
    document().cancelPreview();
    if (m_second) {
        m_second.reset();
    } else {
        m_first.reset();
    }
    sheetView().setTool(this);
    prompt();
    return true;
}

bool DimensionCommand::accept() {
    if (m_editing.isNull()) {
        document().cancelPreview(); // what was clicked is placed already
    } else {
        document().endPreview(tr("Edit Dimension"));
    }
    return true;
}

// --- Note, Hole Callout, Balloon --------------------------------------------------------------------

namespace {

// How many holes like the one of `line` the view shows.
int alike(const View& view, int line) {
    const Curve2& picked = view.projection->lines[static_cast<size_t>(line)].curve;
    const std::optional<Anchor> anchor = drawing::anchorFor(view, line);
    const doc::Feature* hole = anchor ? drawing::holeOf(view, *anchor) : nullptr;
    if (!hole || !picked.isCircle()) {
        return 1;
    }
    std::vector<P2> places;
    for (int i = 0; i < static_cast<int>(view.projection->lines.size()); ++i) {
        const Curve2& c = view.projection->lines[static_cast<size_t>(i)].curve;
        if (!c.isCircle() || std::abs(c.radius - picked.radius) > 1e-6 ||
            std::any_of(places.begin(), places.end(), [&](P2 p) { return sketch::length(p - c.center) < 1e-6; })) {
            continue;
        }
        const std::optional<Anchor> a = drawing::anchorFor(view, i);
        if (a && drawing::holeOf(view, *a) == hole) {
            places.push_back(c.center);
        }
    }
    return std::max(1, static_cast<int>(places.size()));
}

} // namespace

QString LeaderCommand::id() const {
    return m_type == AnnotationType::Note          ? QStringLiteral("annotate.note")
           : m_type == AnnotationType::HoleCallout ? QStringLiteral("annotate.holeCallout")
                                                   : QStringLiteral("annotate.balloon");
}

QString LeaderCommand::title() const {
    return m_type == AnnotationType::Note ? tr("Note") : m_type == AnnotationType::HoleCallout ? tr("Hole Callout") : tr("Balloon");
}

QString LeaderCommand::iconName() const {
    return m_type == AnnotationType::Note          ? QStringLiteral("note")
           : m_type == AnnotationType::HoleCallout ? QStringLiteral("hole-callout")
                                                   : QStringLiteral("balloon");
}

void LeaderCommand::begin() {
    const Annotation* editing = committed().annotation(m_editing);
    const Annotation shown = editing ? *editing : Annotation{};
    PropertyPanel& panel = m_host.panel();
    PanelGroup* group = panel.addGroup(tr("Text"));
    m_text = new QPlainTextEdit(shown.text);
    m_text->setTabChangesFocus(true);
    m_text->setFixedHeight(m_text->fontMetrics().lineSpacing() * (m_type == AnnotationType::Note ? 6 : 2) + 12);
    group->form()->addRow(m_text);
    if (m_type == AnnotationType::Note) {
        auto* field = new QPushButton(tr("Insert Field…"));
        field->setToolTip(tr("What the drawing or the model says, kept up to date"));
        group->form()->addRow(field);
        connect(field, &QPushButton::clicked, this, &LeaderCommand::insertField);
    } else if (m_type == AnnotationType::HoleCallout) {
        m_text->setPlaceholderText(tr("<DIM>: what the hole is"));
        m_count = addCount(group, tr("How many"), shown.count);
        connect(m_count, &QSpinBox::valueChanged, this, &LeaderCommand::changed);
    } else {
        m_text->setPlaceholderText(tr("The item's number"));
    }
    m_height = addTextHeight(group, shown.textHeight);
    connect(m_text, &QPlainTextEdit::textChanged, this, &LeaderCommand::changed);
    connect(m_height, &QDoubleSpinBox::valueChanged, this, &LeaderCommand::changed);
    if (editing) {
        m_at = textOfAt(committed(), *editing);
    }
    if (m_type == AnnotationType::Note) {
        m_text->setFocus();
        m_text->selectAll();
    }
    prompt();
}

void LeaderCommand::prompt() {
    QString text;
    if (!m_editing.isNull()) {
        const Annotation* n = committed().annotation(m_editing);
        text = n && !n->message.isEmpty() ? n->message : tr("Click on the sheet to put the text there.");
    } else if (m_anchor) {
        text = tr("Click where the text goes. Esc picks another edge.");
    } else if (m_type == AnnotationType::Note) {
        text = tr("Type the text, then click its place; or first the edge it speaks of.");
    } else if (m_type == AnnotationType::HoleCallout) {
        text = tr("Click the edge of a hole.");
    } else {
        text = tr("Click an edge of the component.");
    }
    m_host.panel().setMessage(text);
}

void LeaderCommand::insertField() {
    QMenu menu;
    for (const QString& name : drawing::titleFields()) {
        menu.addAction(name, this, [this, name] { m_text->insertPlainText(QLatin1Char('{') + name + QLatin1Char('}')); });
    }
    const auto* button = qobject_cast<QWidget*>(sender());
    menu.exec(button ? button->mapToGlobal(QPoint(0, button->height())) : QCursor::pos());
    m_text->setFocus();
}

void LeaderCommand::readInto(Annotation& n) const {
    n.text = m_text->toPlainText();
    while (n.text.endsWith(QLatin1Char('\n'))) {
        n.text.chop(1);
    }
    n.textHeight = m_height->value();
    if (m_count) {
        n.count = m_count->value();
    }
}

void LeaderCommand::changed() {
    if (!m_editing.isNull()) {
        preview([this](DrawingModel&, Sheet& s) {
            if (Annotation* n = s.annotation(m_editing)) {
                readInto(*n);
                n->place = m_at - drawing::originOf(s, *n);
            }
        });
    } else if (document().previewing()) {
        show(m_at);
    }
}

void LeaderCommand::show(P2 at) {
    m_at = at;
    if (m_type == AnnotationType::Note && m_text->toPlainText().trimmed().isEmpty()) {
        document().cancelPreview();
        return;
    }
    if (m_placing.isNull()) {
        m_placing = QUuid::createUuid();
    }
    preview([&](DrawingModel& m, Sheet& s) {
        Annotation n;
        n.id = m_placing;
        n.type = m_type;
        n.view = m_view;
        n.component = m_component;
        if (m_anchor) {
            n.anchors[0] = *m_anchor;
        }
        readInto(n);
        addAt(m, s, std::move(n), at);
    });
}

void LeaderCommand::sheetMoved(const SheetHit& hit) {
    if (!m_editing.isNull()) {
        return;
    }
    if (m_anchor) {
        show(hit.at);
    } else if (m_type == AnnotationType::Note) {
        if (hit.line >= 0) { // a click would pick the line
            document().cancelPreview();
        } else {
            m_view = hit.view;
            show(hit.at);
        }
    }
}

void LeaderCommand::sheetClicked(const SheetHit& hit) {
    if (!m_editing.isNull()) {
        m_at = hit.at;
        changed();
        return;
    }
    if (!m_anchor && hit.line >= 0) {
        const View* v = committed().view(hit.view);
        std::optional<Anchor> a = anchorOn(v, hit);
        if (!a) {
            return;
        }
        if (m_type == AnnotationType::HoleCallout) {
            a = drawing::anchorFor(*v, hit.line); // the whole circle, not a point of it
            const bool round = drawing::geometryOf(*v, *a).round;
            if (!round && !drawing::holeOf(*v, *a)) {
                m_host.showStatus(tr("That is not the edge of a hole."));
                return;
            }
            const QSignalBlocker quiet(m_count);
            m_count->setValue(alike(*v, hit.line));
        } else if (m_type == AnnotationType::Balloon && v->kind == drawing::ViewKind::Harness) {
            if (m_text->toPlainText().isEmpty()) {
                const auto count = std::ranges::count_if(committed().annotations, [&](const Annotation& n) {
                    return n.view == v->id && n.type == AnnotationType::Balloon;
                });
                m_text->setPlainText(QString::number(count + 1));
            }
        } else if (m_type == AnnotationType::Balloon) {
            m_component = drawing::componentOf(*v, v->projection->lines[static_cast<size_t>(hit.line)].body);
            if (m_component.isNull()) {
                m_host.showStatus(tr("Balloons are for views of assemblies."));
                return;
            }
            if (drawing::itemNumber(document().model(), committed(), *v, m_component, &*a) == 0) {
                m_host.showStatus(tr("That component is not in the bill of materials."));
            }
        }
        m_view = hit.view;
        m_anchor = a;
        sheetView().setTool(this);
        if (m_type == AnnotationType::Note && m_text->toPlainText().trimmed().isEmpty()) {
            m_host.panel().setMessage(tr("Now type the text, then click its place."));
            m_text->setFocus();
        } else {
            prompt();
        }
        return;
    }
    if (!m_anchor) {
        if (m_type != AnnotationType::Note) {
            return;
        }
        m_view = hit.view;
    }
    show(hit.at);
    if (!document().previewing()) {
        m_host.showStatus(tr("Type the text first."));
        m_text->setFocus();
        return;
    }
    document().endPreview(title());
    m_placing = {};
    m_anchor.reset();
    m_component = {};
    sheetView().setTool(this);
    if (m_type == AnnotationType::Note) {
        emit finishRequested();
        return;
    }
    prompt();
}

void LeaderCommand::sheetLeft() {
    if (m_editing.isNull()) {
        document().cancelPreview();
    }
}

bool LeaderCommand::escapePressed() {
    if (!m_anchor || !m_editing.isNull()) {
        return false;
    }
    document().cancelPreview();
    m_anchor.reset();
    sheetView().setTool(this);
    prompt();
    return true;
}

bool LeaderCommand::accept() {
    if (m_editing.isNull()) {
        document().cancelPreview(); // what was clicked is placed already
        return true;
    }
    if (m_type == AnnotationType::Note && m_text->toPlainText().trimmed().isEmpty()) {
        m_host.showStatus(tr("Type the text first."));
        return false;
    }
    document().endPreview(tr("Edit %1").arg(title()));
    return true;
}

// --- Centre Mark, Centreline ------------------------------------------------------------------------

QString CentreCommand::id() const {
    return m_type == AnnotationType::CentreMark ? QStringLiteral("annotate.centreMark") : QStringLiteral("annotate.centreline");
}
QString CentreCommand::title() const { return m_type == AnnotationType::CentreMark ? tr("Centre Mark") : tr("Centreline"); }
QString CentreCommand::iconName() const {
    return m_type == AnnotationType::CentreMark ? QStringLiteral("centre-mark") : QStringLiteral("centre-line");
}

void CentreCommand::begin() {
    PanelGroup* group = m_host.panel().addGroup(title());
    group->addText(m_type == AnnotationType::CentreMark
                       ? tr("A click inside a view, beside its lines, marks everything round it shows.")
                       : tr("Two round edges give the circle about the first one's centre through the second one's."));
    prompt();
}

void CentreCommand::prompt() {
    m_host.panel().setMessage(m_type == AnnotationType::CentreMark ? tr("Click circles and arcs.")
                              : m_first                            ? tr("Click the second edge. Esc picks another first one.")
                                                                   : tr("Click a cylinder's side, or the first of two edges."));
}

void CentreCommand::sheetClicked(const SheetHit& hit) {
    const View* v = committed().view(hit.view);
    if (!v) {
        return;
    }
    const size_t index = static_cast<size_t>(document().sheetIndex());
    if (hit.line < 0) {
        if (m_first) {
            return;
        }
        size_t added = 0;
        document().transact(title(), [&](DrawingModel& m) {
            added = drawing::addCentres(m, m.sheets[index], hit.view).size();
            return added > 0;
        });
        m_host.showStatus(added > 0 ? tr("Added %n centre mark(s) and centreline(s).", nullptr, static_cast<int>(added))
                                    : tr("Everything round in this view is marked."));
        return;
    }
    const std::optional<Anchor> a = drawing::anchorFor(*v, hit.line);
    if (!a) {
        return;
    }
    const drawing::AnchorGeometry g = drawing::geometryOf(*v, *a);
    Annotation n;
    n.type = m_type;
    n.view = hit.view;
    n.anchors[0] = *a;
    if (m_type == AnnotationType::CentreMark) {
        if (!g.round || g.across) {
            m_host.showStatus(tr("Centre marks go on circles and arcs."));
            return;
        }
        const bool there = std::any_of(committed().annotations.begin(), committed().annotations.end(), [&](const Annotation& o) {
            return o.type == AnnotationType::CentreMark && o.view == hit.view && o.geometry[0] &&
                   sketch::length(o.geometry[0]->center - g.center) < 1e-6;
        });
        if (there) {
            m_host.showStatus(tr("It has a centre mark."));
            return;
        }
    } else if (m_first) {
        if (hit.view != m_view || *a == *m_first) {
            return;
        }
        const drawing::AnchorGeometry first = drawing::geometryOf(*v, *m_first);
        const bool circles = first.round && g.round && !first.across && !g.across;
        const bool lines = first.curve && g.curve && first.curve->type == Curve2::Type::Line && g.curve->type == Curve2::Type::Line;
        if (!circles && !lines) {
            m_host.showStatus(tr("Pick two straight edges, or two round ones."));
            return;
        }
        n.anchors = {*m_first, *a};
        m_first.reset();
    } else if (!(g.round && g.across)) {
        m_view = hit.view;
        m_first = a;
        prompt();
        return;
    }
    document().transact(title(), [&](DrawingModel& m) {
        m.sheets[index].annotations.push_back(n);
        return true;
    });
    prompt();
}

bool CentreCommand::escapePressed() {
    if (!m_first) {
        return false;
    }
    m_first.reset();
    prompt();
    return true;
}

// --- Sketch -----------------------------------------------------------------------------------------

QString SheetSketchCommand::id() const {
    return m_shape == Shape::Line ? QStringLiteral("sheet.line") : m_shape == Shape::Rectangle ? QStringLiteral("sheet.rectangle") : QStringLiteral("sheet.circle");
}
QString SheetSketchCommand::title() const {
    return !m_editing.isNull() ? tr("Line Style") : m_shape == Shape::Line ? tr("Line") : m_shape == Shape::Rectangle ? tr("Rectangle") : tr("Circle");
}
QString SheetSketchCommand::iconName() const {
    return m_shape == Shape::Line ? QStringLiteral("line") : m_shape == Shape::Rectangle ? QStringLiteral("rectangle") : QStringLiteral("circle");
}

void SheetSketchCommand::begin() {
    const Annotation* editing = committed().annotation(m_editing);
    PanelGroup* group = m_host.panel().addGroup(tr("Line"));
    m_style = group->addChoice(tr("Style"), {tr("Thick"), tr("Thin"), tr("Dashed"), tr("Centreline")},
                               static_cast<int>(editing ? editing->style : drawing::SketchStyle::Thick));
    if (editing) {
        connect(m_style, &QComboBox::currentIndexChanged, this, [this](int style) {
            preview([&](DrawingModel&, Sheet& s) {
                if (Annotation* n = s.annotation(m_editing)) {
                    n->style = static_cast<drawing::SketchStyle>(style);
                }
            });
        });
        return;
    }
    m_host.panel().setMessage(m_shape == Shape::Circle ? tr("Click the middle, then how far it reaches. Started inside a view, it moves with the view.")
                              : m_shape == Shape::Line ? tr("Click point after point; Esc ends the line. Started inside a view, it moves with the view.")
                                                       : tr("Click two opposite corners. Started inside a view, it moves with the view."));
}

P2 SheetSketchCommand::pointFor(const SheetHit& hit) const {
    P2 p = hit.snap.value_or(hit.at);
    if (m_from && m_shape == Shape::Line && !hit.snap) { // nearly level or upright is meant to be
        const P2 d = p - *m_from;
        if (std::abs(d.y) < 0.05 * std::abs(d.x)) {
            p.y = m_from->y;
        } else if (std::abs(d.x) < 0.05 * std::abs(d.y)) {
            p.x = m_from->x;
        }
    }
    return p;
}

std::vector<Curve2> SheetSketchCommand::curves(P2 a, P2 b) const {
    switch (m_shape) {
    case Shape::Line: return {Curve2::line(a, b)};
    case Shape::Circle: return {Curve2::circle(a, sketch::length(b - a))};
    case Shape::Rectangle: break;
    }
    const P2 c{b.x, a.y}, d{a.x, b.y};
    return {Curve2::line(a, c), Curve2::line(c, b), Curve2::line(b, d), Curve2::line(d, a)};
}

void SheetSketchCommand::sheetMoved(const SheetHit& hit) {
    if (m_from) {
        m_to = pointFor(hit);
        repaint();
    }
}

void SheetSketchCommand::sheetClicked(const SheetHit& hit) {
    if (!m_editing.isNull()) {
        return;
    }
    const P2 at = pointFor(hit);
    if (!m_from) {
        m_view = hit.view;
        m_from = m_to = at;
        repaint();
        return;
    }
    const P2 d = at - *m_from;
    if (m_shape == Shape::Rectangle ? std::min(std::abs(d.x), std::abs(d.y)) < 0.1 : sketch::length(d) < 0.1) {
        return; // a double click
    }
    const View* v = committed().view(m_view);
    Annotation n;
    n.type = AnnotationType::Sketch;
    n.view = v ? m_view : QUuid();
    n.style = static_cast<drawing::SketchStyle>(m_style->currentIndex());
    n.curves = v ? curves(v->fromSheet(*m_from), v->fromSheet(at)) : curves(*m_from, at);
    const size_t index = static_cast<size_t>(document().sheetIndex());
    document().transact(title(), [&](DrawingModel& m) {
        m.sheets[index].annotations.push_back(std::move(n));
        return true;
    });
    if (m_shape == Shape::Line) {
        m_from = m_to = at;
    } else {
        m_from.reset();
    }
    repaint();
}

bool SheetSketchCommand::escapePressed() {
    if (!m_from) {
        return false;
    }
    m_from.reset();
    repaint();
    return true;
}

bool SheetSketchCommand::accept() {
    if (!m_editing.isNull()) {
        document().endPreview(tr("Line Style"));
    }
    return true;
}

std::vector<drawing::Item> SheetSketchCommand::overlay() const {
    std::vector<drawing::Item> out;
    if (m_from) {
        for (const Curve2& c : curves(*m_from, m_to)) {
            out.push_back({drawing::Layer::Dimension, {}, -1, c});
        }
    }
    return out;
}

} // namespace bl::ui
