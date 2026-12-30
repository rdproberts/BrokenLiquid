#include "ui/board/BoardTreePanel.h"

#include "board/Numbering.h"
#include "board/PageEdit.h"
#include "board/Pieces.h"
#include "doc/PartModel.h"
#include "ui/Icons.h"

#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace bl::ui {
namespace {

constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kIdRole = Qt::UserRole + 2;
constexpr int kUnitRole = Qt::UserRole + 3; // of a piece that is not placed yet
constexpr int kPageRole = Qt::UserRole + 4; // of a problem; null: it is on none
enum Kind { Other = 0, Pages, Components, Nets, PageItem, ComponentItem, NetItem, PieceItem, Shape, FormItem, Problems, ProblemItem };
constexpr int kMostPins = 40; // of a net shown below the tree: a ground has hundreds
constexpr int kMostProblems = 200;

// The group's own place in the list of what is open, where the others have their id.
QString keyOf(const QTreeWidgetItem* item) {
    return item->data(0, kKindRole).toString() + QLatin1Char(' ') + item->data(0, kIdRole).toUuid().toString();
}

QString rowsOf(const QList<std::pair<QString, QString>>& rows) {
    QString html = QStringLiteral("<table cellspacing='0' cellpadding='2'>");
    for (const auto& [name, value] : rows) {
        if (!value.isEmpty()) {
            html += QStringLiteral("<tr><td>%1&nbsp;&nbsp;</td><td><b>%2</b></td></tr>").arg(name.toHtmlEscaped(), value.toHtmlEscaped());
        }
    }
    return html + QStringLiteral("</table>");
}

} // namespace

BoardTreePanel::BoardTreePanel(QWidget* parent)
    : QWidget(parent), m_tree(new QTreeWidget(this)), m_properties(new QLabel(this)), m_empty(new QLabel(this)) {
    setObjectName(QStringLiteral("BoardTreePanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_tree->setHeaderHidden(true);
    m_tree->setAccessibleName(tr("Circuit board tree"));
    m_tree->setObjectName(QStringLiteral("BoardTree"));
    m_tree->setIconSize(QSize(18, 18));
    m_tree->setIndentation(16);
    m_tree->setUniformRowHeights(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_tree, 1);

    m_properties->setObjectName(QStringLiteral("PaneHint"));
    m_properties->setTextFormat(Qt::RichText);
    m_properties->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_properties->setWordWrap(true);
    m_properties->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_properties->setMargin(6);
    layout->addWidget(m_properties);

    m_empty->setObjectName(QStringLiteral("PaneHint"));
    m_empty->setMargin(8);
    m_empty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_empty->setText(tr("No circuit board is open."));
    layout->addWidget(m_empty, 1);

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        showSelected();
        const QTreeWidgetItem* item = m_tree->currentItem();
        const int kind = item && item->isSelected() ? item->data(0, kKindRole).toInt() : Other;
        if (kind == PageItem) {
            emit pagePicked(item->data(0, kIdRole).toUuid());
        } else if (kind == ComponentItem || kind == PieceItem) {
            emit componentPicked(item->data(0, kIdRole).toUuid());
        } else if (kind == NetItem) {
            emit netPicked(item->data(0, kIdRole).toUuid());
        } else if (kind == ProblemItem && !item->data(0, kPageRole).toUuid().isNull()) {
            emit problemPicked(item->data(0, kPageRole).toUuid(), item->data(0, kIdRole).toUuid());
        } else if (kind == FormItem || kind == ProblemItem) {
            emit formPicked(item->data(0, kIdRole).toUuid());
        }
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](const QTreeWidgetItem* item) {
        const QUuid id = item->data(0, kIdRole).toUuid();
        const int kind = item->data(0, kKindRole).toInt();
        if (const int unit = item->data(0, kUnitRole).toInt(); unit > 0) { // the item may go
            QMetaObject::invokeMethod(this, [this, id, unit] { emit pieceRequested(id, unit); }, Qt::QueuedConnection);
        } else if (kind == ComponentItem || kind == NetItem || kind == FormItem) {
            const auto edit = [this, id, kind] { kind == NetItem ? emit netEditRequested(id) : kind == FormItem ? emit formEditRequested(id) : emit componentEditRequested(id); };
            QMetaObject::invokeMethod(this, edit, Qt::QueuedConnection);
        }
    });
    connect(m_tree, &QWidget::customContextMenuRequested, this, &BoardTreePanel::showContextMenu);
    setDocument(nullptr);
}

