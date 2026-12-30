#include "ui/board/LayoutPanel.h"

#include "ui/Icons.h"
#include "ui/PropertyPanel.h"
#include "ui/board/CopperGroup.h"
#include "ui/board/PropertyRows.h"
#include "ui/board/QuietBox.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace bl::ui {

using board::LayerLook;

namespace {

QIcon swatch(const QColor& colour) {
    QPixmap picture(32, 32);
    picture.fill(Qt::transparent);
    QPainter p(&picture);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(128, 128, 128), 2));
    p.setBrush(colour);
    p.drawRoundedRect(QRectF(3, 3, 26, 26), 5, 5);
    return QIcon(picture);
}

LayerLook* lookOf(board::Look& look, int layer) {
    const auto it = std::ranges::find(look.layers, layer, &LayerLook::layer);
    return it == look.layers.end() ? nullptr : &*it;
}

// Pitches people use, in the unit they work in.
QList<planar::Length> pitches(board::BoardUnit unit) {
    return unit == board::BoardUnit::Mil ? QList<planar::Length>{25'400, 127'000, 254'000, 635'000, 1'270'000, 2'540'000}
                                         : QList<planar::Length>{10'000, 50'000, 100'000, 250'000, 500'000, 1'000'000, 1'270'000, 2'540'000};
}

QScrollArea* scrolled(QWidget* content, QWidget* parent) {
    auto* area = new QScrollArea(parent);
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setFrameShape(QFrame::NoFrame);
    area->setWidget(content);
    return area;
}

} // namespace

