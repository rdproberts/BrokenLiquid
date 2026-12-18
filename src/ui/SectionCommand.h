#pragma once

#include "ui/DocumentView.h"
#include "ui/InteractiveCommand.h"

#include <AIS_Shape.hxx>

#include <QPointer>

#include <optional>

class QCheckBox;
class QComboBox;

namespace bl::ui {

class LengthField;
class LengthHandle;
class SelectionBox;

// View > Section View (PLAN.md 6.10): cut the display with a plane, live preview while editing.
// OK keeps the section on. Only saving or deleting a named view changes the part.
class SectionCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit SectionCommand(CommandHost& host) : InteractiveCommand(host) {}

    QString id() const override { return QStringLiteral("view.section"); }
    QString title() const override { return tr("Section View"); }
    QString iconName() const override { return QStringLiteral("view-section"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

private:
    void savedViews(doc::Document& document);
    void preview();
    void resetOffset(); // centre of the visible model along the plane normal
    void showPlane();   // the cut plane and the arrow that drags it
    void hidePlane();

    SectionSpec m_spec;
    QComboBox* m_reference = nullptr;
    SelectionBox* m_faceBox = nullptr;
    LengthField* m_offset = nullptr;
    QCheckBox* m_flip = nullptr;
    QCheckBox* m_cap = nullptr;
    bool m_hasFace = false;
    QPointer<LengthHandle> m_handle;
    QPointer<DocumentView> m_planeView;
    Handle(AIS_Shape) m_square;
};

} // namespace bl::ui
