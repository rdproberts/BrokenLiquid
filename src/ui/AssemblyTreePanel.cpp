#include "ui/AssemblyTreePanel.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Context.h"
#include "assembly/SubAssembly.h"
#include "board/AssemblyForm.h"
#include "board/BoardImport.h"
#include "ui/Icons.h"
#include "ui/electrical/DatumPicks.h"
#include "ui/board/ComponentFiles.h"

#include <QAction>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMessageBox>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <set>

namespace bl::ui {
namespace {

constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kIdRole = Qt::UserRole + 2;

enum Kind { Other = 0, ComponentItem, MateItem, DatumItem, PlaneItem, OriginItem, PatternItem, ExplodedItem };

QUuid idOf(const QTreeWidgetItem* item) { return QUuid::fromString(item->data(0, kIdRole).toString()); }
int kindOf(const QTreeWidgetItem* item) { return item->data(0, kKindRole).toInt(); }

QColor errorColor() { return QColor(0xd0, 0x30, 0x30); }
QColor warningColor() { return QColor(0xb0, 0x74, 0x08); }
QColor quietColor() { return QColor(0x88, 0x88, 0x88); }

// "(f)" fixed, "(-)" still free to move, nothing when the mates hold it fully.
QString componentText(const assembly::Component& c) {
    QString prefix;
    if (c.fixed) {
        prefix = QStringLiteral("(f) ");
    } else if (c.part && !c.suppressed && c.freedom > 0) {
        prefix = QStringLiteral("(-) ");
    }
    QString text = prefix + c.name;
    if (c.part && c.part->boardCount) {
        for (const auto& f : c.part->features) {
            if (f.board && !board::sourceStatus(*f.board).isEmpty()) {
                text += QObject::tr(" (check source)");
                break;
            }
        }
    }
    if (c.state == assembly::ComponentState::Missing) {
        text += QObject::tr(" (missing)");
    } else if (c.state == assembly::ComponentState::Failed) {
        text += QObject::tr(" (cannot open)");
    } else if (!c.suppressed && !c.message.isEmpty()) {
        text += QObject::tr(" (error in it)");
    }
    return text;
}

QString componentTip(const assembly::Component& c, const QUuid& assembly) {
    QStringList lines{c.file};
    if (c.part && c.part->boardCount) {
        for (const auto& f : c.part->features) {
            if (!f.board) continue;
            if (f.board->link) lines << QString::fromStdString(f.board->link->path);
            const auto status = board::sourceStatus(*f.board);
            if (!status.isEmpty()) lines << status;
            lines << board::messages(*f.board);
        }
    }
    if (!c.message.isEmpty()) {
        lines << c.message;
    }
    if (c.part) {
        if (const auto other = board::linkedElsewhere(*c.part, assembly); !other.isEmpty()) {
            lines << other;
        }
    }
    if (c.state != assembly::ComponentState::Ok) {
        return lines.join(QLatin1Char('\n'));
    }
    if (c.fixed) {
        lines << QObject::tr("Fixed: never moved by mates or dragging.");
    } else if (c.part && !c.suppressed) {
        lines << (c.freedom > 0 ? QObject::tr("%n degree(s) of freedom left.", nullptr, c.freedom)
                                : QObject::tr("Fully defined by its mates."));
    }
    if (c.flexible) {
        lines << QObject::tr("Flexible: its parts move here as its own mates let them.");
    }
    return lines.join(QLatin1Char('\n'));
}

QString partnerNames(const assembly::AssemblyModel& model, const assembly::Mate& m) {
    QStringList names;
    for (const assembly::MateRef& ref : m.refs) {
        if (ref.component.isNull()) {
            names << QObject::tr("Assembly");
        } else if (const assembly::Component* c = model.component(ref.component)) {
            names << c->name;
        } else {
            names << QObject::tr("(deleted)");
        }
    }
    return names.join(QStringLiteral(", "));
}

} // namespace

namespace {

QString componentIcon(const assembly::Component& c) {
    return modelIcon(c.file);
}

} // namespace

AssemblyTreePanel::AssemblyTreePanel(QWidget* parent)
    : QWidget(parent), m_tree(new QTreeWidget(this)), m_empty(new QLabel(this)) {
    setObjectName(QStringLiteral("AssemblyTreePanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_tree->setHeaderHidden(true);
    m_tree->setAccessibleName(tr("Assembly tree"));
    m_tree->setIconSize(QSize(18, 18));
    m_tree->setIndentation(16);
    m_tree->setUniformRowHeights(true);
    m_tree->setAnimated(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setObjectName(QStringLiteral("AssemblyTree"));
    layout->addWidget(m_tree, 1);

    m_empty->setObjectName(QStringLiteral("PaneHint"));
    m_empty->setWordWrap(true);
    m_empty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_empty->setMargin(8);
    m_empty->setText(tr("No assembly is open."));
    layout->addWidget(m_empty, 1);
    m_tree->hide();

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (m_syncing) {
            return;
        }
        emit componentSelectionChanged(selectedComponents());
        emit mateSelectionChanged(selectedMates());
        if (const auto ref = selectedReference()) {
            emit referenceSelected(*ref);
        }
    });
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        if (kindOf(item) == MateItem) {
            emit mateEditRequested(idOf(item));
        } else if (kindOf(item) == PatternItem) {
            emit patternEditRequested(idOf(item));
        } else if (kindOf(item) == ExplodedItem && m_document) {
            emit explodeRequested(idOf(item), m_document->model().exploded != idOf(item)); // exploded, or collapsed again
        } else if (kindOf(item) == ComponentItem) {
            emit openPartRequested(idOf(item));
        }
    });
    connect(m_tree, &QWidget::customContextMenuRequested, this, &AssemblyTreePanel::showContextMenu);
}

