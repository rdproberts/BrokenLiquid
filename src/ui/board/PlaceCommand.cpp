#include "ui/board/PlaceCommand.h"

#include "board/PageEdit.h"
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
    stamp();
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
    m_view = view->board()->schematic();
    PanelGroup* group = m_host.panel().addGroup(m_part ? m_part->whole.part.name : tr("What was copied"));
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
    m_host.panel().setMessage(m_part ? tr("Click where it goes. Esc ends.") : tr("Click where it goes. Esc leaves it away."));
    m_view->setTool(this);
    m_view->setFocus();
    show();
}

void PlaceCommand::unitsChanged() { show(); }

void PlaceCommand::cancel() {
    if (m_view && !m_part && !m_made.isEmpty()) {
        m_view->setTool(nullptr);
        m_view->setSelection(m_made); // to move it on at once
    }
}

void PlaceCommand::show() {
    if (!m_view || !m_view->document()) {
        return;
    }
    const board::Design& design = m_view->document()->design();
    if (m_part) {
        const board::Component* placed = board::component(design.circuit, m_placed);
        if (!placed) { // none yet, or it was undone
            m_unit = 1;
        }
        board::Component& c = m_stamp.circuit.components.front();
        const QString prefix = m_part->whole.symbol->prefix;
        c.reference = m_unit > 1 ? placed->reference : board::nextReference(design.circuit, prefix.isEmpty() ? QStringLiteral("U") : prefix);
        m_stamp.circuit.pages.front().symbols.front().unit = m_unit;
        if (m_next) {
            const int units = static_cast<int>(m_part->whole.symbol->units.size());
            m_next->setText(units > 1 ? tr("Next: %1, piece %2 of %3").arg(c.reference).arg(m_unit).arg(units) : tr("Next: %1").arg(c.reference));
        }
    }
    electrical::Page page = m_stamp.circuit.pages.front();
    electrical::transform(page, electrical::idsOn(page), m_pose);
    m_items = board::itemsOf(m_stamp, page, design.drafting.symbols);
    m_view->update();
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
    const bool next = m_part && m_unit > 1; // the next piece of one that is there
    QUuid part;
    const QString label = m_part ? tr("Place %1").arg(m_stamp.circuit.components.front().reference) : tr("Paste");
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
        m_made = board::paste(design, page, m_stamp, pose);
        if (m_part && !m_made.isEmpty()) {
            part = design.circuit.components.constLast().id;
        }
        return !m_made.isEmpty();
    });
    if (!done) {
        m_host.showStatus(tr("Nothing of it can go on this page."), 6000);
        return false;
    }
    if (!m_part) {
        emit finishRequested();
        return true;
    }
    m_placed = next ? m_placed : part;
    m_unit = m_unit < m_part->whole.symbol->units.size() ? m_unit + 1 : 1;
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
