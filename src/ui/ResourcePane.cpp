#include "ui/ResourcePane.h"

#include "doc/PartExchange.h"
#include "ui/CommandRegistry.h"
#include "ui/Icons.h"
#include "ui/KeyNames.h"
#include "ui/SheetView.h"

#include <QColorDialog>
#include <QFileSystemModel>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace bl::ui {

namespace {

// The standard views, dragged onto a sheet.
class ViewList : public QListWidget {
public:
    using QListWidget::QListWidget;

protected:
    QStringList mimeTypes() const override { return {QString::fromLatin1(SheetView::kViewMime)}; }
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override {
        auto* dragged = new QMimeData;
        if (!items.isEmpty()) {
            dragged->setData(QString::fromLatin1(SheetView::kViewMime), QByteArray::number(row(items.front())));
        }
        return dragged;
    }
};

} // namespace

ResourcePane::ResourcePane(CommandRegistry& registry, QWidget* parent) : QTabWidget(parent) {
    setObjectName(QStringLiteral("ResourcePane"));
    setTabPosition(QTabWidget::East);
    setDocumentMode(true);
    setIconSize(QSize(20, 20));

    auto addPage = [this](QWidget* page, const QString& iconName, const QString& title) {
        const int i = addTab(page, icon(iconName, title), QString());
        setTabToolTip(i, title);
        tabBar()->setAccessibleTabName(i, title); // the tabs show only a picture
    };
    addPage(makeHomePage(registry), QStringLiteral("pane-home"), tr("Home"));
    addPage(makeFileExplorer(), QStringLiteral("pane-files"), tr("File Explorer"));
    addPage(makeViewPalette(), QStringLiteral("pane-views"), tr("View Palette"));
    addPage(makeAppearances(), QStringLiteral("pane-appearance"), tr("Appearances"));
    addPage(makeProperties(), QStringLiteral("pane-properties"), tr("Properties"));
    showProperties(std::nullopt);
}

QWidget* ResourcePane::makeHomePage(CommandRegistry& registry) {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(6);

    auto* title = new QLabel(tr("<b>BrokenLiquid</b>"), page);
    title->setObjectName(QStringLiteral("PaneTitle"));
    layout->addWidget(title);

    for (const char* id : {"file.open", "file.new.part", "file.new.assembly", "file.new.drawing"}) {
        if (QAction* a = registry.action(QString::fromLatin1(id))) {
            auto* b = new QToolButton(page);
            b->setDefaultAction(a);
            b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            b->setIconSize(QSize(22, 22));
            b->setAutoRaise(true);
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            layout->addWidget(b);
        }
    }
    auto* hint = new QLabel(keyNames(tr("Tip: drop a part, STEP, IGES, BREP, STL, OBJ, 3MF or DXF file anywhere on the window "
                                        "to open it.\n\n"
                                        "Middle-drag rotates, Ctrl+middle-drag pans, the wheel zooms, F fits. S has the commands you "
                                        "need most, Space the view directions.")),
                            page);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("PaneHint"));
    layout->addSpacing(8);
    layout->addWidget(hint);
    layout->addStretch(1);
    return page;
}

QWidget* ResourcePane::makeFileExplorer() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(4, 6, 4, 4);

    auto* title = new QLabel(tr("<b>File Explorer</b>"), page);
    title->setObjectName(QStringLiteral("PaneTitle"));
    layout->addWidget(title);

    const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    auto* model = new QFileSystemModel(page);
    model->setRootPath(documents);
    model->setNameFilters(QStringList{QStringLiteral("*.blpart"), QStringLiteral("*.blasm"), QStringLiteral("*.bldraw")} +
                          doc::importPatterns().split(QLatin1Char(' ')));
    model->setNameFilterDisables(false);

    auto* view = new QTreeView(page);
    view->setModel(model);
    view->setRootIndex(model->index(documents));
    for (int c = 1; c < model->columnCount(); ++c) {
        view->hideColumn(c);
    }
    view->header()->hide();
    view->setAnimated(true);
    layout->addWidget(view, 1);

    connect(view, &QTreeView::activated, this, [this, model](const QModelIndex& index) {
        if (!model->isDir(index)) {
            emit openFileRequested(model->filePath(index));
        }
    });
    return page;
}

