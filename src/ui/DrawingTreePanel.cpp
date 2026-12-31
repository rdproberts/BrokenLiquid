#include "ui/DrawingTreePanel.h"

#include "drawing/Annotations.h"
#include "ui/Icons.h"

#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <map>
#include <set>

namespace bl::ui {
QString annotationName(const drawing::Annotation& n) {
    using drawing::AnnotationType;
    switch (n.type) {
    case AnnotationType::Dimension: return QObject::tr("Dimension");
    case AnnotationType::CentreMark: return QObject::tr("Centre mark");
    case AnnotationType::Centreline: return QObject::tr("Centreline");
    case AnnotationType::Note: return QObject::tr("Note");
    case AnnotationType::HoleCallout: return QObject::tr("Hole callout");
    case AnnotationType::Balloon: return QObject::tr("Balloon");
    case AnnotationType::Sketch: return QObject::tr("Sketch");
    case AnnotationType::Table: return n.holes ? QObject::tr("Hole Table") : n.bom ? QObject::tr("Bill of Materials") : QObject::tr("Table");
    }
    return {};
}

namespace {

constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kIdRole = Qt::UserRole + 2;

enum Kind { Other = 0, SheetItem, ViewItem, AnnotationItem };

QUuid idOf(const QTreeWidgetItem* item) { return QUuid::fromString(item->data(0, kIdRole).toString()); }
int kindOf(const QTreeWidgetItem* item) { return item->data(0, kKindRole).toInt(); }

QColor errorColor() { return QColor(0xd0, 0x30, 0x30); }
QColor warningColor() { return QColor(0xb0, 0x74, 0x08); }

QString viewIcon(const drawing::View& v) {
    switch (v.kind) {
    case drawing::ViewKind::Harness: return QStringLiteral("pipe");
    case drawing::ViewKind::Model: return QStringLiteral("tree-view");
    case drawing::ViewKind::Projected: return QStringLiteral("projected-view");
    case drawing::ViewKind::Section: return QStringLiteral("drawing-section");
    case drawing::ViewKind::Detail: return QStringLiteral("detail-view");
    }
    return {};
}

} // namespace

DrawingTreePanel::DrawingTreePanel(QWidget* parent)
    : QWidget(parent), m_tree(new QTreeWidget(this)), m_empty(new QLabel(this)) {
    setObjectName(QStringLiteral("DrawingTreePanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_tree->setHeaderHidden(true);
    m_tree->setAccessibleName(tr("Drawing tree"));
    m_tree->setIconSize(QSize(18, 18));
    m_tree->setIndentation(16);
    m_tree->setUniformRowHeights(true);
    m_tree->setAnimated(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setObjectName(QStringLiteral("DrawingTree"));
    layout->addWidget(m_tree, 1);

    m_empty->setObjectName(QStringLiteral("PaneHint"));
    m_empty->setWordWrap(true);
    m_empty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_empty->setMargin(8);
    m_empty->setText(tr("No drawing is open."));
    layout->addWidget(m_empty, 1);
    m_tree->hide();

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (m_syncing || !m_document) {
            return;
        }
        // Picking something on another sheet goes to that sheet first.
        const QList<QUuid> ids = selectedIds();
        for (const QUuid& id : ids) {
            const drawing::Sheet* sheet = m_document->model().sheetOf(id);
            if (sheet && sheet->id != m_document->sheet().id) {
                m_document->setSheetIndex(static_cast<int>(sheet - m_document->model().sheets.data()));
                break;
            }
        }
        emit itemSelectionChanged(ids);
    });
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        if (!m_document) {
            return;
        }
        if (kindOf(item) == SheetItem) {
            const auto& sheets = m_document->model().sheets;
            for (size_t i = 0; i < sheets.size(); ++i) {
                if (sheets[i].id == idOf(item)) {
                    m_document->setSheetIndex(static_cast<int>(i));
                }
            }
        } else if (kindOf(item) != Other) {
            emit editRequested(idOf(item));
        }
    });
    connect(m_tree, &QWidget::customContextMenuRequested, this, &DrawingTreePanel::showContextMenu);
}

