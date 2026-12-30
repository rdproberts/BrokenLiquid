#include "ui/board/CopperGroup.h"

#include "ui/PropertyPanel.h"
#include "ui/board/LayoutView.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

using board::CopperFill;

CopperGroup::CopperGroup(LayoutView* view, QWidget* parent) : QWidget(parent), m_view(view) {
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    auto* group = new PanelGroup(tr("Copper Areas"), false, this);
    auto* line = new QWidget(group);
    auto* row = new QHBoxLayout(line);
    row->setContentsMargins(0, 0, 0, 0);
    m_state = new QLabel(line);
    m_state->setObjectName(QStringLiteral("CopperState"));
    m_state->setWordWrap(true);
    m_fill = new QPushButton(tr("Fill Now"), line);
    m_fill->setObjectName(QStringLiteral("FillCopper"));
    m_fill->setToolTip(tr("Fill all areas that are out of date"));
    row->addWidget(m_state, 1);
    row->addWidget(m_fill);
    group->addRow({}, line);
    m_byItself = group->addCheck(tr("Fill after each change"), true);
    m_byItself->setToolTip(tr("In the background. Otherwise areas are shown as out of date until you fill them"));
    m_weakTitle = group->addText();
    m_weakTitle->setWordWrap(true);
    m_weak = new QListWidget(group);
    m_weak->setObjectName(QStringLiteral("WeakPads"));
    m_weak->setToolTip(tr("Click one to see it"));
    group->addRow({}, m_weak);
    rows->addWidget(group);

    connect(m_fill, &QPushButton::clicked, this, [this] { m_view->document()->copper().fillSoon(); show(); });
    connect(m_byItself, &QCheckBox::clicked, m_view, &LayoutView::setFillsByItself);
    connect(m_weak, &QListWidget::itemClicked, this, [this](const QListWidgetItem* item) {
        if (const auto i = static_cast<std::size_t>(m_weak->row(item)); i < m_places.size()) {
            const Weak place = m_places[i]; // selecting may bring other rows
            m_view->setSelection({place.part});
            m_view->centreOn(place.at);
        }
    });
    connect(view, &LayoutView::contentsChanged, this, &CopperGroup::show, Qt::QueuedConnection);
    connect(view, &LayoutView::lookChanged, this, &CopperGroup::show);
    show();
}

void CopperGroup::show() {
    const board::BoardDocument* document = m_view ? m_view->document() : nullptr;
    const auto* areas = document ? &document->design().layout.areas : nullptr;
    setVisible(areas && !areas->isEmpty());
    if (!areas || areas->isEmpty()) {
        return;
    }
    const CopperFill& copper = document->copper();
    m_byItself->setChecked(copper.mode() == CopperFill::Mode::Fill);
    int behind = 0;
    std::vector<std::pair<QString, Weak>> weak;
    const board::Parts& parts = m_view->layout().layout().parts();
    for (const board::CopperArea& area : *areas) {
        const auto state = copper.stateOf(area.id);
        behind += state != CopperFill::State::Filled;
        const board::Filling* filling = copper.fillingOf(area.id);
        for (std::size_t i = 0; filling && state == CopperFill::State::Filled && i < filling->weak.size(); ++i) {
            const board::WeakPad& w = filling->weak[i];
            const board::Placement* part = document->design().layout.placements.find(w.pad.id);
            QString name = tr("Via");
            if (part) {
                const board::Component* component = board::component(document->circuit(), part->component);
                const auto pads = parts.pads(*part);
                const auto pad = std::ranges::find(pads, w.pad.index, &board::PlacedPad::index);
                name = tr("%1 pad %2").arg(component ? board::referenceOf(document->circuit(), *component, part->path) : QString(),
                                           pad == pads.end() ? QString() : pad->pad.number);
            }
            weak.emplace_back(w.spokes == 0   ? tr("%1: not joined").arg(name)
                              : w.spokes == 1 ? tr("%1: one spoke").arg(name)
                                              : tr("%1: %2 spokes").arg(name).arg(w.spokes),
                              Weak{w.pad.id, w.at});
        }
    }
    const bool busy = copper.isBusy() && (m_view->isSlowFill() || copper.mode() != CopperFill::Mode::Fill);
    m_state->setText(behind == 0                                                ? tr("All are filled.")
                     : busy                                                     ? tr("Being filled…")
                     : copper.isBusy() && copper.mode() == CopperFill::Mode::Fill ? m_state->text() // for a moment
                     : behind == 1                                              ? tr("One is out of date.")
                                                                                : tr("%1 are out of date.").arg(behind));
    m_fill->setEnabled(behind > 0 && !copper.isBusy());
    std::ranges::sort(weak, {}, [](const auto& w) { return std::tuple(w.first, w.second.at.x, w.second.at.y); });
    std::vector<Weak> places;
    QStringList texts;
    for (const auto& [text, place] : weak) {
        texts << text;
        places.push_back(place);
    }
    QStringList now;
    for (int i = 0; i < m_weak->count(); ++i) now << m_weak->item(i)->text();
    if (now != texts) {
        m_weak->clear();
        m_weak->addItems(texts);
    }
    m_places = std::move(places);
    m_weakTitle->setVisible(!texts.isEmpty());
    m_weakTitle->setText(tr("Pads with too few spokes:"));
    m_weak->setVisible(!texts.isEmpty());
    const int height = m_weak->sizeHintForRow(0);
    m_weak->setFixedHeight(std::max(1, static_cast<int>(std::min<qsizetype>(4, texts.size()))) * std::max(height, 16) + 2 * m_weak->frameWidth() + 2);
}

} // namespace bl::ui