void AssemblyTreePanel::setDocument(assembly::AssemblyDocument* document) {
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    if (m_document) {
        // Not at every step of a drag: what the tree shows changes when it ends.
        connect(m_document, &doc::DocumentBase::modelChanged, this, [this] {
            if (!m_document->dragging()) {
                rebuild();
            }
        });
        connect(m_document, &doc::DocumentBase::historyChanged, this, &AssemblyTreePanel::rebuild);
        connect(m_document, &doc::DocumentBase::titleChanged, this, &AssemblyTreePanel::rebuild);
    }
    m_tree->setVisible(m_document != nullptr);
    m_empty->setVisible(m_document == nullptr);
    rebuild();
}

QTreeWidgetItem* AssemblyTreePanel::addNode(QTreeWidgetItem* parent, int kind, const QString& id, const QString& text,
                                            const QString& iconName) {
    auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    item->setText(0, text);
    item->setIcon(0, icon(iconName));
    item->setData(0, kKindRole, kind);
    item->setData(0, kIdRole, id);
    return item;
}

void AssemblyTreePanel::rebuild() {
    // Keep what was selected and which components were open across the rebuild.
    std::set<QString> selected, expanded;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        const QString key = (*it)->data(0, kIdRole).toString() + QLatin1Char('/') +
                            ((*it)->parent() ? (*it)->parent()->data(0, kIdRole).toString() : QString());
        if ((*it)->isSelected()) {
            selected.insert(key);
        }
        if ((*it)->isExpanded()) {
            expanded.insert(key);
        }
    }
    const bool fresh = m_tree->topLevelItemCount() == 0;
    m_syncing = true;
    m_tree->clear();
    if (!m_document) {
        m_syncing = false;
        return;
    }
    const assembly::AssemblyModel& model = m_document->model();
    QTreeWidgetItem* root = addNode(nullptr, Other, QStringLiteral("assembly"), m_document->title(),
                                    QStringLiteral("tree-assembly"));
    const auto addReferences = [this](QTreeWidgetItem* parent) {
        addNode(parent, PlaneItem, QStringLiteral("0"), tr("Front Plane"), QStringLiteral("tree-plane"));
        addNode(parent, PlaneItem, QStringLiteral("1"), tr("Top Plane"), QStringLiteral("tree-plane"));
        addNode(parent, PlaneItem, QStringLiteral("2"), tr("Right Plane"), QStringLiteral("tree-plane"));
        addNode(parent, OriginItem, QStringLiteral("origin"), tr("Origin"), QStringLiteral("tree-origin"));
    };
    addReferences(root);

    auto styleMate = [](QTreeWidgetItem* item, const assembly::Mate& m) {
        using assembly::MateState;
        switch (m.state) {
        case MateState::Conflicting:
        case MateState::Broken:
        case MateState::Unsupported: item->setForeground(0, errorColor()); break;
        case MateState::Redundant: item->setForeground(0, warningColor()); break;
        case MateState::Suppressed: item->setForeground(0, quietColor()); break;
        case MateState::Ok:
            if (m.warning) {
                item->setForeground(0, warningColor());
            }
            break;
        }
        item->setToolTip(0, m.message);
    };

    using Path = std::vector<doc::ExternalReference::Step>;
    const auto addDatums = [&](QTreeWidgetItem* item, const assembly::Component& c, const QUuid& outer,
                               const Path& path) {
        if (!c.part || c.assembly) return;
        QVariantList steps;
        QString prefix = outer.toString();
        for (const auto& step : path) {
            steps << step.component << step.file;
            prefix += step.component.toString();
        }
        const auto addDatum = [&](QTreeWidgetItem* parent, const QUuid& id, const char* element,
                                  const QString& name, const QString& iconName) {
            const QString key = prefix + id.toString() + QLatin1String(element);
            auto* row = addNode(parent, DatumItem, key, name, iconName);
            row->setData(0, kIdRole + 1, outer);
            row->setData(0, kIdRole + 4, steps);
            row->setData(0, kIdRole + 2, id);
            row->setData(0, kIdRole + 3, QString::fromLatin1(element));
            return row;
        };
        for (const auto& p : c.part->points) {
            if (const auto* f = c.part->feature(p.id)) {
                addDatum(item, p.id, "point", c.part->featureName(*f), QStringLiteral("point"));
            }
        }
        const auto addFrame = [&](const QUuid& id, const QString& iconName) {
            if (const auto* f = c.part->feature(id)) {
                auto* frame = addDatum(item, f->id, "frame", c.part->featureName(*f), iconName);
                const auto labels = frameChoices();
                for (qsizetype i = 1; i < labels.size(); ++i) {
                    addDatum(frame, f->id, frameElements[i], labels[i], i == 1 ? QStringLiteral("tree-origin")
                             : i < 5 ? QStringLiteral("axis") : QStringLiteral("tree-plane"));
                }
            }
        };
        for (const auto& system : c.part->csystems) {
            addFrame(system.id, QStringLiteral("csys"));
        }
        for (const auto& connection : c.part->connections) {
            addFrame(connection.id, connection.kind == doc::ConnectionKind::Clip ? QStringLiteral("clip-point")
                                                                                 : QStringLiteral("connection-point"));
        }
    };

    // What a sub-assembly is made of, to look at: it is changed in its own document.
    const auto addInside = [this, &addDatums](QTreeWidgetItem* parent, const assembly::AssemblyModel& inside,
                             const QUuid& outer, const Path& path, const auto& again) -> void {
        for (const assembly::Component& c : inside.components) {
            QTreeWidgetItem* item = addNode(parent, Other, c.id.toString(QUuid::WithoutBraces), c.name, componentIcon(c));
            item->setToolTip(0, c.message.isEmpty() ? c.file : c.file + QLatin1Char('\n') + c.message);
            item->setForeground(0, c.state == assembly::ComponentState::Ok ? quietColor() : errorColor());
            auto nested = path;
            nested.push_back({c.id, c.fileId});
            addDatums(item, c, outer, nested);
            if (c.assembly) {
                again(item, *c.assembly, outer, nested, again);
            }
        }
    };

    // Each pattern after the components, with its copies under it.
    std::map<QUuid, QTreeWidgetItem*> patterns;
    const auto patternNode = [&](const assembly::ComponentPattern& p) {
        QTreeWidgetItem* item = addNode(nullptr, PatternItem, p.id.toString(QUuid::WithoutBraces), p.name,
                                        p.kind == assembly::ComponentPattern::Kind::Linear     ? QStringLiteral("linear-pattern")
                                        : p.kind == assembly::ComponentPattern::Kind::Circular ? QStringLiteral("circular-pattern")
                                                                                               : QStringLiteral("mirror"));
        m_tree->takeTopLevelItem(m_tree->indexOfTopLevelItem(item));
        item->setToolTip(0, p.message);
        if (!p.message.isEmpty()) {
            item->setForeground(0, warningColor());
        } else if (p.suppressed) {
            item->setForeground(0, quietColor());
        }
        if (p.suppressed) {
            QFont font = item->font(0);
            font.setItalic(true);
            item->setFont(0, font);
        }
        return item;
    };
    for (const assembly::ComponentPattern& p : model.patterns) {
        patterns[p.id] = patternNode(p);
    }

    for (const assembly::Component& c : model.components) {
        QTreeWidgetItem* parent = root;
        if (c.isCopy()) {
            const auto it = patterns.find(c.pattern);
            parent = it != patterns.end() ? it->second : root;
        }
        QTreeWidgetItem* item =
            addNode(parent, ComponentItem, c.id.toString(QUuid::WithoutBraces), componentText(c), componentIcon(c));
        item->setToolTip(0, componentTip(c, model.fileId));
        if (c.state != assembly::ComponentState::Ok) {
            item->setForeground(0, errorColor());
        } else if (!c.message.isEmpty()) {
            item->setForeground(0, warningColor()); // something in a sub-assembly is missing
        } else if (c.hidden || c.suppressed) {
            item->setForeground(0, quietColor());
        }
        if (c.suppressed) {
            QFont font = item->font(0);
            font.setItalic(true);
            item->setFont(0, font);
        }
        for (const assembly::Mate& m : model.mates) {
            if (m.refs[0].component == c.id || m.refs[1].component == c.id) {
                QTreeWidgetItem* child = addNode(item, MateItem, m.id.toString(QUuid::WithoutBraces), m.name,
                                                 QStringLiteral("tree-mate"));
                styleMate(child, m);
            }
        }
        if (c.part) {
            addReferences(item);
            addDatums(item, c, c.id, {});
        }
        if (c.assembly) {
            addInside(item, *c.assembly, c.id, {}, addInside);
        }
    }
    for (const assembly::ComponentPattern& p : model.patterns) {
        root->addChild(patterns[p.id]);
    }
    QTreeWidgetItem* mates = addNode(root, Other, QStringLiteral("mates"), tr("Mates"), QStringLiteral("tree-folder"));
    for (const assembly::Mate& m : model.mates) {
        QTreeWidgetItem* item = addNode(mates, MateItem, m.id.toString(QUuid::WithoutBraces),
                                        QStringLiteral("%1 (%2)").arg(m.name, partnerNames(model, m)),
                                        QStringLiteral("tree-mate"));
        styleMate(item, m);
    }
    if (!model.explodedViews.empty()) {
        QTreeWidgetItem* views =
            addNode(root, Other, QStringLiteral("exploded"), tr("Exploded Views"), QStringLiteral("tree-folder"));
        for (const assembly::ExplodedView& v : model.explodedViews) {
            const bool shown = model.exploded == v.id;
            QTreeWidgetItem* item = addNode(views, ExplodedItem, v.id.toString(QUuid::WithoutBraces),
                                            shown ? tr("%1 (exploded)").arg(v.name) : v.name, QStringLiteral("exploded-view"));
            item->setToolTip(0, v.message.isEmpty() ? tr("Double-click to explode or collapse it") : v.message);
            if (!v.message.isEmpty()) {
                item->setForeground(0, warningColor());
            }
            if (shown) {
                QFont font = item->font(0);
                font.setBold(true);
                item->setFont(0, font);
            }
        }
        views->setExpanded(true);
    }

    root->setExpanded(true);
    mates->setExpanded(true);
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        const QString key = (*it)->data(0, kIdRole).toString() + QLatin1Char('/') +
                            ((*it)->parent() ? (*it)->parent()->data(0, kIdRole).toString() : QString());
        if (selected.contains(key)) {
            (*it)->setSelected(true);
        }
        if (!fresh && expanded.contains(key)) {
            (*it)->setExpanded(true);
        }
    }
    m_syncing = false;
}

