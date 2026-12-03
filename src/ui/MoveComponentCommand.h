#pragma once

#include "ui/InteractiveCommand.h"

#include <QUuid>

class QLabel;

namespace bl::ui {

// Move Component / Rotate Component (PLAN.md 6.8): drag components in the graphics area; each drag is
// one undo step. A tool window: it has a Close button only. (Dragging a component without the
// command moves it too.) Shows what the component picked is still free to do.
class MoveComponentCommand : public InteractiveCommand {
    Q_OBJECT
public:
    MoveComponentCommand(CommandHost& host, bool rotate) : InteractiveCommand(host), m_rotate(rotate) {}

    QString id() const override { return m_rotate ? QStringLiteral("assembly.rotate") : QStringLiteral("assembly.move"); }
    QString title() const override { return m_rotate ? tr("Rotate Component") : tr("Move Component"); }
    QString iconName() const override {
        return m_rotate ? QStringLiteral("rotate-component") : QStringLiteral("move-component");
    }
    bool confirms() const override { return false; }

    void start() override;
    void selectionChanged() override { describe(); }
    void unitsChanged() override { describe(); }
    void cancel() override;
    bool escapePressed() override;

private:
    void describe();
    void setRotate(bool rotate);

    bool m_rotate;
    QLabel* m_what = nullptr;
};

} // namespace bl::ui