void BoardTreePanel::setDocument(board::BoardDocument* document) {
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
        connect(m_document, &doc::DocumentBase::titleChanged, this, &BoardTreePanel::rebuild);
    }
    m_tree->setVisible(m_document != nullptr);
    m_empty->setVisible(m_document == nullptr);
    rebuild();
}

void BoardTreePanel::showProblems() {
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if ((*it)->data(0, kKindRole).toInt() == Problems) {
            (*it)->setExpanded(true);
            m_tree->setCurrentItem((*it)->child(0));
            m_tree->scrollToItem((*it)->child(0));
            return;
        }
    }
}

void BoardTreePanel::select(const QUuid& id) {
    const QSignalBlocker quiet(m_tree);
    if (id.isNull()) {
        m_tree->setCurrentItem(nullptr);
        showSelected();
        return;
    }
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if ((*it)->data(0, kIdRole).toUuid() == id) {
            m_tree->setCurrentItem(*it);
            showSelected();
            layout()->activate(); // what is told about it takes room from the tree
            m_tree->scrollToItem(*it);
            return;
        }
    }
}

QUuid BoardTreePanel::net() const {
    const QTreeWidgetItem* item = m_tree->currentItem();
    return item && item->isSelected() && item->data(0, kKindRole).toInt() == NetItem ? item->data(0, kIdRole).toUuid() : QUuid();
}