QList<QUuid> AssemblyTreePanel::selectedComponents() const {
    QList<QUuid> ids;
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) {
        if (kindOf(item) == ComponentItem && !ids.contains(idOf(item))) {
            ids << idOf(item);
        }
    }
    return ids;
}

QList<QUuid> AssemblyTreePanel::selectedMates() const {
    QList<QUuid> ids;
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) {
        if (kindOf(item) == MateItem && !ids.contains(idOf(item))) {
            ids << idOf(item);
        }
    }
    return ids;
}

std::optional<assembly::MateRef> AssemblyTreePanel::selectedReference() const {
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) {
        if (kindOf(item) == DatumItem) {
            assembly::MateRef ref;
            ref.kind = assembly::MateRef::Kind::Datum;
            const auto steps = item->data(0, kIdRole + 4).toList();
            for (qsizetype i = 1; i < steps.size(); i += 2)
                ref.inside.push_back({steps[i - 1].toUuid(), steps[i].toUuid()});
            ref.component = item->data(0, kIdRole + 1).toUuid();
            ref.datum = {item->data(0, kIdRole + 2).toUuid(), item->data(0, kIdRole + 3).toString().toStdString()};
            return ref;
        }
        if (kindOf(item) != PlaneItem && kindOf(item) != OriginItem) {
            continue;
        }
        assembly::MateRef ref;
        ref.kind = kindOf(item) == PlaneItem ? assembly::MateRef::Kind::Plane : assembly::MateRef::Kind::Origin;
        if (ref.kind == assembly::MateRef::Kind::Plane) {
            ref.plane = item->data(0, kIdRole).toString().toInt();
        }
        if (item->parent() && kindOf(item->parent()) == ComponentItem) {
            ref.component = idOf(item->parent());
        }
        return ref;
    }
    return std::nullopt;
}