LayoutPanel::LayoutPanel(LayoutView* view, QWidget* parent) : QWidget(parent), m_view(view) {
    setObjectName(QStringLiteral("LayoutPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    const auto column = [this] {
        auto* content = new QWidget(this);
        auto* rows = new QVBoxLayout(content);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(6);
        return std::pair(content, rows);
    };

    const auto [settings, settingRows] = column();
    auto* layers = new PanelGroup(tr("Layers"), false, settings);
    auto* presets = new QWidget(layers);
    auto* presetRow = new QHBoxLayout(presets);
    presetRow->setContentsMargins(0, 0, 0, 0);
    presetRow->setSpacing(4);
    for (const auto& [text, tip, preset] : {std::tuple(tr("All"), tr("Show all layers people work on"), board::LayoutPreset::All),
                                            {tr("Top"), tr("The board as it is seen from above"), board::LayoutPreset::Top},
                                            {tr("Bottom"), tr("The board turned over"), board::LayoutPreset::Bottom},
                                            {tr("Copper"), tr("Only the layers of copper"), board::LayoutPreset::Copper}}) {
        auto* button = new QToolButton(presets);
        button->setText(text);
        button->setToolTip(tip);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(button, &QToolButton::clicked, this, [this, preset = preset] { m_view->changeLook([preset](board::Look& look) { board::show(preset, look); }); });
        presetRow->addWidget(button);
    }
    layers->addRow({}, presets);
    auto* list = new QWidget(layers);
    m_layers = new QGridLayout(list);
    m_layers->setContentsMargins(0, 0, 0, 0);
    m_layers->setHorizontalSpacing(4);
    m_layers->setVerticalSpacing(1);
    m_layers->setColumnStretch(2, 1);
    layers->addRow({}, list);
    m_below = layers->addCheck(tr("Seen from below"), false);
    connect(m_below, &QCheckBox::clicked, this, [this](bool on) { m_view->changeLook([on](board::Look& look) { look.fromBelow = on; }); });
    settingRows->addWidget(layers);

    auto* filter = new PanelGroup(tr("Selecting Takes"), false, settings);
    m_tracks = filter->addCheck(tr("Tracks"), true);
    m_vias = filter->addCheck(tr("Vias"), true);
    m_parts = filter->addCheck(tr("Parts"), true);
    m_areas = filter->addCheck(tr("Areas and keep-outs"), true);
    m_texts = filter->addCheck(tr("Texts and lines"), true);
    m_board = filter->addCheck(tr("Outline and holes"), true);
    for (const QCheckBox* box : {m_tracks, m_vias, m_parts, m_areas, m_texts, m_board}) {
        connect(box, &QCheckBox::clicked, this, [this] {
            m_view->setFilter({m_tracks->isChecked(), m_vias->isChecked(), m_parts->isChecked(), m_areas->isChecked(), m_texts->isChecked(), m_board->isChecked()});
        });
    }
    settingRows->addWidget(filter);

    auto* grid = new PanelGroup(tr("Grid and Snapping"), false, settings);
    m_pitch = grid->addChoice(tr("Grid"), {});
    m_pitch->setEditable(true);
    m_pitch->setInsertPolicy(QComboBox::NoInsert);
    m_grid = grid->addCheck(tr("Snap to the grid"), true);
    m_pads = grid->addCheck(tr("Snap to pads"), true);
    m_ends = grid->addCheck(tr("Snap to ends"), true);
    m_centres = grid->addCheck(tr("Snap to centres"), true);
    const auto snap = [this] {
        board::SnapTo to = m_view->layout().snapping;
        const auto pitch = board::readLength(m_pitch->currentText(), m_view->layout().unit());
        if (pitch && *pitch >= 1'000 && *pitch <= 100 * planar::kPerMm) {
            to.pitch = *pitch;
        } else {
            emit m_view->said(tr("The grid has to be between 0.001 and 100 mm."));
        }
        to.grid = m_grid->isChecked(), to.pads = m_pads->isChecked(), to.ends = m_ends->isChecked(), to.centres = m_centres->isChecked();
        m_view->setSnapping(to);
    };
    for (const QCheckBox* box : {m_grid, m_pads, m_ends, m_centres}) {
        connect(box, &QCheckBox::clicked, this, snap);
    }
    connect(m_pitch, &QComboBox::activated, this, snap);
    connect(m_pitch->lineEdit(), &QLineEdit::editingFinished, this, [this, snap] {
        if (m_pitch->lineEdit()->isModified()) {
            m_pitch->lineEdit()->setModified(false);
            snap();
        }
    });
    settingRows->addWidget(grid);
    settingRows->addStretch(1);
    showLook(); // the rows of the layers are the widest there are
    QScrollArea* above = scrolled(settings, this);
    setMinimumWidth(settings->minimumSizeHint().width() + above->verticalScrollBar()->sizeHint().width() + 8);
    layout->addWidget(above, 3);

    const auto [properties, propertyRows] = column();
    m_propertyGroup = new PanelGroup(tr("Properties"), false, properties);
    m_title = m_propertyGroup->addText();
    m_properties = new PropertyRows(m_propertyGroup, [this] { return m_view->layout().unit(); });
    connect(m_properties, &PropertyRows::changed, m_view, &LayoutView::setProperty);
    connect(m_properties, &PropertyRows::said, m_view, &LayoutView::said);
    propertyRows->addWidget(m_propertyGroup);
    propertyRows->addStretch(1);
    layout->addWidget(new CopperGroup(m_view, this));
    layout->addWidget(scrolled(properties, this), 2);

    m_place = new QLabel(this);
    m_place->setObjectName(QStringLiteral("LayoutPlace"));
    m_place->setMargin(4);
    m_place->setText(QStringLiteral(" "));
    layout->addWidget(m_place);

    connect(view, &LayoutView::lookChanged, this, &LayoutPanel::showLook);
    connect(view, &LayoutView::pointedAt, m_place, [this](const QString& where) { m_place->setText(where.isEmpty() ? QStringLiteral(" ") : where); });
    // Later, because a box of the panel may be what asked for the change.
    connect(view, &LayoutView::contentsChanged, this, [this] {
        showLook();
        showProperties();
    }, Qt::QueuedConnection);
    connect(view, &SheetCanvas::selectionChanged, this, &LayoutPanel::showProperties, Qt::QueuedConnection);
    showProperties();
}

void LayoutPanel::makeLayers() {
    for (const LayerRow& row : m_rows) {
        for (QWidget* widget : std::initializer_list<QWidget*>{row.visible, row.colour, row.name, row.opacity}) {
            m_layers->removeWidget(widget);
            widget->deleteLater();
        }
    }
    m_rows.clear();
    QWidget* parent = m_layers->parentWidget();
    for (const LayerLook& look : m_view->layout().look().layers) {
        const int layer = look.layer, at = static_cast<int>(m_rows.size());
        const QString title = board::titleOf(layer);
        LayerRow row{layer, new QCheckBox(parent), new QToolButton(parent), new QPushButton(parent), new Quiet<QSpinBox>(parent)};
        const auto change = [this, layer](std::function<void(board::Look&, LayerLook&)> f) {
            m_view->changeLook([&](board::Look& all) {
                if (LayerLook* l = lookOf(all, layer)) {
                    f(all, *l);
                }
            });
        };
        row.visible->setToolTip(tr("Show %1").arg(title));
        row.visible->setAccessibleName(tr("Show %1").arg(title));
        connect(row.visible, &QCheckBox::clicked, this, [change](bool on) {
            change([on](board::Look& all, LayerLook& l) {
                l.visible = on;
                if (!on && all.active == l.layer) {
                    all.active.reset();
                }
            });
        });
        row.colour->setAutoRaise(true);
        row.colour->setToolTip(tr("Colour of %1").arg(title));
        row.colour->setAccessibleName(tr("Colour of %1").arg(title));
        connect(row.colour, &QToolButton::clicked, this, [this, change, layer, title] {
            board::Look look = m_view->layout().look();
            const QColor colour = QColorDialog::getColor(lookOf(look, layer)->colour, this, title);
            if (colour.isValid()) {
                change([colour](board::Look&, LayerLook& l) { l.colour = colour; });
            }
        });
        row.name->setObjectName(QStringLiteral("LayerName"));
        row.name->setText(title);
        row.name->setFlat(true);
        row.name->setCheckable(true);
        row.name->setToolTip(tr("Work on this layer: it comes to the front, and the others fade. Click again to end that. Page Up and "
                                "Page Down go through the copper."));
        connect(row.name, &QPushButton::clicked, this, [change](bool on) {
            change([on](board::Look& all, LayerLook& l) {
                all.active = on ? std::optional(l.layer) : std::nullopt;
                l.visible = l.visible || on;
            });
        });
        row.opacity->setRange(5, 100);
        row.opacity->setSingleStep(5);
        row.opacity->setSuffix(QStringLiteral(" %"));
        row.opacity->setKeyboardTracking(false);
        row.opacity->setToolTip(tr("How opaque it is"));
        row.opacity->setAccessibleName(tr("Opacity of %1").arg(title));
        row.opacity->setButtonSymbols(QAbstractSpinBox::NoButtons);
        row.opacity->setFixedWidth(52);
        connect(row.opacity, &QSpinBox::valueChanged, this, [change](int percent) { change([percent](board::Look&, LayerLook& l) { l.opacity = percent / 100.0; }); });
        m_layers->addWidget(row.visible, at, 0);
        m_layers->addWidget(row.colour, at, 1);
        m_layers->addWidget(row.name, at, 2);
        m_layers->addWidget(row.opacity, at, 3);
        m_rows.push_back(row);
    }
}

void LayoutPanel::showLook() {
    const LayoutPage& page = m_view->layout();
    const board::Look& look = page.look();
    if (!std::ranges::equal(m_rows, look.layers, {}, &LayerRow::layer, &LayerLook::layer)) {
        makeLayers();
    }
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
        const LayerLook& l = look.layers[static_cast<qsizetype>(i)];
        const LayerRow& row = m_rows[i];
        const QSignalBlocker quiet(row.opacity);
        row.visible->setChecked(l.visible);
        row.colour->setIcon(swatch(l.colour));
        row.name->setChecked(look.active == l.layer);
        row.opacity->setValue(qRound(l.opacity * 100.0));
    }
    m_below->setChecked(look.fromBelow);
    for (const auto& [box, on] : {std::pair(m_tracks, page.filter.tracks), {m_vias, page.filter.vias}, {m_parts, page.filter.parts}, {m_areas, page.filter.areas},
                                  {m_texts, page.filter.texts}, {m_board, page.filter.board}, {m_grid, page.snapping.grid}, {m_pads, page.snapping.pads}, {m_ends, page.snapping.ends},
                                  {m_centres, page.snapping.centres}}) {
        box->setChecked(on);
    }
    if (!m_pitch->lineEdit()->isModified()) {
        const QSignalBlocker quiet(m_pitch);
        m_pitch->clear();
        for (const planar::Length pitch : pitches(page.unit())) {
            m_pitch->addItem(board::shown(pitch, page.unit()));
        }
        m_pitch->setEditText(board::shown(page.snapping.pitch, page.unit()));
        m_pitch->lineEdit()->setModified(false);
    }
}

// --- Properties ---------------------------------------------------------------------------------------------

void LayoutPanel::showProperties() {
    if (!m_view->document()) {
        return;
    }
    const board::Design& design = m_view->document()->design();
    const QSet<QUuid> ids = m_view->selected();
    m_title->setText(ids.isEmpty() ? tr("Nothing is selected.") : board::titleOf(design, ids));
    m_properties->show(board::propertiesOf(design, ids));
}

} // namespace bl::ui
