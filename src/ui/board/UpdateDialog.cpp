#include "ui/board/UpdateDialog.h"

#include "board/PlaceBeside.h"
#include "ui/board/LayoutView.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {
namespace {

using board::LayoutDifference;
using board::Piece;
using Kind = LayoutDifference::Kind;
using Ready = LayoutDifference::Ready;

constexpr int kNumber = Qt::UserRole; // of a line in the list of differences

QString headingOf(Kind kind) {
    switch (kind) {
    case Kind::NewPart: return UpdateDialog::tr("New components");
    case Kind::GonePart: return UpdateDialog::tr("Components that are gone");
    case Kind::Footprint: return UpdateDialog::tr("Footprints");
    case Kind::Value: return UpdateDialog::tr("Values");
    case Kind::Reference: return UpdateDialog::tr("References");
    case Kind::Pins: return UpdateDialog::tr("Pins on another net");
    case Kind::NetName: return UpdateDialog::tr("Names of nets");
    case Kind::Copper: return UpdateDialog::tr("Copper between nets");
    }
    return {};
}

} // namespace

UpdateDialog::UpdateDialog(board::BoardDocument& document, LayoutView& view, Mode mode, QWidget* parent)
    : QDialog(parent), m_document(document), m_view(view), m_mode(mode), m_update(document.design()), m_list(new QTreeWidget), m_note(new QLabel),
      m_status(new QLabel), m_tracks(new QCheckBox(tr("Take away the tracks that led to what is gone"))), m_ok(nullptr), m_wait(new QTimer(this)) {
    setWindowTitle(mode == Mode::Update ? tr("Update from Schematic") : tr("Compare with Schematic"));
    setObjectName(QStringLiteral("UpdateDialog"));
    m_list->setColumnCount(1);
    m_list->header()->hide();
    m_list->setUniformRowHeights(true);
    m_list->setAlternatingRowColors(true);
    m_note->setWordWrap(true);
    m_note->setTextFormat(Qt::PlainText);
    m_note->setMinimumHeight(2 * fontMetrics().lineSpacing());
    m_note->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_status->setTextFormat(Qt::PlainText);
    m_tracks->setToolTip(tr("Back to the next pad or branch. Locked tracks stay. Otherwise all tracks are kept"));
    m_wait->setSingleShot(true);
    m_wait->setInterval(0);

    auto* buttons = new QDialogButtonBox(mode == Mode::Update ? QDialogButtonBox::Ok | QDialogButtonBox::Cancel : QDialogButtonBox::Close);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_note);
    layout->addWidget(m_tracks);
    layout->addWidget(m_status);
    layout->addWidget(buttons);
    m_tracks->setVisible(mode == Mode::Update);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    if (mode == Mode::Update) {
        m_ok = buttons->button(QDialogButtonBox::Ok);
        m_ok->setText(tr("Update"));
    } else {
        m_ok = buttons->addButton(tr("Update…"), QDialogButtonBox::ActionRole);
        connect(m_ok, &QPushButton::clicked, this, [this] { done(kUpdate); });
    }
    resize(470, 540);

    connect(m_wait, &QTimer::timeout, this, [this] { work(); });
    connect(m_list, &QTreeWidget::itemChanged, m_wait, qOverload<>(&QTimer::start));
    connect(m_tracks, &QCheckBox::toggled, this, &UpdateDialog::takeTracks);
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this] {
        const QTreeWidgetItem* line = current();
        const QString gone = m_mode == Mode::Update && line && of(line).kind == Kind::GonePart ? of(line).key : QString();
        if (gone != m_kept) {
            m_kept = gone;
            work();
        } else {
            look();
        }
    });
    connect(&document, &doc::DocumentBase::modelChanged, this, [this] {
        if (!m_document.previewing() && isVisible()) {
            reject(); // changed by a script or an assistant
        }
    });
    fill();
    work();
}

UpdateDialog::~UpdateDialog() {
    m_view.setRings({});
    m_document.cancelPreview();
}

QTreeWidgetItem* UpdateDialog::current() const {
    QTreeWidgetItem* line = m_list->currentItem();
    return line && line->parent() ? line : nullptr;
}

const LayoutDifference& UpdateDialog::of(const QTreeWidgetItem* line) const {
    return m_update.comparison().list[line->data(0, kNumber).toUInt()];
}

bool UpdateDialog::goTo(Kind kind) {
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem* line = m_list->topLevelItem(i)->child(0);
        if (of(line).kind == kind) {
            m_list->setCurrentItem(line);
            return true;
        }
    }
    return false;
}

void UpdateDialog::fill() {
    const QSignalBlocker quiet(m_list);
    const auto& all = m_update.comparison().list;
    QTreeWidgetItem* heading = nullptr;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const LayoutDifference& d = all[i];
        if (i == 0 || d.kind != all[i - 1].kind) {
            const auto count = std::ranges::count(all, d.kind, &LayoutDifference::kind);
            heading = new QTreeWidgetItem(m_list, {QStringLiteral("%1 (%2)").arg(headingOf(d.kind)).arg(count)});
            QFont bold = heading->font(0);
            bold.setBold(true);
            heading->setFont(0, bold);
            heading->setExpanded(true);
        }
        auto* line = new QTreeWidgetItem(heading, {d.text});
        line->setData(0, kNumber, static_cast<uint>(i));
        line->setToolTip(0, d.note.isEmpty() ? d.text : d.text + QLatin1Char('\n') + d.note);
        if (m_mode == Mode::Update && d.ready != Ready::No) {
            heading->setFlags(heading->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
            line->setFlags(line->flags() | Qt::ItemIsUserCheckable);
            line->setCheckState(0, d.ready == Ready::Yes && !d.locked ? Qt::Checked : Qt::Unchecked);
            line->setDisabled(d.ready == Ready::WithTracks);
        }
    }
    const bool matters = std::ranges::any_of(all, [](const LayoutDifference& d) {
        return d.kind == Kind::GonePart || d.kind == Kind::Footprint || d.ready == Ready::WithTracks || (d.kind == Kind::Pins && d.to.isNull());
    });
    m_tracks->setEnabled(matters);
}