QWidget* ResourcePane::makeViewPalette() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    auto* title = new QLabel(tr("<b>View Palette</b>"), page);
    title->setObjectName(QStringLiteral("PaneTitle"));
    layout->addWidget(title);
    auto* hint = new QLabel(tr("Drag a view of the drawing's model onto the sheet, or click one and then its place."), page);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("PaneHint"));
    layout->addWidget(hint);

    auto* list = new ViewList(page);
    list->setDragEnabled(true);
    list->setDragDropMode(QAbstractItemView::DragOnly);
    list->setIconSize(QSize(24, 24));
    list->setSpacing(2);
    const std::pair<QString, const char*> views[] = { // in the order of drawing::Orientation
        {tr("Front"), "view-front"}, {tr("Back"), "view-back"},     {tr("Left"), "view-left"},      {tr("Right"), "view-right"},
        {tr("Top"), "view-top"},     {tr("Bottom"), "view-bottom"}, {tr("Isometric"), "view-iso"}};
    for (const auto& [name, iconName] : views) {
        list->addItem(new QListWidgetItem(icon(QString::fromLatin1(iconName), name), name));
    }
    connect(list, &QListWidget::itemClicked, this, [this, list](QListWidgetItem* item) { emit viewRequested(list->row(item)); });
    layout->addWidget(list, 1);
    return page;
}

QWidget* ResourcePane::makeAppearances() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    auto* title = new QLabel(tr("<b>Appearances</b>"), page);
    title->setObjectName(QStringLiteral("PaneTitle"));
    layout->addWidget(title);
    auto* hint = new QLabel(tr("Select faces or bodies, then click a colour. With nothing selected, the colour goes "
                               "on the whole part (every body without a colour of its own)."),
                            page);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("PaneHint"));
    layout->addWidget(hint);

    struct Swatch {
        const char* name;
        QRgb rgb;
    };
    static const Swatch swatches[] = {
        {QT_TR_NOOP("Light grey"), 0xB8C2CC}, {QT_TR_NOOP("Steel"), 0x8A9199},    {QT_TR_NOOP("Aluminium"), 0xD3D7DB},
        {QT_TR_NOOP("Dark grey"), 0x4A4F55},  {QT_TR_NOOP("Black"), 0x232323},    {QT_TR_NOOP("White"), 0xF4F4F2},
        {QT_TR_NOOP("Brass"), 0xC9A64B},      {QT_TR_NOOP("Copper"), 0xB87333},   {QT_TR_NOOP("Red"), 0xC0392B},
        {QT_TR_NOOP("Orange"), 0xE67E22},     {QT_TR_NOOP("Yellow"), 0xF1C40F},   {QT_TR_NOOP("Green"), 0x2E9E5B},
        {QT_TR_NOOP("Teal"), 0x168F80},       {QT_TR_NOOP("Blue"), 0x2E78C1},     {QT_TR_NOOP("Navy"), 0x1F3A60},
        {QT_TR_NOOP("Purple"), 0x7D3C98},
    };
    auto* grid = new QGridLayout;
    grid->setSpacing(6);
    int i = 0;
    for (const Swatch& s : swatches) {
        const QColor color = QColor::fromRgb(s.rgb);
        QPixmap chip(26, 26);
        chip.fill(Qt::transparent);
        {
            QPainter painter(&chip);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QColor(0, 0, 0, 70));
            painter.setBrush(color);
            painter.drawRoundedRect(QRectF(0.5, 0.5, 25, 25), 4, 4);
        }
        auto* b = new QToolButton(page);
        b->setIcon(QIcon(chip));
        b->setIconSize(chip.size());
        b->setAutoRaise(true);
        b->setToolTip(tr(s.name));
        b->setAccessibleName(tr(s.name));
        connect(b, &QToolButton::clicked, this, [this, color] { emit appearanceRequested(color); });
        grid->addWidget(b, i / 4, i % 4);
        ++i;
    }
    layout->addLayout(grid);

    auto* more = new QPushButton(tr("More Colours…"), page);
    connect(more, &QPushButton::clicked, this, [this] {
        const QColor color = QColorDialog::getColor(QColor(0xB8, 0xC2, 0xCC), this, tr("Appearance"));
        if (color.isValid()) {
            emit appearanceRequested(color);
        }
    });
    auto* remove = new QPushButton(tr("Remove Appearance"), page);
    remove->setToolTip(tr("Take the colour off the selected faces or bodies, or off the part"));
    connect(remove, &QPushButton::clicked, this, [this] { emit appearanceRequested(std::nullopt); });
    layout->addWidget(more);
    layout->addWidget(remove);
    layout->addStretch(1);
    return page;
}

