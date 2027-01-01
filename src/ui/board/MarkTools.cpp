#include "ui/board/MarkTools.h"

#include "board/LayoutLook.h"
#include "board/Marks.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"
#include "ui/board/PropertyRows.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QShortcut>

#include <algorithm>
#include <utility>

namespace bl::ui {

using board::Drawing;
using board::Layer;
using board::LayerKind;
using board::PrintText;
using board::Property;
using planar::Length;
using planar::Point;

namespace {

Drawing written(const QString& text, LayerKind on) {
    return {QUuid::createUuid(), {{on}, PrintText{{}, text, planar::fromMm(1.0), planar::fromMm(0.15), 0.0, board::kPen}}};
}

// What was chosen last, for the next time.
struct Chosen {
    Drawing text = written(QStringLiteral("{name} {revision}"), LayerKind::Silkscreen), layerName = written(QStringLiteral("{layer}"), LayerKind::Copper),
            note = written(QStringLiteral("{layers}"), LayerKind::Notes), logo{QUuid::createUuid(), {{LayerKind::Silkscreen}, board::PrintArea{}}};
    QString file;
    Length width = planar::fromMm(10.0), dot = planar::fromMm(1.0), ring = planar::fromMm(0.5), hole = planar::fromMm(3.0);
    double angle = 0.0; // of the logo
    int what = 0;
    bool bottom = false;
};
Chosen& chosen() {
    static Chosen all;
    return all;
}

void makeVisible(LayoutView& view, Layer layer) {
    view.changeLook([&](board::Look& look) {
        for (board::LayerLook& l : look.layers) l.visible = l.visible || l.layer == board::sceneLayer(layer);
    });
}

} // namespace

QString MarkCommand::id() const {
    return m_kind == Kind::Text ? QStringLiteral("board.text") : m_kind == Kind::Logo ? QStringLiteral("board.logo") : QStringLiteral("board.marks");
}
QString MarkCommand::title() const { return m_kind == Kind::Text ? tr("Text on Board") : m_kind == Kind::Logo ? tr("Logo") : tr("Marks for Making"); }
QString MarkCommand::iconName() const {
    return m_kind == Kind::Text ? QStringLiteral("board-text") : m_kind == Kind::Logo ? QStringLiteral("board-logo") : QStringLiteral("board-marks");
}

bool MarkCommand::isWhat(What what) const { return m_kind == Kind::Making && chosen().what == what; }

Drawing* MarkCommand::drawing() const {
    Chosen& c = chosen();
    return m_kind == Kind::Text ? &c.text : m_kind == Kind::Logo ? &c.logo : c.what == LayerName ? &c.layerName : c.what >= Dimensions ? &c.note : nullptr;
}

void MarkCommand::start() {
    if (!begin()) return;
    Chosen& c = chosen();
    const QList<Layer> there = board::allLayers(document()->design().layout.stack);
    for (Drawing* d : {&c.text, &c.logo, &c.layerName}) { // the last board may have had others
        if (!there.contains(d->print.layer)) d->print.layer = {LayerKind::Silkscreen, m_view->layout().look().fromBelow};
    }
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(m_kind == Kind::Text   ? tr("Type the text and click where it goes. {name}, {revision}, {date} and {layer} fill themselves in and follow the board.")
                     : m_kind == Kind::Logo ? tr("Choose a file with closed shapes (SVG, DXF) or a black and white picture, and click where the logo goes.")
                                            : tr("What helps to make the board: marks that machines find their place by, holes for tools, and notes that keep themselves up to date."));
    PanelGroup* group = panel.addGroup(m_kind == Kind::Text ? tr("Text") : m_kind == Kind::Logo ? tr("Logo") : tr("Mark"));
    if (m_kind == Kind::Text) {
        m_words = new QLineEdit(std::get<PrintText>(c.text.print.shape).text);
        m_words->setObjectName(QStringLiteral("MarkWords"));
        group->addRow(tr("Text"), m_words);
        connect(m_words, &QLineEdit::textChanged, this, [this](const QString& words) {
            std::get<PrintText>(chosen().text.print.shape).text = words;
            remake();
        });
    } else if (m_kind == Kind::Logo) {
        m_open = new QPushButton(c.file.isEmpty() ? tr("Choose File\u2026") : QFileInfo(c.file).fileName());
        group->addRow(tr("File"), m_open);
        connect(m_open, &QPushButton::clicked, this, [this] {
            const QString file = QFileDialog::getOpenFileName(m_view, tr("Logo"), chosen().file, tr("Drawings and pictures (*.svg *.dxf *.png *.bmp *.pbm *.jpg *.jpeg);;All files (*)"));
            if (!file.isEmpty()) open(file);
        });
    }
    m_rows = new PropertyRows(group, [this] { return m_view ? m_view->layout().unit() : board::BoardUnit::Millimetre; });
    connect(m_rows, &PropertyRows::said, this, [this](const QString& why) { m_host.showStatus(why, 6000); });
    connect(m_rows, &PropertyRows::changed, this, [this](const Property& property, const QVariant& to) {
        set(property, to);
        QMetaObject::invokeMethod(this, [this] { showRows(); }, Qt::QueuedConnection); // a row that goes may be what changed
    });
    m_text = panel.addGroup(tr("Place"))->addText();
    auto* back = new QShortcut(QKeySequence(Qt::Key_Backspace), m_view);
    back->setContext(Qt::WidgetShortcut);
    connect(back, &QShortcut::activated, this, [this] { this->back(); });
    connect(this, &QObject::destroyed, back, &QObject::deleteLater);
    connect(document(), &doc::DocumentBase::modelChanged, this, [this] {
        if (m_kind != Kind::Logo) remake(); // the board's name may be another now
        emit stateChanged();
    });
    showRows();
    if (m_words) {
        m_words->setFocus();
        m_words->selectAll();
    }
}

void MarkCommand::showRows() {
    if (!document() || !m_rows) return;
    const Chosen& c = chosen();
    QList<Property> rows;
    const auto length = [&](const char* key, const QString& label, Length value) {
        rows.append({QLatin1String(key), label, Property::Kind::Length, QVariant::fromValue<qint64>(value), {}});
    };
    if (m_kind == Kind::Making) {
        QList<std::pair<QString, QString>> all;
        for (const QString& name : {tr("Alignment Marks"), tr("Tooling Hole"), tr("Name of a Layer"), tr("Dimensions of the Outline"), tr("Table of Layers"), tr("Table of Drills")}) {
            all.emplaceBack(QString::number(all.size()), name);
        }
        rows.append({QStringLiteral("what"), tr("What"), Property::Kind::Choice, QString::number(c.what), all});
    }
    if (isWhat(Alignment)) {
        rows.append({QStringLiteral("side"), tr("Side"), Property::Kind::Choice, c.bottom ? QStringLiteral("bottom") : QStringLiteral("top"),
                     {{QStringLiteral("top"), tr("Top")}, {QStringLiteral("bottom"), tr("Bottom")}}});
        length("dot", tr("Diameter"), c.dot);
        length("ring", tr("Free ring"), c.ring);
    } else if (isWhat(Tooling)) {
        length("hole", tr("Diameter"), c.hole);
    } else if (m_kind == Kind::Logo) {
        length("span", tr("Width"), c.width);
        rows.append({QStringLiteral("turn"), tr("Angle"), Property::Kind::Angle, c.angle, {}});
    }
    if (const Drawing* d = drawing()) {
        board::Design alone = document()->design();
        alone.layout.drawings = {};
        alone.layout.drawings.put(*d);
        const bool isNote = d->print.layer.kind == LayerKind::Notes && d == &c.note;
        const QStringList wanted = isNote ? QStringList{"height", "width"} : QStringList{"layer", "font", "height", "width", "angle", "negative"};
        for (const Property& p : board::propertiesOf(alone, {d->id})) {
            if (wanted.contains(p.key)) rows.append(p);
        }
        makeVisible(*m_view, d->print.layer);
    } else {
        makeVisible(*m_view, {LayerKind::Copper, isWhat(Alignment) && c.bottom});
    }
    m_rows->show(rows);
    remake();
}

void MarkCommand::set(const Property& property, const QVariant& to) {
    if (!document()) return;
    Chosen& c = chosen();
    const QString& key = property.key;
    for (const auto& [name, length] : {std::pair{"dot", &c.dot}, {"ring", &c.ring}, {"hole", &c.hole}, {"span", &c.width}}) {
        if (key != QLatin1String(name)) continue;
        if (const Length now = to.toLongLong(); now >= planar::fromMm(0.01) && now <= board::kBoardLimit) {
            *length = now;
        } else {
            m_host.showStatus(tr("It has to be at least %1 mm.").arg(0.01), 6000);
        }
        return;
    }
    if (key == QLatin1String("what")) {
        c.what = to.toString().toInt();
        m_points.clear();
    } else if (key == QLatin1String("side")) {
        c.bottom = to.toString() == QLatin1String("bottom");
        m_points.clear();
    } else if (key == QLatin1String("turn")) {
        c.angle = board::turnOf(to.toDouble());
    } else if (Drawing* d = drawing()) {
        board::Design alone = document()->design();
        alone.layout.drawings = {};
        alone.layout.drawings.put(*d);
        if (QString why; board::setProperty(alone, {d->id}, key, to, &why)) {
            *d = *alone.layout.drawings.find(d->id);
        } else if (!why.isEmpty()) {
            m_host.showStatus(why, 6000);
        }
    }
}

void MarkCommand::open(const QString& file) {
    chosen().file = file;
    if (m_open) m_open->setText(QFileInfo(file).fileName());
    remake();
    if (m_view) m_view->setFocus();
}

void MarkCommand::unitsChanged() { showRows(); }

bool MarkCommand::accept() { // all that was clicked is there already
    cancel();
    return true;
}

void MarkCommand::cancel() {
    if (document()) disconnect(document(), nullptr, this, nullptr);
    CopperTool::cancel();
}

void MarkCommand::remake() {
    if (!document()) return;
    Chosen& c = chosen();
    const board::Design& design = document()->design();
    m_ghost.clear();
    m_trouble.clear();
    m_warning.clear();
    Drawing* d = drawing();
    try {
        if (isWhat(Tooling)) {
            m_ghost = planar::Area::circle({}, c.hole / 2).rings();
        } else if (m_kind == Kind::Logo) {
            if (c.file.isEmpty()) {
                m_trouble = tr("Choose a file first.");
            } else {
                const Layer on = d->print.layer;
                const board::Logo logo = board::readLogo(c.file, on, {}, c.width, c.angle, board::lineMinimum(design, on));
                d->print = logo.print;
                m_warning = logo.warning;
                m_ghost = board::areaOf(logo.print).rings();
            }
        } else if (d) {
            auto& text = std::get<PrintText>(d->print.shape);
            if (d == &c.note) text.text = isWhat(Layers) ? QStringLiteral("{layers}") : isWhat(Drills) ? QStringLiteral("{drills}") : QStringLiteral("{width}");
            if (text.text.trimmed().isEmpty()) {
                m_trouble = tr("Type a text first.");
            } else if (isWhat(Dimensions)) { // these are made where the pointer is
                if (board::boardOf(design).empty()) m_trouble = tr("Give the board a closed outline first.");
            } else {
                m_ghost = board::textInk(std::get<PrintText>(board::filledIn(design, d->print).shape), d->print.layer.bottom).rings();
                const Length least = board::lineMinimum(design, d->print.layer);
                if (text.font == board::kPen && text.width < least) {
                    m_warning = tr("The rules of this board ask for lines of at least %1 here.").arg(board::shown(least, m_view->layout().unit()));
                }
            }
        }
    } catch (const std::exception& e) {
        m_trouble = QString::fromUtf8(e.what());
    }
    show();
}

QString MarkCommand::hint() const {
    if (!m_trouble.isEmpty()) return m_trouble;
    if (isWhat(Alignment)) {
        return m_points.isEmpty() ? tr("Click three places that are no straight line, such as three corners of the board. Ask who fits the parts which sizes they want.")
                                  : tr("%1 of 3 places. Backspace takes the last one back.").arg(m_points.size());
    }
    if (isWhat(Tooling)) return tr("Click where the hole goes. It becomes part of the outline's sketch.");
    if (isWhat(Dimensions)) return tr("Click beside a corner of the board: the width stands at that height, the depth at that side.");
    const QString where = tr("Click where its middle goes.");
    return m_warning.isEmpty() ? where : m_warning + QStringLiteral("\n") + where;
}

void MarkCommand::show() {
    if (!m_view || !document() || !m_text) return;
    const Chosen& c = chosen();
    board::AreaDraft draft;
    const auto put = [&](const std::vector<planar::Ring>& rings, Point by) {
        for (const planar::Ring& ring : rings) {
            planar::Ring& moved = draft.rings.emplace_back(ring);
            for (Point& p : moved) p = p + by;
        }
    };
    if (isWhat(Alignment)) {
        QList<Point> all = m_points;
        if (m_at) all << *m_at;
        for (const Point at : all) {
            put(planar::Area::circle(at, c.dot / 2).rings(), {});
            put(planar::Area::circle(at, c.dot / 2 + c.ring).rings(), {});
        }
    } else if (m_at && isWhat(Dimensions) && m_trouble.isEmpty()) {
        for (const auto* field : {"{width}", "{depth}"}) {
            board::Print print = c.note.print;
            auto& text = std::get<PrintText>(print.shape);
            text.text = QLatin1String(field);
            text.at = *m_at;
            put(board::textInk(std::get<PrintText>(board::filledIn(document()->design(), print).shape), false).rings(), {});
        }
    } else if (m_at) {
        put(m_ghost, *m_at);
    }
    m_text->setText(hint());
    m_view->setDraft(draft.rings.empty() ? std::nullopt : std::optional(std::move(draft)));
}

void MarkCommand::sheetMoved(const SheetHit& hit) {
    m_at = placeOf(hit);
    show();
}

void MarkCommand::sheetClicked(const SheetHit& hit) {
    if (!document()) return;
    m_at = placeOf(hit);
    if (!m_trouble.isEmpty()) {
        m_host.showStatus(m_trouble, 6000);
        return;
    }
    try {
        place(*m_at);
    } catch (const std::exception& e) {
        m_host.showStatus(QString::fromUtf8(e.what()), 6000);
    }
    emit stateChanged();
    show();
}

void MarkCommand::place(Point at) {
    const Chosen& c = chosen();
    board::BoardDocument& board = *document();
    if (isWhat(Tooling)) {
        board::toolingHole(board, at, c.hole);
        return;
    }
    if (isWhat(Alignment)) {
        board::checkDot(board.check(), board.design(), board::alignmentDot(at, c.dot, c.ring, c.bottom));
        if (m_points.size() < 2) {
            if (!m_points.contains(at)) m_points << at;
            return;
        }
        const QList<Point> all = m_points + QList<Point>{at};
        board.transact(tr("Alignment Marks"), [&](board::Design& d) {
            board::alignmentDots(d, all, c.dot, c.ring, c.bottom);
            return true;
        });
        m_points.clear();
        return;
    }
    QUuid made;
    const Drawing like = *drawing();
    board.transact(isWhat(Dimensions) ? tr("Dimensions of the Outline") : isWhat(Layers) || isWhat(Drills) ? tr("Table") : title(), [&](board::Design& d) {
        if (isWhat(Dimensions)) {
            const auto& text = std::get<PrintText>(like.print.shape);
            board::outlineDimensions(d, at, text.height, text.width);
            return true;
        }
        board::Print print = like.print;
        if (auto* text = std::get_if<PrintText>(&print.shape)) {
            text->at = at;
        } else {
            for (Point& p : std::get<board::PrintArea>(print.shape).outline) p = p + at;
        }
        made = board::putMark(d, print, like.negative);
        return true;
    });
    if (!made.isNull()) m_view->setSelection({made});
}

void MarkCommand::back() {
    if (m_points.isEmpty()) return;
    m_points.removeLast();
    emit stateChanged();
    show();
}

bool MarkCommand::escapePressed() {
    if (m_points.isEmpty()) return false;
    m_points.clear();
    emit stateChanged();
    show();
    return true;
}

void MarkCommand::undo() {
    if (!m_points.isEmpty()) {
        back();
    } else if (document()) {
        document()->undo();
        show();
    }
}

void MarkCommand::redo() {
    if (m_points.isEmpty() && document()) {
        document()->redo();
        show();
    }
}

// --- names of parts ----------------------------------------------------------------------------------------------

static board::LabelStyle& lastLabels() { // what was chosen the last time
    static board::LabelStyle style;
    return style;
}

void LabelsCommand::start() {
    if (!begin()) return;
    const board::LabelStyle first = lastLabels();
    for (const QUuid& id : m_view->selected()) {
        if (document()->design().layout.placements.contains(id)) m_chosen.insert(id);
    }
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(tr("Puts the names and the values of the parts beside them, all turned the same way, off pads, holes, parts and each other. "
                        "They belong to their parts and go along when these are moved."));
    PanelGroup* group = panel.addGroup(tr("Labels"));
    m_height = group->addLength(tr("Height"), planar::toMm(first.height), m_host.units());
    m_width = group->addLength(tr("Line width"), planar::toMm(first.width), m_host.units());
    m_way = group->addChoice(tr("Read from"), {tr("Below"), tr("The right")}, first.angle == 90.0 ? 1 : 0);
    m_values = group->addCheck(tr("Values too"), first.values);
    m_values->setObjectName(QStringLiteral("LabelValues"));
    if (!m_chosen.isEmpty()) m_only = group->addCheck(m_chosen.size() == 1 ? tr("Only the selected part") : tr("Only the %1 selected parts").arg(m_chosen.size()), true);
    group->addText(tr("What is locked keeps its labels as they are."));
}

bool LabelsCommand::accept() {
    if (!document()) return true;
    const board::LabelStyle style{planar::fromMm(m_height->value()), planar::fromMm(m_width->value()), m_way->currentIndex() == 1 ? 90.0 : 0.0, m_values->isChecked()};
    board::ArrangedLabels done;
    try {
        document()->transact(title(), [&](board::Design& d) {
            done = board::arrangeLabels(d, style, m_only && m_only->isChecked() ? m_chosen : QSet<QUuid>());
            return done.placed > 0;
        });
    } catch (const std::exception& e) {
        m_host.showStatus(QString::fromUtf8(e.what()), 6000);
        return false;
    }
    lastLabels() = style;
    makeVisible(*m_view, {LayerKind::Silkscreen});
    makeVisible(*m_view, {LayerKind::Silkscreen, true});
    QString told = tr("%1 labels are in order.").arg(done.placed);
    if (const QStringList& left = done.without; !left.isEmpty()) {
        const QString names = QStringList(left.mid(0, 8)).join(QStringLiteral(", "));
        told += QLatin1Char(' ') + (left.size() > 8 ? tr("There is no room beside %1 and %2 more. Smaller letters may help.").arg(names).arg(left.size() - 8)
                                                    : tr("There is no room beside %1. Smaller letters may help.").arg(names));
    }
    m_host.showStatus(told, done.without.isEmpty() ? 6000 : 12000);
    return true;
}

} // namespace bl::ui
