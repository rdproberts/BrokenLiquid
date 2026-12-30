#pragma once

#include "ui/InteractiveCommand.h"
#include "ui/board/SchematicView.h"

namespace bl::ui {

class WireCommand : public InteractiveCommand, public SheetTool {
    Q_OBJECT
public:
    explicit WireCommand(CommandHost& host) : InteractiveCommand(host) {}
    QString id() const override { return QStringLiteral("board.wire"); }
    QString title() const override { return tr("Wire"); }
    QString iconName() const override { return QStringLiteral("schematic-wire"); }
    bool confirms() const override { return false; }
    void start() override;
    void cancel() override;
    bool escapePressed() override;
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetDoubleClicked(const SheetHit& hit) override;
    void sheetLeft() override;
    std::vector<drawing::Item> overlay() const override;

private:
    void finish();
    QPointer<SchematicView> m_view;
    QUuid m_page;
    std::optional<SheetHit> m_hit;
    std::vector<planar::Point> m_fixed, m_tail;
    bool m_free = false, m_up = false, m_join = false;
};
} // namespace bl::ui
