#pragma once

#include "drawing/DrawingDocument.h"
#include "ui/electrical/SheetCanvas.h"

#include <QPointer>

namespace bl::ui {

// The drawing supplies the contents of a canvas, projected snaps and undoable moves.
class SheetView : public SheetCanvas, private SheetOwner {
    Q_OBJECT
public:
    explicit SheetView(drawing::DrawingDocument* document, QWidget* parent = nullptr);

    drawing::DrawingDocument* document() const { return m_document; }

    // What the View Palette drags: the number of a drawing::Orientation as text.
    static constexpr const char* kViewMime = "application/x-brokenliquid-view";

signals:
    void viewDragged(int orientation); // a standard view comes in: start the command that places it
    void viewDragEnded();              // it left again

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool event(QEvent* event) override;

private:
    bool available() const override { return m_document; }
    QStringList pageNames() const override;
    int pageIndex() const override { return m_document->sheetIndex(); }
    void activatePage(int index) override { m_document->setSheetIndex(index); }
    SheetPage page() const override;
    void refineHit(SheetHit& hit, const QUuid& lineView, double reach, const SheetTool& tool) const override;
    void previewMove(const QList<QUuid>& ids, const SheetHit& pressed, drawing::P2 by) override;
    void finishMove(const QList<QUuid>& ids, const SheetHit& pressed, bool keep) override;
    void nudge(const QList<QUuid>& ids, drawing::P2 by) override;

    QPointer<drawing::DrawingDocument> m_document;
};

} // namespace bl::ui
