#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <TopoDS_Face.hxx>

#include <QUuid>

#include <memory>
#include <vector>

class QCheckBox;

namespace bl::ui {

class LengthField;
class SelectionBox;

// Shell (PLAN.md 6.7): hollows a body out, leaving the faces clicked in the graphics area open.
// While the command runs the bodies are see-through and the new walls are previewed in yellow; OK
// adds the feature (or changes the edited one) as one undo step. While editing, the model is shown
// as it was before the feature so its faces can be picked again.
class ShellCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit ShellCommand(CommandHost& host, const QUuid& editing = {});

    QString id() const override { return QStringLiteral("features.shell"); }
    QString title() const override { return tr("Shell"); }
    QString iconName() const override { return QStringLiteral("shell"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting: pick a face of a body as if clicked, and set values.
    bool pickFace(const QUuid& body, const TopoDS_Face& face);
    void setThickness(double mm);
    void setOutward(bool outward);
    int faceCount() const { return static_cast<int>(m_params.faces.size()); }

private:
    void buildPanel();
    void preview();
    void setSeeThrough(bool on);
    void finish();
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;

    QUuid m_editing;
    doc::ShellParams m_params;
    std::shared_ptr<const doc::BuildState> m_before; // the bodies the feature works on
    int m_index = 0;                                 // where the feature sits in the history
    SelectionBox* m_box = nullptr;
    LengthField* m_thickness = nullptr;
    QCheckBox* m_outward = nullptr;
    bool m_building = false;
    bool m_selecting = false;
};

} // namespace bl::ui