void AssemblyTreePanel::setSelectedComponents(const QList<QUuid>& ids) {
    m_syncing = true;
    m_tree->clearSelection();
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if (kindOf(*it) == ComponentItem && ids.contains(idOf(*it))) {
            (*it)->setSelected(true);
        }
    }
    m_syncing = false;
}

void AssemblyTreePanel::addComponentActions(QMenu& menu, const QList<QUuid>& ids, const QUuid& main) {
    const assembly::AssemblyModel& model = m_document->model();
    const assembly::Component* c = model.component(main);
    if (!c) {
        return;
    }
    const auto add = [this, &menu](const QIcon& image, const QString& text, std::function<void()> chosen) {
        QAction* action = menu.addAction(image, text);
        connect(action, &QAction::triggered, this, std::move(chosen));
        return action;
    };
    add(icon(QStringLiteral("open")), openModelText(c->file),
        [this, main] { emit openPartRequested(main); })
        ->setEnabled(c->state == assembly::ComponentState::Ok);
    menu.addSeparator();
    const auto addVisibility = [&] {
        add(icon(c->hidden ? QStringLiteral("show") : QStringLiteral("hide")), c->hidden ? tr("Show") : tr("Hide"),
            [this, ids, show = c->hidden] { emit visibilityRequested(ids, show); });
        add({}, tr("Isolate"), [this, ids] { emit isolateRequested(ids); })->setToolTip(tr("Hide the other components"));
        add({}, tr("Show All"), [this] { emit isolateRequested({}); })
            ->setEnabled(std::any_of(model.components.begin(), model.components.end(),
                                     [](const assembly::Component& other) { return other.hidden; }));
    };
    if (c->isCopy()) {
        // Made again from what it copies: but for whether it is shown, changed through its pattern.
        add({}, tr("Edit Pattern"), [this, pattern = c->pattern] { emit patternEditRequested(pattern); });
        add(icon(QStringLiteral("delete")), tr("Leave Out"), [this, ids] { emit componentDeleteRequested(ids); })
            ->setToolTip(tr("The pattern makes the others without this one"));
        addVisibility();
        return;
    }
    const bool isBoard = assembly::partReaderFor(c->file) != nullptr;
    if (c->part && !c->assembly) {
        if (!c->part->connections.empty() && ids.size() == 1) {
            add({}, tr("Replace Connector…"), [this, main, folder = QFileInfo(c->file).absolutePath()] {
                const auto title = tr("Replace Connector");
                auto file = QFileDialog::getOpenFileName(this, title, folder, tr("BrokenLiquid parts (*.blpart)"));
                if (file.isEmpty() || !m_document) return;
                QStringList matches;
                auto why = assembly::replaceConnector(*m_document, main, file, matches);
                if (!why.isEmpty()) QMessageBox::warning(this, title, why);
                else if (!matches.empty()) {
                    QMessageBox result(QMessageBox::Information, title, tr("Check the route connections below."),
                                       QMessageBox::Ok, this);
                    if (matches.size() <= 10) result.setInformativeText(matches.join(QLatin1Char('\n')));
                    else result.setDetailedText(matches.join(QLatin1Char('\n')));
                    result.exec();
                }
            });
        }
        add({}, isBoard ? tr("Edit Board in Assembly") : tr("Edit Part in Assembly"),
            [this, main] { emit editComponentRequested(main, false); });
        add({}, tr("New Part on Face or Plane…"), [this, main] { emit editComponentRequested(main, true); });
        menu.addSeparator();
    }
    if (!assembly::isAssemblyFile(c->file) && !isBoard) {
        QMenu* choices = menu.addMenu(tr("Configuration"));
        const auto option = [this, main, choices, c](const QString& title, const QString& name) {
            auto* action = choices->addAction(title);
            action->setCheckable(true);
            action->setChecked(name == c->configuration);
            connect(action, &QAction::triggered, this, [this, main, name] {
                emit configurationRequested(main, name);
            });
        };
        option(tr("Follow part"), {});
        const auto part = c->part ? c->part : m_document->cache().get(c->file).part;
        if (part) {
            for (const auto& row : part->configurations) {
                option(row.name, row.name);
            }
        }
    }
    add({}, c->fixed ? tr("Float") : tr("Fix"), [this, ids, fix = !c->fixed] { emit fixRequested(ids, fix); });
    addVisibility();
    add({}, c->suppressed ? tr("Unsuppress") : tr("Suppress"),
        [this, ids, suppress = !c->suppressed] { emit suppressRequested(ids, suppress); });
    if (c->assembly) {
        QAction* flexible = add({}, tr("Flexible"), [this, ids, on = !c->flexible] { emit flexibleRequested(ids, on); });
        flexible->setCheckable(true);
        flexible->setChecked(c->flexible);
        flexible->setToolTip(tr("Its own mates let its parts move here too, instead of holding them where its file has them"));
    }
    QAction* transparent = add({}, tr("Transparent"), [this, ids, on = !c->transparent] { emit transparencyRequested(ids, on); });
    transparent->setCheckable(true);
    transparent->setChecked(c->transparent);
    menu.addSeparator();
    add({}, tr("Rename…"), [this, main, old = c->name] {
        bool ok = false;
        QString name = QInputDialog::getText(this, tr("Rename Component"), tr("Name:"), QLineEdit::Normal, old, &ok).trimmed();
        while (ok && m_document && assembly::nameTaken(m_document->model(), name, main)) {
            name = QInputDialog::getText(this, tr("Rename Component"), tr("There is another component called %1. Name:").arg(name),
                                         QLineEdit::Normal, name, &ok)
                       .trimmed();
        }
        if (ok && !name.isEmpty()) {
            emit componentRenameRequested(main, name);
        }
    })->setEnabled(ids.size() == 1);
    add(icon(QStringLiteral("delete")), tr("Delete"), [this, ids] { emit componentDeleteRequested(ids); });
}

