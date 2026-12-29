#pragma once

// Tools that take a place on a layout: measuring, and putting the origin somewhere.

#include "ui/InteractiveCommand.h"
#include "ui/board/LayoutView.h"

#include <QPointer>

class QLabel;

namespace bl::ui {

class LayoutTool : public InteractiveCommand, public SheetTool {
    Q_OBJECT
public:
    enum class Task { Measure, Origin };
    LayoutTool(CommandHost& host, Task task) : InteractiveCommand(host), m_task(task) {}

    QString id() const override { return m_task == Task::Measure ? QStringLiteral("board.measure") : QStringLiteral("board.origin"); }
    QString title() const override { return m_task == Task::Measure ? tr("Measure") : tr("Place Origin"); }
    QString iconName() const override { return m_task == Task::Measure ? QStringLiteral("measure") : QStringLiteral("board-origin"); }
    bool confirms() const override { return false; }
    void start() override;
    void cancel() override { stop(); }
    bool accept() override;
    void unitsChanged() override { show(); }

    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;

private:
    static planar::Point placeOf(const SheetHit& hit) { return LayoutPage::pointOf(hit.snap.value_or(hit.at)); }
    void show();
    void stop();

    Task m_task;
    QPointer<LayoutView> m_view;
    std::optional<LayoutPage::Measure> m_measure;
    bool m_done = false; // both ends stand
    QLabel* m_text = nullptr;
};

} // namespace bl::ui