void BoardTreePanel::rebuild() {
    std::set<QString> open{QString::number(Pages) + QStringLiteral(" ") + QUuid().toString()};
    if (m_tree->topLevelItemCount() > 0) {
        open.clear();
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
            if ((*it)->isExpanded()) {
                open.insert(keyOf(*it));
            }
        }
    }
    const QString selected = m_tree->currentItem() ? keyOf(m_tree->currentItem()) : QString();
    const QSignalBlocker quiet(m_tree);
    m_tree->clear();
    if (m_document) {
        const board::Circuit& circuit = m_document->circuit();
        const auto node = [this](QTreeWidgetItem* parent, Kind kind, const QUuid& id, const QString& text, const char* picture) {
            auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
            item->setText(0, text);
            item->setIcon(0, icon(QString::fromLatin1(picture)));
            item->setData(0, kKindRole, kind);
            item->setData(0, kIdRole, id);
            return item;
        };
        QTreeWidgetItem* root = node(nullptr, Other, {}, m_document->title(), "tree-board");
        QTreeWidgetItem* pages = node(root, Pages, {}, tr("Pages (%1)").arg(circuit.pages.size()), "tree-sheet");
        for (const board::Page& page : circuit.pages) {
            const auto block = std::ranges::find(circuit.blocks, page.block, &board::Block::id);
            node(pages, PageItem, page.id, block == circuit.blocks.end() ? page.name : tr("%1 (block %2)").arg(page.name, block->name), "tree-sheet");
        }
        QTreeWidgetItem* parts = node(root, Components, {}, tr("Components (%1)").arg(circuit.components.size()), "tree-component");
        const QHash<QUuid, QString> wrong = board::referenceProblems(circuit);
        for (const board::Component& c : circuit.components) {
            auto* item = node(parts, ComponentItem, c.id, c.value.isEmpty() ? c.reference : tr("%1: %2").arg(c.reference, c.value), "tree-component");
            if (const auto it = wrong.constFind(c.id); it != wrong.cend()) {
                item->setForeground(0, QColor(214, 58, 42));
                item->setToolTip(0, *it);
            }
            const electrical::Symbol* symbol = m_document->design().symbols->find(c.symbol);
            if (!symbol || symbol->units.size() < 2) {
                continue;
            }
            int waiting = 0;
            for (const board::SymbolPiece& piece : board::piecesOf(m_document->design(), c.id)) {
                const QString name = board::nameOf(m_document->design(), c, piece.unit);
                const int page = piece.isPlaced() ? static_cast<int>(std::ranges::find(circuit.pages, piece.page, &board::Page::id) - circuit.pages.begin()) : -1;
                auto* own = node(item, PieceItem, c.id, page < 0 ? tr("%1: not placed yet").arg(name) : tr("%1: %2").arg(name, circuit.pages.at(page).name),
                                 "tree-component");
                if (page < 0) {
                    ++waiting;
                    own->setData(0, kUnitRole, piece.unit);
                    own->setForeground(0, QColor(194, 112, 26));
                    own->setToolTip(0, tr("Double-click to place it"));
                }
            }
            if (waiting > 0) {
                item->setText(0, tr("%1 (%2 not placed)").arg(item->text(0)).arg(waiting));
            }
        }
        QTreeWidgetItem* nets = node(root, Nets, {}, tr("Nets (%1)").arg(circuit.nets.size()), "tree-net");
        for (const board::NamedNet& net : board::netsByName(circuit)) {
            node(nets, NetItem, net.id, net.name, "tree-net")->setToolTip(0, tr("%n pin(s)", nullptr, net.pins));
        }
        const board::Design& design = m_document->design();
        if (design.form.sketches && !design.form.sketches->sketches.empty()) {
            QTreeWidgetItem* shape = node(root, Shape, {}, tr("Outline and Keep-outs"), "board-outline");
            for (const doc::SketchFeature& s : design.form.sketches->sketches) {
                node(shape, FormItem, s.id, s.name, s.id == design.form.outline ? "board-outline" : "board-keep-out");
            }
        }
        if (const QList<board::Finding> found = m_document->problems(); !found.isEmpty()) {
            QHash<QUuid, QUuid> where; // the page of each thing
            for (const board::Page& page : circuit.pages) {
                for (const QUuid& id : electrical::idsOn(page)) {
                    where.insert(id, page.id);
                }
            }
            QTreeWidgetItem* problems = node(root, Problems, {}, tr("Problems (%1)").arg(found.size()), "tree-problem");
            for (const board::Finding& f : found.first(std::min<qsizetype>(found.size(), kMostProblems))) {
                QTreeWidgetItem* item = node(problems, ProblemItem, f.item, f.text, "tree-problem");
                item->setToolTip(0, f.text);
                item->setData(0, kPageRole, where.value(f.item));
            }
            if (found.size() > kMostProblems) {
                node(problems, Other, {}, tr("and %1 more").arg(found.size() - kMostProblems), "tree-problem");
            }
        }
        root->setExpanded(true);
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
            const QString key = keyOf(*it);
            if ((*it)->childCount() > 0 && open.contains(key)) {
                (*it)->setExpanded(true);
            }
            if (key == selected) {
                m_tree->setCurrentItem(*it);
            }
        }
    }
    showSelected();
}

void BoardTreePanel::showSelected() {
    const QTreeWidgetItem* item = m_document ? m_tree->currentItem() : nullptr;
    QString text;
    if (item) {
        const board::Circuit& circuit = m_document->circuit();
        const QUuid id = item->data(0, kIdRole).toUuid();
        switch (item->data(0, kKindRole).toInt()) {
        case PageItem:
            if (const auto page = std::ranges::find(circuit.pages, id, &board::Page::id); page != circuit.pages.end()) {
                text = rowsOf({{tr("Page"), page->name}, {tr("Symbols"), QString::number(page->symbols.size())},
                               {tr("Wires"), QString::number(page->lines.size())}, {tr("Labels"), QString::number(page->labels.size())}});
            }
            break;
        case ComponentItem:
        case PieceItem:
            if (const board::Component* c = board::component(circuit, id)) {
                QList<std::pair<QString, QString>> rows{{tr("Reference"), c->reference}, {tr("Value"), c->value},
                                                       {tr("Part number"), c->partNumber}, {tr("Symbol"), c->symbol},
                                                       {tr("Footprint"), c->footprint},
                                                       {tr("Fitted"), c->doNotFit ? tr("No") : tr("Yes")}};
                for (const board::Field& f : c->fields) {
                    rows.append({f.name, f.value});
                }
                text = rowsOf(rows);
            }
            break;
        case NetItem:
            if (const auto net = std::ranges::find(circuit.nets, id, &board::Net::id); net != circuit.nets.end()) {
                QStringList pins;
                for (const board::PinRef& pin : net->pins.first(std::min<qsizetype>(net->pins.size(), kMostPins))) {
                    if (const board::Component* c = board::component(circuit, pin.component)) {
                        pins << tr("%1 pin %2").arg(board::referenceOf(circuit, *c, pin.path), pin.number);
                    }
                }
                if (net->pins.size() > kMostPins) {
                    pins << tr("and %1 more").arg(net->pins.size() - kMostPins);
                }
                text = rowsOf({{tr("Net"), net->name}, {tr("Pins"), pins.join(QStringLiteral(", "))}});
            }
            break;
        case ProblemItem: text = item->text(0).toHtmlEscaped(); break;
        default: break;
        }
    }
    m_properties->setText(text);
    m_properties->setVisible(!text.isEmpty());
}

