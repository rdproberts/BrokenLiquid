#include "ui/board/PlaceCommand.h"

#include "board/CircuitCopy.h"
#include "board/NetEdit.h"
#include "board/Pieces.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

#include <algorithm>

namespace bl::ui {

using electrical::kGrid;
using planar::Point;

namespace {

Point toGrid(drawing::P2 at) {
    const auto snap = [](double mm) { return static_cast<std::int64_t>(std::llround(planar::fromMm(mm) / static_cast<double>(kGrid))) * kGrid; };
    return {snap(at.x), snap(at.y)};
}

} // namespace

PlaceCommand::PlaceCommand(CommandHost& host, PickedPart part, std::function<void()> another)
    : InteractiveCommand(host), m_part(std::move(part)), m_another(std::move(another)) {
    m_symbol = m_part->whole.symbol;
    stamp();
}

PlaceCommand::PlaceCommand(CommandHost& host, const board::Design& design, const QUuid& component, int unit)
    : InteractiveCommand(host), m_placed(component), m_unit(unit), m_onlyThis(true) {
    const board::Component* c = board::component(design.circuit, component);
    const electrical::Symbol* symbol = c ? design.symbols->find(c->symbol) : nullptr;
    if (!symbol) {
        return; // nothing to place: start() ends it
    }
    m_symbol = std::make_shared<const electrical::Symbol>(*symbol);
    m_stamp.keep(*symbol);
    m_stamp.circuit.components.append(*c);
    electrical::Page page{.id = QUuid::createUuid()};
    page.symbols.append({QUuid::createUuid(), component, 1});
    m_stamp.circuit.pages.append(page);
}

PlaceCommand::PlaceCommand(CommandHost& host, board::Design copied) : InteractiveCommand(host), m_stamp(std::move(copied)) {
    electrical::Page& page = m_stamp.circuit.pages.front();
    const QSet<QUuid> all = electrical::idsOn(page);
    const Point middle = board::middleOf(m_stamp, page.id, all);
    electrical::transform(page, all, {Point{} - middle});
}

void PlaceCommand::stamp() {
    m_stamp = {};
    const board::Component c = board::take(m_stamp, m_part->whole, m_part->value, m_part->footprint);
    electrical::Page page{.id = QUuid::createUuid()};
    page.symbols.append({QUuid::createUuid(), c.id, m_unit});
    m_stamp.circuit.pages.append(page);
}

void PlaceCommand::start() {
    DocumentView* view = m_host.activeView();
    if (!view || !view->board()) {
        return;
    }
    if (m_stamp.circuit.pages.isEmpty()) {
        emit finishRequested();
        return;
    }
    m_view = view->board()->schematic();
    if (m_part) {
        choosePiece();
    }
    PanelGroup* group = m_host.panel().addGroup(m_part ? m_part->whole.part.name : m_symbol ? m_symbol->title : tr("What was copied"));
    if (m_symbol && !m_part) {
        m_next = group->addText();
    }
    if (m_part) {
        m_next = group->addText();
        if (m_part->whole.part.family != electrical::Quantity::None || !m_part->whole.part.value.isEmpty()) {
            auto* value = new QLineEdit(m_part->value.isEmpty() ? m_part->whole.part.value : m_part->value);
            group->addRow(tr("Value"), value);
            connect(value, &QLineEdit::textEdited, this, [this](const QString& text) {
                m_part->value = text.trimmed();
                stamp();
                show();
            });
        }
        if (const auto& all = m_part->whole.part.footprints; all.size() > 1) {
            QStringList names;
            for (const board::FootprintChoice& c : all) {
                names << c.footprint;
            }
            QComboBox* box = group->addChoice(tr("Footprint"), names, static_cast<int>(std::max<qsizetype>(0, names.indexOf(m_part->footprint))));
            connect(box, &QComboBox::currentTextChanged, this, [this](const QString& name) {
                m_part->footprint = name;
                stamp();
            });
        }
    }
    if (m_symbol && m_symbol->units.size() > 1) {
        m_pieces = group->addChoice(tr("Piece"), {});
        connect(m_pieces, &QComboBox::activated, this, [this](int at) {
            const auto chosen = m_pieces->itemData(at).value<std::pair<QUuid, int>>();
            m_placed = chosen.first, m_unit = chosen.second;
            show();
            m_view->setFocus();
        });
    }
    const bool named = !m_stamp.circuit.pages.front().labels.isEmpty();
    if (!m_symbol && named) {
        m_names = group->addChoice(tr("Signals"), {tr("Same names"), tr("New names")});
        m_names->setToolTip(tr("Same names join the signals that are called so here. With new ones the copy stands for itself: SDA is SDA_2 then. "
                               "Supplies are the same either way."));
        connect(m_names, &QComboBox::activated, this, [this](int at) {
            takeNewNames(at == 1);
            m_view->setFocus();
        });
    }
    if (!m_symbol) {
        m_notes = group->addText();
        m_notes->setTextFormat(Qt::PlainText);
    }
    auto* row = new QWidget;
    auto* buttons = new QHBoxLayout(row);
    buttons->setContentsMargins(0, 0, 0, 0);
    const auto button = [&](const QString& text, std::function<void()> run) {
        auto* b = new QPushButton(text);
        b->setFocusPolicy(Qt::NoFocus);
        buttons->addWidget(b);
        connect(b, &QPushButton::clicked, this, std::move(run));
    };
    button(tr("Turn (R)"), [this] { turn(); });
    button(tr("Mirror (X)"), [this] { mirror(); });
    group->addRow({}, row);
    if (m_another) {
        auto* other = new QPushButton(tr("Another Component…"));
        group->addRow({}, other);
        connect(other, &QPushButton::clicked, this, [this] { m_another(); }, Qt::QueuedConnection); // this command ends with it
    }
    m_host.panel().setMessage(m_symbol ? tr("Click where it goes. Esc ends.") : tr("Click where it goes. Esc leaves it away."));
    m_view->setTool(this);
    m_view->setFocus();
    unitsChanged();
}

void PlaceCommand::unitsChanged() {
    if (!m_symbol && m_made.isEmpty()) { // not again for the change that put it down
        tryPaste();
    }
    show();
}

void PlaceCommand::takeNewNames(bool on) {
    m_newNames = on;
    if (m_names) {
        m_names->setCurrentIndex(on ? 1 : 0);
    }
    unitsChanged();
}

void PlaceCommand::tryPaste() {
    m_shown.reset();
    if (!m_view || !m_view->document()) {
        return;
    }
    const board::Design& design = m_view->document()->design();
    const Point beside{-planar::fromMm(5080.0), 0}; // touching nothing
    board::Pasted pasted;
    const board::Trial trial = board::tried(design, [&](board::Design& d) {
        pasted = board::pasteCircuit(d, m_view->page(), m_stamp, {{beside}, m_newNames});
        return !pasted.items.isEmpty();
    });
    QStringList said = pasted.notes;
    if (trial.done) {
        const electrical::Page& page = trial.design.circuit.pages.at(board::pageAt(trial.design.circuit, m_view->page()));
        const QSet<QUuid> made(pasted.items.begin(), pasted.items.end());
        m_shown = board::excerpt(trial.design, page.id, made);
        electrical::transform(m_shown->circuit.pages.front(), made, {Point{} - beside});
        said = board::joinedBy(design, trial.design, m_stamp, pasted) + said;
    } else {
        said << tr("Nothing of it can go on this page.");
    }
    if (m_notes) {
        m_notes->setText(said.isEmpty() ? tr("It stands for itself: no net here is joined by a name.") : said.join(QStringLiteral("\n")));
    }
}

void PlaceCommand::cancel() {
    if (m_view && !m_symbol && !m_made.isEmpty()) {
        m_view->setTool(nullptr);
        m_view->setSelection(m_made); // to move it on at once
    }
}

void PlaceCommand::show() {
    if (!m_view || !m_view->document()) {
        return;
    }
    const board::Design& design = m_view->document()->design();
    if (m_symbol) {
        const board::Component* placed = board::component(design.circuit, m_placed);
        const QList<int> free = placed ? board::freePieces(design, m_placed) : QList<int>();
        if (free.isEmpty()) { // all of it is there now, or it was undone
            if (m_onlyThis) {
                QMetaObject::invokeMethod(this, &PlaceCommand::finishRequested, Qt::QueuedConnection);
                return;
            }
            m_unit = m_placed.isNull() ? std::clamp(m_unit, 1, static_cast<int>(m_symbol->units.size())) : 1;
            m_placed = {};
        } else if (!free.contains(m_unit)) {
            m_unit = free.front();
        }
        board::Component& c = m_stamp.circuit.components.front();
        const QString prefix = m_symbol->prefix.isEmpty() ? QStringLiteral("U") : m_symbol->prefix;
        c.reference = !m_placed.isNull() ? placed->reference : board::nextReference(design.circuit, prefix, m_view->page());
        m_stamp.circuit.pages.front().symbols.front().unit = m_unit;
        if (m_next) {
            const int units = static_cast<int>(m_symbol->units.size());
            m_next->setText(units > 1 ? tr("Next: %1, piece %2 of %3").arg(board::nameOf(m_stamp, c, m_unit)).arg(m_unit).arg(units)
                                      : tr("Next: %1").arg(c.reference));
        }
        showPieces();
    }
    const board::Design& drawn = m_shown ? *m_shown : m_stamp;
    electrical::Page page = drawn.circuit.pages.front();
    electrical::transform(page, electrical::idsOn(page), m_pose);
    m_items = board::itemsOf(drawn, page, design.drafting.symbols);
    m_view->update();
}

// A component of this kind that is not drawn whole goes on, if it is of the block of this page.
void PlaceCommand::choosePiece() {
    const board::Design& design = m_view->document()->design();
    const QUuid block = design.circuit.pages.at(std::max(0, board::pageAt(design.circuit, m_view->page()))).block;
    for (const auto& [id, free] : board::waitingPieces(design)) {
        if (board::sameKind(*board::component(design.circuit, id), m_stamp.circuit.components.front()) && board::blockOf(design, id) == block) {
            m_placed = id, m_unit = free.front();
            return;
        }
    }
}

void PlaceCommand::showPieces() {
    if (!m_pieces) {
        return;
    }
    const board::Design& design = m_view->document()->design();
    const QUuid block = design.circuit.pages.at(std::max(0, board::pageAt(design.circuit, m_view->page()))).block;
    const board::Component& own = m_stamp.circuit.components.front();
    m_pieces->clear();
    const auto add = [&](const QString& text, const QUuid& id, int unit) {
        m_pieces->addItem(text, QVariant::fromValue(std::pair(id, unit)));
        if (id == m_placed && unit == m_unit) {
            m_pieces->setCurrentIndex(m_pieces->count() - 1);
        }
    };
    for (const auto& [id, free] : board::waitingPieces(design)) {
        const board::Component& c = *board::component(design.circuit, id);
        if (id != m_placed && (m_onlyThis || !board::sameKind(c, own) || board::blockOf(design, id) != block)) {
            continue;
        }
        for (const int unit : free) {
            add(board::nameOf(design, c, unit), id, unit);
        }
    }
    if (!m_onlyThis) {
        const QString prefix = m_symbol->prefix.isEmpty() ? QStringLiteral("U") : m_symbol->prefix;
        board::Component next = own;
        next.reference = board::nextReference(design.circuit, prefix, m_view->page());
        for (int unit = 1; unit <= m_symbol->units.size(); ++unit) {
            add(tr("New: %1").arg(board::nameOf(m_stamp, next, unit)), {}, unit);
        }
    }
}

void PlaceCommand::turn(int quarters) {
    m_pose = electrical::Pose{{}, quarters & 3}.apply(m_pose);
    show();
}

void PlaceCommand::mirror() {
    m_pose = electrical::Pose{{}, 0, true}.apply(m_pose);
    show();
}

bool PlaceCommand::put(drawing::P2 at) {
    if (!m_view || !m_view->document()) {
        return false;
    }
    board::BoardDocument& document = *m_view->document();
    const QUuid page = m_view->page();
    electrical::Pose pose = m_pose;
    pose.at = toGrid(at);
    const bool next = m_symbol && !m_placed.isNull(); // the next piece of one that is there
    if (const int on = board::pageAt(document.circuit(), page);
        next && on >= 0 && board::blockOf(document.design(), m_placed) != document.circuit().pages.at(on).block) {
        m_host.showStatus(tr("%1 is drawn in another block. All pieces of a component belong to one.").arg(m_stamp.circuit.components.front().reference), 6000);
        return false;
    }
    QUuid part;
    const board::Design before = document.design();
    board::Pasted pasted;
    const QString label = m_symbol ? tr("Place %1").arg(board::nameOf(m_stamp, m_stamp.circuit.components.front(), m_unit)) : tr("Paste");
    const bool done = document.transact(label, [&](board::Design& design) {
        const int number = board::pageAt(design.circuit, page);
        if (number < 0) {
            return false;
        }
        if (next) {
            electrical::PlacedSymbol symbol{QUuid::createUuid(), m_placed, m_unit, pose};
            m_made = {symbol.id};
            design.circuit.pages[number].symbols.append(std::move(symbol));
            return true;
        }
        pasted = board::pasteCircuit(design, page, m_stamp, {pose, m_newNames});
        m_made = pasted.items;
        if (m_part && !m_made.isEmpty()) {
            part = design.circuit.components.constLast().id;
        }
        return !m_made.isEmpty();
    });
    if (!done) {
        m_host.showStatus(tr("Nothing of it can go on this page."), 6000);
        return false;
    }
    if (!m_symbol) {
        const QStringList said = board::joinedBy(before, document.design(), m_stamp, pasted) + pasted.notes;
        if (!said.isEmpty()) {
            m_host.showStatus(said.join(QLatin1Char(' ')), 12000);
        }
        emit finishRequested();
        return true;
    }
    m_placed = next ? m_placed : part;
    const QList<int> free = board::freePieces(document.design(), m_placed); // those after it first
    const auto after = std::ranges::find_if(free, [&](int unit) { return unit > m_unit; });
    m_unit = after != free.end() ? *after : free.value(0, 1);
    show();
    return true;
}

void PlaceCommand::sheetMoved(const SheetHit& hit) { m_at = toGrid(hit.at); }

void PlaceCommand::sheetLeft() { m_at.reset(); }

std::vector<drawing::Item> PlaceCommand::overlay() const {
    std::vector<drawing::Item> out;
    if (m_at) {
        const drawing::P2 by{planar::toMm(m_at->x), planar::toMm(m_at->y)};
        out.reserve(m_items.size());
        for (const drawing::Item& item : m_items) {
            out.push_back(drawing::moved(item, by));
        }
    }
    return out;
}

} // namespace bl::ui