void DrawingTreePanel::setDocument(drawing::DrawingDocument* document) {
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    if (m_document) {
        connect(m_document, &doc::DocumentBase::modelChanged, this, [this] {
            if (!m_document->previewing()) {
                rebuild();
            }
        });
        connect(m_document, &doc::DocumentBase::historyChanged, this, &DrawingTreePanel::rebuild);
        connect(m_document, &doc::DocumentBase::titleChanged, this, &DrawingTreePanel::rebuild);
        connect(m_document, &drawing::DrawingDocument::sheetChanged, this, &DrawingTreePanel::rebuild);
    }
    m_tree->setVisible(m_document != nullptr);
    m_empty->setVisible(m_document == nullptr);
    rebuild();
}

QTreeWidgetItem* DrawingTreePanel::addNode(QTreeWidgetItem* parent, int kind, const QUuid& id, const QString& text,
                                           const QString& iconName) {
    auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    item->setText(0, text);
    item->setIcon(0, icon(iconName));
    item->setData(0, kKindRole, kind);
    item->setData(0, kIdRole, id.toString(QUuid::WithoutBraces));
    return item;
}

void DrawingTreePanel::rebuild() {
    std::set<QUuid> selected, closed;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if ((*it)->isSelected()) {
            selected.insert(idOf(*it));
        }
        if (!(*it)->isExpanded() && (*it)->childCount() > 0) {
            closed.insert(idOf(*it));
        }
    }
    m_syncing = true;
    m_tree->clear();
    if (!m_document) {
        m_syncing = false;
        return;
    }
    const drawing::DrawingModel& model = m_document->model();
    QTreeWidgetItem* root = addNode(nullptr, Other, {}, m_document->title(), QStringLiteral("tree-drawing"));
    root->setExpanded(true);
    for (const drawing::Sheet& sheet : model.sheets) {
        QTreeWidgetItem* page = addNode(root, SheetItem, sheet.id, sheet.name, QStringLiteral("tree-sheet"));
        page->setToolTip(0, tr("%1, scale %2").arg(QString::fromLatin1(drawing::sizeOf(sheet.paper).name),
                                                   drawing::scaleText(sheet.scale)));
        if (sheet.id == m_document->sheet().id && model.sheets.size() > 1) {
            QFont font = page->font(0);
            font.setBold(true);
            page->setFont(0, font);
        }
        std::map<QUuid, QTreeWidgetItem*> nodes;
        for (const drawing::View& v : sheet.views) { // parents come first
            const auto parent = nodes.find(v.parent);
            QTreeWidgetItem* item =
                addNode(parent == nodes.end() ? page : parent->second, ViewItem, v.id, v.name, viewIcon(v));
            nodes.emplace(v.id, item);
            item->setExpanded(!closed.contains(v.id));
            QStringList tip;
            if (!v.file.isEmpty()) {
                tip << v.file;
            }
            if (!v.message.isEmpty()) {
                tip << v.message;
            }
            item->setToolTip(0, tip.join(QLatin1Char('\n')));
            if (v.state == drawing::ViewState::Missing || v.state == drawing::ViewState::Failed) {
                item->setForeground(0, errorColor());
            } else if (v.state == drawing::ViewState::Warning) {
                item->setForeground(0, warningColor());
            }
        }
        for (const drawing::Annotation& n : sheet.annotations) {
            const bool bad = n.state != drawing::AnnotationState::Ok;
            if (!bad && n.type != drawing::AnnotationType::Table) {
                continue;
            }
            const auto view = nodes.find(n.view);
            QString text = annotationName(n);
            if (n.state == drawing::AnnotationState::Dangling) {
                text += tr(" (dangling)");
            }
            QTreeWidgetItem* item = addNode(view == nodes.end() || n.type == drawing::AnnotationType::Table ? page : view->second,
                                            AnnotationItem, n.id, text,
                                            bad ? QStringLiteral("issues") : QStringLiteral("table"));
            item->setToolTip(0, n.message);
            if (bad) {
                item->setForeground(0, n.state == drawing::AnnotationState::Dangling ? errorColor() : warningColor());
            }
        }
        page->setExpanded(!closed.contains(sheet.id));
    }
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if (kindOf(*it) != Other && selected.contains(idOf(*it))) {
            (*it)->setSelected(true);
        }
    }
    m_syncing = false;
}

