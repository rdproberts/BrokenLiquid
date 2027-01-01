// What the main window does for the copper areas of a layout.

#include "board/FormEdit.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/CopperTools.h"

#include <QMenu>

#include <algorithm>

namespace bl::ui {
namespace {

QSet<QUuid> areasOf(const LayoutView* view, bool locked) {
    QSet<QUuid> ids;
    if (view && view->document()) {
        for (const QUuid& id : view->selected()) {
            const board::CopperArea* area = view->document()->design().layout.areas.find(id);
            if (area && (locked || !area->locked)) ids.insert(id);
        }
    }
    return ids;
}

QSet<QUuid> tracksOf(const LayoutView* view) { // and vias, that are not locked
    QSet<QUuid> ids;
    if (view && view->document()) {
        const board::Layout& layout = view->document()->design().layout;
        for (const QUuid& id : view->selected()) {
            const board::Track* track = layout.tracks.find(id);
            const board::Via* via = layout.vias.find(id);
            if ((track && !track->locked) || (via && !via->locked)) ids.insert(id);
        }
    }
    return ids;
}

QSet<QUuid> drawingsOf(const LayoutView* view) { // that are not locked
    QSet<QUuid> ids;
    if (view && view->document()) {
        for (const QUuid& id : view->selected()) {
            const board::Drawing* drawing = view->document()->design().layout.drawings.find(id);
            if (drawing && !drawing->locked) ids.insert(id);
        }
    }
    return ids;
}

} // namespace

void MainWindow::registerCopper() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QString& tip,
                                std::function<void()> fn, bool checkable = false,
                                const QKeySequence& key = {}) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.scope = KeyScope::Graphics;
        s.tooltip = tip;
        s.checkable = checkable;
        m_boardCommands << s.id;
        return m_registry->add(s, std::move(fn));
    };
    // One area that can be changed, or nothing.
    const auto one = [this] {
        const QSet<QUuid> ids = areasOf(activeLayout(), false);
        return ids.size() == 1 ? *ids.begin() : QUuid();
    };
    command("board.copper", tr("Copper Area"), "copper-area",
            tr("Draw an area that is filled with copper round everything else, or have one along the edge of the board"),
            [this] {
                if (activeLayout()) startCommand(std::make_unique<DrawAreaCommand>(*this));
            },
            false, QKeySequence(Qt::Key_A));
    command("board.copper.edit", tr("Edit Boundary"), "copper-corners",
            tr("Move, add and remove corners of the selected copper area, and bend its sides"), [this, one] {
        if (const QUuid id = one(); !id.isNull()) startCommand(std::make_unique<EditAreaCommand>(*this, id));
    });
    command("board.copper.cut", tr("Cut Piece Out"), "copper-cut", tr("Draw a piece that the selected copper area leaves free"), [this, one] {
        if (const QUuid id = one(); !id.isNull()) startCommand(std::make_unique<DrawAreaCommand>(*this, id));
    });
    command("board.copper.copy", tr("Copy to Layers"), "copper-copy", tr("Give other layers the same area as the selected one"), [this] {
        if (const QSet<QUuid> ids = areasOf(activeLayout(), true); !ids.isEmpty()) startCommand(std::make_unique<CopyAreaCommand>(*this, ids));
    });
    command("board.copper.fill", tr("Fill Copper"), "copper-fill", tr("Fill all copper areas that are out of date"), [this] {
        if (LayoutView* view = activeLayout()) {
            view->document()->copper().fillSoon();
            updateCopperCommands();
        }
    });
    command("board.copper.auto", tr("Fill after Changes"), "copper-auto",
            tr("Fill copper areas again after each change, in the background. Otherwise they are shown as out of date"),
            [this] {
                if (LayoutView* view = activeLayout()) view->setFillsByItself(m_registry->action(QStringLiteral("board.copper.auto"))->isChecked());
            },
            true);
}

void MainWindow::updateCopperCommands() {
    const LayoutView* view = activeLayout();
    const board::BoardDocument* document = view ? view->document() : nullptr;
    const auto action = [this](const char* id) { return m_registry->action(QString::fromLatin1(id)); };
    const bool idle = document && !m_command;
    const qsizetype free = areasOf(view, false).size();
    action("board.copper")->setEnabled(idle);
    action("board.copper.edit")->setEnabled(idle && free == 1);
    action("board.copper.cut")->setEnabled(idle && free == 1);
    action("board.copper.copy")->setEnabled(idle && !areasOf(view, true).isEmpty() && document->design().layout.stack.copper.size() > 1);
    action("board.copper.fill")->setEnabled(document && !document->copper().isReady() && !document->copper().isBusy());
    action("board.copper.auto")->setEnabled(document != nullptr);
    action("board.copper.auto")->setChecked(document && document->copper().mode() == board::CopperFill::Mode::Fill);
    if (view) {
        action("board.delete")->setEnabled(idle && (free > 0 || !selectedForm().isEmpty() || !tracksOf(view).isEmpty() || !drawingsOf(view).isEmpty()));
    }
}

void MainWindow::addCopperTo(QMenu& menu) {
    if (areasOf(activeLayout(), true).isEmpty()) {
        return;
    }
    for (const char* id : {"board.copper.edit", "board.copper.cut", "board.copper.copy"}) {
        menu.addAction(m_registry->action(QString::fromLatin1(id)));
    }
    menu.addSeparator();
}

// Copper, texts and marks, keep-outs, and what the outline has.
bool MainWindow::eraseOnLayout() {
    LayoutView* view = activeLayout();
    if (!view) {
        return false;
    }
    if (m_command) {
        return true; // which takes that key itself
    }
    board::BoardDocument* document = view->document();
    const QSet<QUuid> areas = areasOf(view, false), tracks = tracksOf(view), drawings = drawingsOf(view), ids = areas + tracks + drawings, form = selectedForm();
    const qsizetype others = view->selection().size() - ids.size() - form.size();
    const size_t mark = document->undoMark();
    if (!ids.isEmpty()) {
        const QString label = !drawings.isEmpty()  ? drawings.size() < ids.size() ? tr("Delete") : tr("Delete Texts and Marks")
                              : !tracks.isEmpty()  ? tr("Delete Copper")
                              : areas.size() == 1 ? tr("Delete Copper Area")
                                                   : tr("Delete Copper Areas");
        document->transact(label,
                           [&](board::Design& design) {
            for (const QUuid& id : ids) {
                if (!design.layout.areas.remove(id) && !design.layout.tracks.remove(id) && !design.layout.vias.remove(id)) design.layout.drawings.remove(id);
            }
            return true;
        });
    }
    if (QString why; !form.isEmpty() && !board::removeFromForm(*document, form, &why) && !why.isEmpty()) {
        showStatus(why, 6000);
    }
    if (!ids.isEmpty() && !form.isEmpty()) {
        document->joinUndo(mark, tr("Delete"));
    }
    if (others > 0) {
        showStatus(tr("Parts cannot be deleted here yet, nor what is locked."), 6000);
    }
    return true;
}

} // namespace bl::ui