void UpdateDialog::takeTracks(bool on) {
    m_tracks->setChecked(on);
    {
        const QSignalBlocker quiet(m_list);
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            for (int k = 0; k < m_list->topLevelItem(i)->childCount(); ++k) {
                QTreeWidgetItem* line = m_list->topLevelItem(i)->child(k);
                if (of(line).ready == Ready::WithTracks && m_mode == Mode::Update) {
                    line->setDisabled(!on);
                    line->setCheckState(0, on ? Qt::Checked : Qt::Unchecked);
                }
            }
        }
    }
    work();
}

void UpdateDialog::work(bool last) {
    const auto count = static_cast<int>(m_update.comparison().list.size());
    if (m_mode == Mode::Compare) {
        m_status->setText(count == 1 ? tr("1 difference") : tr("%1 differences").arg(count));
        look();
        return;
    }
    board::LayoutUpdate::Wish wish{.only = QSet<QString>(), .takeTracks = m_tracks->isChecked()};
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        for (int k = 0; k < m_list->topLevelItem(i)->childCount(); ++k) {
            if (const QTreeWidgetItem* line = m_list->topLevelItem(i)->child(k); line->checkState(0) == Qt::Checked && !line->isDisabled()) {
                wish.only->insert(of(line).key);
            }
        }
    }
    const auto chosen = static_cast<int>(wish.only->size());
    if (!last) {
        wish.only->remove(m_kept);
    }
    m_result = m_update.apply(wish);
    m_document.preview([this](board::Design& design) { design.layout = m_result.design.layout; });
    QStringList says{tr("%1 of %2 are ticked").arg(chosen).arg(count)};
    if (m_result.taken > 0) {
        says << (m_result.taken == 1 ? tr("1 piece of track goes") : tr("%1 pieces of track go").arg(m_result.taken));
    }
    if (const auto left = m_result.unclear.size() + m_result.notReached.size(); left > 0) {
        says << (left == 1 ? tr("1 piece of copper will have to be looked at") : tr("%1 pieces of copper will have to be looked at").arg(left));
    }
    m_status->setText(says.join(QStringLiteral("   ·   ")));
    m_ok->setEnabled(chosen > 0);
    if (!last) {
        look();
    }
}

void UpdateDialog::look() {
    const QTreeWidgetItem* line = current();
    m_note->setText(line ? of(line).note : tr("Choose a line to see on the board what it is about."));
    std::vector<planar::Point> rings;
    if (!line) {
        m_view.setRings({});
        return;
    }
    const LayoutDifference& d = of(line);
    const board::Layout& layout = m_document.design().layout;
    const board::Parts parts(m_document.committed()); // pads are looked for where they were
    QList<QUuid> chosen;
    planar::Bounds box;
    const auto add = [&](const planar::Bounds& more) {
        if (!more.empty()) {
            box.add(more.low);
            box.add(more.high);
        }
    };
    const auto choose = [&](const QUuid& id) {
        if (layout.placements.contains(id) || layout.tracks.contains(id) || layout.vias.contains(id) || layout.areas.contains(id)) {
            chosen << id;
        }
        if (const board::Placement* p = layout.placements.find(id)) {
            add(parts.room(*p));
        } else if (const board::Track* t = layout.tracks.find(id)) {
            add(copperOf(*t).bounds());
        } else if (const board::Via* v = layout.vias.find(id)) {
            add(copperOf(*v).bounds());
        }
    };
    if (d.kind == Kind::NewPart) {
        if (const board::Component* c = parts.component(d.component)) {
            choose(board::placementId({d.path, c}));
        }
    }
    for (const Piece& piece : d.things) {
        if (piece.kind != Piece::Kind::Pad) {
            choose(piece.id);
            continue;
        }
        if (const board::Placement* p = m_document.committed().layout.placements.find(piece.id)) {
            const auto pads = parts.pads(*p);
            if (const auto pad = std::ranges::find(pads, piece.index, &board::PlacedPad::index); pad != pads.end()) {
                rings.push_back(pad->pad.at);
                box.add(pad->pad.at);
            }
        }
    }
    if (d.kind == Kind::Pins || d.kind == Kind::NetName) {
        m_view.light(d.to.isNull() ? d.from : d.to);
    } else {
        m_view.setSelection(chosen);
    }
    m_view.setRings(std::move(rings));
    m_view.showAll(box);
}

void UpdateDialog::done(int result) {
    m_wait->stop();
    m_view.setRings({});
    if (result == Accepted && m_mode == Mode::Update) {
        work(true);
        m_document.endPreview(tr("Update from Schematic"));
    } else {
        m_document.cancelPreview();
    }
    QDialog::done(result);
}

} // namespace bl::ui