void AssemblyTreePanel::showContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if (!m_document || !item) {
        return;
    }
    const assembly::AssemblyModel& model = m_document->model();
    QMenu menu(this);
    const QPoint where = m_tree->viewport()->mapToGlobal(pos);

    if (kindOf(item) == ComponentItem) {
        if (!item->isSelected()) {
            m_tree->clearSelection();
            item->setSelected(true);
        }
        const QList<QUuid> ids = selectedComponents();
        const assembly::Component* c = model.component(idOf(item));
        if (!c) {
            return;
        }
        addComponentActions(menu, ids, c->id);
        menu.exec(where);
        return;
    }
    if (kindOf(item) == PatternItem) {
        const assembly::ComponentPattern* p = model.pattern(idOf(item));
        if (!p) {
            return;
        }
        QAction* edit = menu.addAction(icon(QStringLiteral("linear-pattern")), tr("Edit Pattern"));
        QAction* suppress = menu.addAction(p->suppressed ? tr("Unsuppress") : tr("Suppress"));
        QAction* fill = p->skip.empty() ? nullptr : menu.addAction(tr("Bring Back the Copies Left Out"));
        menu.addSeparator();
        QAction* rename = menu.addAction(tr("Rename…"));
        QAction* remove = menu.addAction(icon(QStringLiteral("delete")), tr("Delete"));
        QAction* chosen = menu.exec(where);
        if (chosen == edit) {
            emit patternEditRequested(p->id);
        } else if (chosen && chosen == fill) {
            emit patternFillRequested(p->id);
        } else if (chosen == suppress) {
            emit patternSuppressRequested(p->id, !p->suppressed);
        } else if (chosen == rename) {
            bool ok = false;
            const QString name =
                QInputDialog::getText(this, tr("Rename Pattern"), tr("Name:"), QLineEdit::Normal, p->name, &ok);
            if (ok && !name.trimmed().isEmpty()) {
                emit patternRenameRequested(p->id, name.trimmed());
            }
        } else if (chosen == remove) {
            emit patternDeleteRequested(p->id);
        }
        return;
    }
    if (kindOf(item) == ExplodedItem) {
        const assembly::ExplodedView* v = model.explodedView(idOf(item));
        if (!v) {
            return;
        }
        const bool shown = model.exploded == v->id;
        QAction* toggle = menu.addAction(icon(QStringLiteral("exploded-view")), shown ? tr("Collapse") : tr("Explode"));
        QAction* edit = menu.addAction(tr("Edit Exploded View"));
        menu.addSeparator();
        QAction* rename = menu.addAction(tr("Rename…"));
        QAction* remove = menu.addAction(icon(QStringLiteral("delete")), tr("Delete"));
        QAction* chosen = menu.exec(where);
        if (chosen == toggle) {
            emit explodeRequested(v->id, !shown);
        } else if (chosen == edit) {
            emit explodedEditRequested(v->id);
        } else if (chosen == rename) {
            bool ok = false;
            const QString name =
                QInputDialog::getText(this, tr("Rename Exploded View"), tr("Name:"), QLineEdit::Normal, v->name, &ok);
            if (ok && !name.trimmed().isEmpty()) {
                emit explodedRenameRequested(v->id, name.trimmed());
            }
        } else if (chosen == remove) {
            emit explodedDeleteRequested(v->id);
        }
        return;
    }
    if (kindOf(item) == MateItem) {
        if (!item->isSelected()) {
            m_tree->clearSelection();
            item->setSelected(true);
        }
        const QList<QUuid> ids = selectedMates();
        const assembly::Mate* m = model.mate(idOf(item));
        if (!m) {
            return;
        }
        QAction* edit = menu.addAction(icon(QStringLiteral("mate")), tr("Edit Mate"));
        QAction* flip = menu.addAction(tr("Flip Alignment"));
        flip->setEnabled(ids.size() == 1 && m->type != assembly::MateType::Lock && m->type != assembly::MateType::Hinge &&
                         m->type != assembly::MateType::Slot && m->type != assembly::MateType::Cam);
        QAction* suppress = menu.addAction(m->suppressed ? tr("Unsuppress") : tr("Suppress"));
        menu.addSeparator();
        QAction* rename = menu.addAction(tr("Rename…"));
        rename->setEnabled(ids.size() == 1);
        QAction* remove = menu.addAction(icon(QStringLiteral("delete")), tr("Delete"));
        QAction* chosen = menu.exec(where);
        if (chosen == edit) {
            emit mateEditRequested(m->id);
        } else if (chosen == flip) {
            emit mateFlipRequested(m->id);
        } else if (chosen == suppress) {
            emit mateSuppressRequested(ids, !m->suppressed);
        } else if (chosen == rename) {
            bool ok = false;
            const QString name =
                QInputDialog::getText(this, tr("Rename Mate"), tr("Name:"), QLineEdit::Normal, m->name, &ok);
            if (ok && !name.trimmed().isEmpty()) {
                emit mateRenameRequested(m->id, name.trimmed());
            }
        } else if (chosen == remove) {
            emit mateDeleteRequested(ids);
        }
    }
}

} // namespace bl::ui