QWidget* ResourcePane::makeProperties() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    auto* title = new QLabel(tr("<b>Properties</b>"), page);
    title->setObjectName(QStringLiteral("PaneTitle"));
    layout->addWidget(title);
    m_propertiesHint = new QLabel(page);
    m_propertiesHint->setWordWrap(true);
    m_propertiesHint->setObjectName(QStringLiteral("PaneHint"));
    layout->addWidget(m_propertiesHint);

    m_properties = new QTableWidget(0, 2, page);
    m_properties->setHorizontalHeaderLabels({tr("Property"), tr("Value")});
    m_properties->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_properties->horizontalHeader()->setStretchLastSection(true);
    m_properties->verticalHeader()->hide();
    m_properties->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_properties->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                                  QAbstractItemView::AnyKeyPressed);
    connect(m_properties, &QTableWidget::itemChanged, this, [this] {
        if (!m_fillingProperties) {
            emitProperties();
        }
    });
    layout->addWidget(m_properties, 1);

    auto* buttons = new QHBoxLayout;
    m_addProperty = new QPushButton(tr("Add"), page);
    m_removeProperty = new QPushButton(tr("Remove"), page);
    connect(m_addProperty, &QPushButton::clicked, this, [this] {
        // The usual ones first, then numbered ones.
        QStringList names;
        for (int r = 0; r < m_properties->rowCount(); ++r) {
            if (const QTableWidgetItem* item = m_properties->item(r, 0)) {
                names << item->text();
            }
        }
        QString name;
        for (const QString& usual : {tr("Part Number"), tr("Description"), tr("Revision"), tr("Author")}) {
            if (!names.contains(usual)) {
                name = usual;
                break;
            }
        }
        for (int n = 1; name.isEmpty(); ++n) {
            if (!names.contains(tr("Property%1").arg(n))) {
                name = tr("Property%1").arg(n);
            }
        }
        const int row = m_properties->rowCount();
        {
            const QSignalBlocker block(m_properties);
            m_properties->insertRow(row);
            m_properties->setItem(row, 0, new QTableWidgetItem(name));
            m_properties->setItem(row, 1, new QTableWidgetItem());
        }
        emitProperties();
        m_properties->setCurrentCell(row, 1);
        m_properties->editItem(m_properties->item(row, 1));
    });
    connect(m_removeProperty, &QPushButton::clicked, this, [this] {
        QList<int> rows;
        for (const QModelIndex& index : m_properties->selectionModel()->selectedRows()) {
            rows << index.row();
        }
        if (rows.isEmpty() && m_properties->currentRow() >= 0) {
            rows << m_properties->currentRow();
        }
        std::sort(rows.begin(), rows.end(), std::greater<>());
        {
            const QSignalBlocker block(m_properties);
            for (const int r : rows) {
                m_properties->removeRow(r);
            }
        }
        emitProperties();
    });
    buttons->addWidget(m_addProperty);
    buttons->addWidget(m_removeProperty);
    buttons->addStretch(1);
    layout->addLayout(buttons);
    return page;
}

void ResourcePane::showProperties(const std::optional<QList<QPair<QString, QString>>>& properties) {
    if (!m_properties) {
        return;
    }
    m_fillingProperties = true;
    const QSignalBlocker block(m_properties);
    const bool part = properties.has_value();
    m_propertiesHint->setText(part ? tr("Part number, description and other properties of the part, for title blocks "
                                        "and bills of materials. Double-click a cell to change it.")
                                   : tr("Open a part to see and change its properties."));
    const QList<QPair<QString, QString>> rows = properties.value_or(QList<QPair<QString, QString>>{});
    // Keep the table (and an edit in progress) when nothing changed.
    bool same = m_properties->rowCount() == rows.size();
    for (int r = 0; same && r < rows.size(); ++r) {
        const QTableWidgetItem* name = m_properties->item(r, 0);
        const QTableWidgetItem* value = m_properties->item(r, 1);
        same = name && value && name->text() == rows[r].first && value->text() == rows[r].second;
    }
    if (!same) {
        m_properties->setRowCount(0);
        for (const auto& [name, value] : rows) {
            const int r = m_properties->rowCount();
            m_properties->insertRow(r);
            m_properties->setItem(r, 0, new QTableWidgetItem(name));
            m_properties->setItem(r, 1, new QTableWidgetItem(value));
        }
    }
    m_properties->setEnabled(part);
    m_addProperty->setEnabled(part);
    m_removeProperty->setEnabled(part);
    m_fillingProperties = false;
}

void ResourcePane::emitProperties() {
    QList<QPair<QString, QString>> rows;
    for (int r = 0; r < m_properties->rowCount(); ++r) {
        const QTableWidgetItem* name = m_properties->item(r, 0);
        const QTableWidgetItem* value = m_properties->item(r, 1);
        if (name && !name->text().trimmed().isEmpty()) {
            rows.append({name->text().trimmed(), value ? value->text() : QString()});
        }
    }
    emit propertiesEdited(rows);
}

} // namespace bl::ui