QList<QUuid> DrawingTreePanel::selectedIds() const {
    QList<QUuid> ids;
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) {
        if (kindOf(item) == ViewItem || kindOf(item) == AnnotationItem) {
            ids << idOf(item);
        }
    }
    return ids;
}

void DrawingTreePanel::setSelectedItems(const QList<QUuid>& ids) {
    m_syncing = true;
    m_tree->clearSelection();
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if ((kindOf(*it) == ViewItem || kindOf(*it) == AnnotationItem) && ids.contains(idOf(*it))) {
            (*it)->setSelected(true);
            m_tree->scrollToItem(*it);
        }
    }
    m_syncing = false;
}

void DrawingTreePanel::showContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if (!m_document || !item) {
        return;
    }
    const drawing::DrawingModel& model = m_document->model();
    QMenu menu(this);
    const QPoint where = m_tree->viewport()->mapToGlobal(pos);
    const QUuid id = idOf(item);

    if (kindOf(item) == SheetItem) {
        int index = -1;
        for (size_t i = 0; i < model.sheets.size(); ++i) {
            index = model.sheets[i].id == id ? static_cast<int>(i) : index;
        }
        if (index < 0) {
            return;
        }
        QAction* show = menu.addAction(tr("Show Sheet"));
        show->setEnabled(index != m_document->sheetIndex());
        QAction* properties = menu.addAction(icon(QStringLiteral("sheet-properties")), tr("Sheet Properties…"));
        QAction* rename = menu.addAction(tr("Rename…"));
        menu.addSeparator();
        QAction* add = menu.addAction(icon(QStringLiteral("add-sheet")), tr("Add Sheet"));
        QAction* remove = menu.addAction(icon(QStringLiteral("delete")), tr("Delete Sheet"));
        remove->setEnabled(model.sheets.size() > 1);
        const QString old = model.sheets[static_cast<size_t>(index)].name;
        const QAction* chosen = menu.exec(where);
        if (!chosen) {
            return;
        }
        if (chosen == show) {
            m_document->setSheetIndex(index);
        } else if (chosen == properties) {
            emit sheetPropertiesRequested(index);
        } else if (chosen == rename) {
            bool ok = false;
            const QString name = QInputDialog::getText(this, tr("Rename Sheet"), tr("Name:"), QLineEdit::Normal, old, &ok);
            if (ok && !name.trimmed().isEmpty()) {
                emit renameRequested(id, name.trimmed());
            }
        } else if (chosen == add) {
            emit sheetAddRequested();
        } else if (chosen == remove) {
            emit sheetDeleteRequested(index);
        }
        return;
    }
    if (kindOf(item) != ViewItem && kindOf(item) != AnnotationItem) {
        return;
    }
    if (!item->isSelected()) {
        m_tree->clearSelection();
        item->setSelected(true);
    }
    const QList<QUuid> ids = selectedIds();
    const drawing::Sheet* sheet = model.sheetOf(id);
    const drawing::View* view = sheet ? sheet->view(id) : nullptr;
    QAction* edit = menu.addAction(view ? tr("View Properties") : tr("Edit"));
    edit->setEnabled(ids.size() == 1);
    QAction* open = nullptr;
    QAction* rename = nullptr;
    if (view) {
        open = menu.addAction(icon(QStringLiteral("open")), tr("Open Model"));
        open->setEnabled(view->state != drawing::ViewState::Missing);
        rename = menu.addAction(tr("Rename…"));
        rename->setEnabled(ids.size() == 1);
    }
    menu.addSeparator();
    QAction* remove = menu.addAction(icon(QStringLiteral("delete")), tr("Delete"));
    const QString old = view ? view->name : QString();
    const QAction* chosen = menu.exec(where);
    if (!chosen) {
        return;
    }
    if (chosen == edit) {
        emit editRequested(id);
    } else if (chosen == open) {
        emit openModelRequested(id);
    } else if (chosen == rename) {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Rename View"), tr("Name:"), QLineEdit::Normal, old, &ok);
        if (ok && !name.trimmed().isEmpty()) {
            emit renameRequested(id, name.trimmed());
        }
    } else if (chosen == remove) {
        emit deleteRequested(ids);
    }
}

} // namespace bl::ui
