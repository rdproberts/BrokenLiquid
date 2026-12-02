#include "ui/ResourcePane.h"

#include "ui/CommandRegistry.h"
#include "ui/Icons.h"

#include <QColorDialog>
#include <QFileSystemModel>
#include <QGridLayout>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QHeaderView>
#include <QLabel>
#include <QStandardPaths>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

namespace bl::ui {

ResourcePane::ResourcePane(CommandRegistry& registry, QWidget* parent) : QTabWidget(parent) {
    setObjectName(QStringLiteral("ResourcePane"));
    setTabPosition(QTabWidget::East);
    setDocumentMode(true);
    setIconSize(QSize(20, 20));

    auto addPage = [this](QWidget* page, const QString& iconName, const QString& title) {
        const int i = addTab(page, icon(iconName, title), QString());
        setTabToolTip(i, title);
    };
    addPage(makeHomePage(registry), QStringLiteral("pane-home"), tr("Home"));
    addPage(makeFileExplorer(), QStringLiteral("pane-files"), tr("File Explorer"));
    addPage(makePlaceholder(tr("View Palette"),
                            tr("Drag standard views onto a drawing sheet.\n\nComing in Phase 5 (Drawings).")),
            QStringLiteral("pane-views"), tr("View Palette"));
    addPage(makeAppearances(), QStringLiteral("pane-appearance"), tr("Appearances"));
    addPage(makePlaceholder(tr("Properties"),
                            tr("Part number, description and other custom properties.\n\nComing in Phase 3.")),
            QStringLiteral("pane-properties"), tr("Properties"));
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
    auto* hint = new QLabel(tr("Tip: drop a part (.blpart) or STEP file anywhere on the window to open it.\n\n"
                               "Middle-drag rotates, Ctrl+middle-drag pans, the wheel zooms, F fits."),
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
    model->setNameFilters({QStringLiteral("*.step"), QStringLiteral("*.stp"), QStringLiteral("*.blpart"),
                           QStringLiteral("*.blasm"), QStringLiteral("*.bldraw")});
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

QWidget* ResourcePane::makePlaceholder(const QString& title, const QString& text) {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    auto* t = new QLabel(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()), page);
    t->setObjectName(QStringLiteral("PaneTitle"));
    auto* body = new QLabel(text, page);
    body->setWordWrap(true);
    body->setObjectName(QStringLiteral("PaneHint"));
    layout->addWidget(t);
    layout->addWidget(body);
    layout->addStretch(1);
    return page;
}

} // namespace bl::ui