void BoardTreePanel::showContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if (!item || !m_document) {
        return;
    }
    QMenu menu(this);
    const int kind = item->data(0, kKindRole).toInt();
    if (kind == Pages) {
        menu.addAction(icon(QStringLiteral("board-page-add")), tr("New Page"), this, &BoardTreePanel::pageAddRequested);
    } else if (kind == PageItem) {
        const QUuid id = item->data(0, kIdRole).toUuid();
        menu.addAction(tr("Rename…"), this, [this, id] {
            const auto& pages = m_document->circuit().pages;
            const auto page = std::ranges::find(pages, id, &board::Page::id);
            if (page == pages.end()) {
                return;
            }
            bool ok = false;
            const QString name = QInputDialog::getText(this, tr("Rename"), tr("Name"), QLineEdit::Normal, page->name, &ok).trimmed();
            if (ok && !name.isEmpty()) {
                emit renameRequested(id, name);
            }
        });
        menu.addAction(icon(QStringLiteral("sheet-properties")), tr("Page Properties…"), this, [this, id] { emit pageEditRequested(id); });
        const auto& all = m_document->circuit().pages;
        const auto place = std::ranges::find(all, id, &board::Page::id) - all.begin();
        menu.addAction(tr("Move Up"), this, [this, id] { emit pageMoveRequested(id, -1); })->setEnabled(place > 0);
        menu.addAction(tr("Move Down"), this, [this, id] { emit pageMoveRequested(id, 1); })->setEnabled(place + 1 < all.size());
        menu.addSeparator();
        menu.addAction(icon(QStringLiteral("delete")), tr("Delete"), this, [this, id] { emit deleteRequested(id); })
            ->setEnabled(m_document->circuit().pages.size() > 1);
    } else if (kind == ComponentItem || kind == PieceItem) {
        const QUuid id = item->data(0, kIdRole).toUuid();
        if (const int unit = item->data(0, kUnitRole).toInt(); unit > 0) {
            menu.addAction(icon(QStringLiteral("piece-next")), tr("Place This Piece"), this, [this, id, unit] { emit pieceRequested(id, unit); });
        }
        menu.addAction(icon(QStringLiteral("edit-component")), tr("Edit Component…"), this, [this, id] { emit componentEditRequested(id); });
    } else if (kind == NetItem) {
        const QUuid id = item->data(0, kIdRole).toUuid();
        menu.addAction(icon(QStringLiteral("rename-net")), tr("Rename…"), this, [this, id] { emit netEditRequested(id); });
    } else if (kind == FormItem) {
        const QUuid id = item->data(0, kIdRole).toUuid();
        menu.addAction(icon(QStringLiteral("edit-sketch")), tr("Edit Sketch"), this, [this, id] { emit formEditRequested(id); });
        menu.addSeparator();
        menu.addAction(icon(QStringLiteral("delete")), tr("Delete"), this, [this, id] { emit formDeleteRequested(id); });
    } else {
        return;
    }
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

} // namespace bl::ui
