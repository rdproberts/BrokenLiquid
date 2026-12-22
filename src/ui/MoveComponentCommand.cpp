#include "ui/MoveComponentCommand.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/Context.h"
#include "ui/ComponentDragger.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <QComboBox>
#include <QLabel>

namespace bl::ui {

void MoveComponentCommand::start() {
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(tr("Drag a component: it moves as far as its mates allow. Esc while dragging puts it back."));
    PanelGroup* group = panel.addGroup(tr("Drag"));
    QComboBox* mode = group->addChoice(tr("Dragging"), {tr("Moves"), tr("Rotates")}, m_rotate ? 1 : 0);
    connect(mode, &QComboBox::currentIndexChanged, this, [this](int i) { setRotate(i == 1); });
    m_what = panel.addGroup(tr("Component"))->addText();
    m_what->setWordWrap(true);
    setRotate(m_rotate);
    if (DocumentView* view = m_host.activeView(); view && view->dragger()) {
        view->dragger()->setRefused([this](const QString& why) { m_host.showStatus(why); });
    }
    describe();
}

void MoveComponentCommand::setRotate(bool rotate) {
    m_rotate = rotate;
    if (DocumentView* view = m_host.activeView(); view && view->dragger()) {
        view->dragger()->setMode(rotate ? ComponentDragger::Mode::Rotate : ComponentDragger::Mode::Move);
    }
}

void MoveComponentCommand::describe() {
    const DocumentView* view = m_host.activeView();
    const assembly::AssemblyDocument* a = view ? view->assembly() : nullptr;
    if (!m_what || !a) {
        return;
    }
    QStringList lines;
    for (const QUuid& id : view->selectedBodies()) {
        if (const assembly::Component* c = a->model().component(id)) {
            const QString held = assembly::heldInPlace(a->model(), *c);
            lines << (!held.isEmpty()   ? held
                      : c->fixed        ? tr("%1 is fixed: Float it in the Assembly Tree to move it.").arg(c->name)
                      : c->freedom == 0 ? tr("%1 is fully held by its mates.").arg(c->name)
                                        : tr("%1 has %n degree(s) of freedom left.", nullptr, c->freedom).arg(c->name));
        }
    }
    m_what->setText(lines.isEmpty() ? tr("Click a component to see how freely it moves.") : lines.join(QLatin1Char('\n')));
}

void MoveComponentCommand::cancel() {
    if (DocumentView* view = m_host.activeView(); view && view->dragger()) {
        view->dragger()->cancel();
        view->dragger()->setMode(ComponentDragger::Mode::Move);
        view->dragger()->setRefused({});
    }
}

bool MoveComponentCommand::escapePressed() {
    DocumentView* view = m_host.activeView();
    return view && view->dragger() && view->dragger()->cancel();
}

} // namespace bl::ui
