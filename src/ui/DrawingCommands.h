#pragma once

// Commands that make and change drawing views (PLAN.md 6.9). They show the view as it will be while
// the mouse moves over the sheet; a click places it.

#include "drawing/DrawingDocument.h"
#include "ui/InteractiveCommand.h"
#include "ui/SheetView.h"

#include <QStringList>

#include <array>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;

namespace bl::ui {

class LengthField;
class PanelGroup;

// What all commands on a sheet share: while one runs, the sheet's clicks are its picks, and what it
// is about to place is a preview (DrawingDocument::preview) that Cancel takes back.
class SheetCommand : public InteractiveCommand, public SheetTool {
    Q_OBJECT
public:
    explicit SheetCommand(CommandHost& host) : InteractiveCommand(host) {}

    void start() final;
    void cancel() override;
    bool ignores(const QUuid& id) const override { return !m_placing.isNull() && id == m_placing; }

protected:
    virtual void begin() = 0; // build the panel; the document and the sheet are there

    drawing::DrawingDocument& document() const { return *m_document; }
    SheetView& sheetView() const { return *m_sheets; }
    // The sheet without the preview.
    const drawing::Sheet& committed() const;
    void preview(const std::function<void(drawing::DrawingModel&, drawing::Sheet&)>& change);
    void repaint() { m_sheets->update(); }

    QUuid m_placing; // the view or annotation that follows the mouse

private:
    QPointer<drawing::DrawingDocument> m_document;
    QPointer<SheetView> m_sheets;
};

// Scale, hidden lines and smooth edges: the same for every kind of view.
class ViewLook {
public:
    void build(PanelGroup* group, const drawing::View& view, drawing::DraftingStandard standard, const QString& unset,
               const std::function<void()>& changed);
    void apply(drawing::View& view) const;
    // As Auto Drawing has them: pictorial views without hidden lines, others without smooth edges.
    void suit(drawing::Orientation orientation); // without telling `changed`

private:
    QComboBox* m_scale = nullptr;
    QCheckBox* m_hidden = nullptr;
    QCheckBox* m_tangent = nullptr;
};

// Model View: a part or assembly from one of the standard directions.
class ModelViewCommand : public SheetCommand {
    Q_OBJECT
public:
    // `files`: the models to offer.
    ModelViewCommand(CommandHost& host, QStringList files, drawing::Orientation orientation = drawing::Orientation::Front)
        : SheetCommand(host), m_files(std::move(files)) {
        m_view.orientation = orientation;
    }

    QString id() const override { return QStringLiteral("drawing.modelView"); }
    QString title() const override { return tr("Model View"); }
    QString iconName() const override { return QStringLiteral("model-view"); }
    bool accept() override;
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;

protected:
    void begin() override;

private:
    void browse();
    void useFile(const QString& file);
    void show();

    QStringList m_files;
    QComboBox* m_model = nullptr;
    QComboBox* m_orientation = nullptr;
    QComboBox* m_turns = nullptr;
    QComboBox* m_exploded = nullptr; // an assembly's exploded view
    QComboBox* m_flat = nullptr;
    ViewLook m_look;
    drawing::View m_view; // as last shown, with its projection
    std::shared_ptr<const doc::PartModel> m_assembled; // its model as assembled
    drawing::P2 m_at;     // where its middle goes
};

// Projected View: stays with one parent and places view after view.
class ProjectedViewCommand : public SheetCommand {
    Q_OBJECT
public:
    ProjectedViewCommand(CommandHost& host, const QUuid& parent) : SheetCommand(host), m_parent(parent) {}

    QString id() const override { return QStringLiteral("drawing.projected"); }
    QString title() const override { return tr("Projected View"); }
    QString iconName() const override { return QStringLiteral("projected-view"); }
    int wanted() const override { return m_parent.isNull() ? Views : Nothing; }
    bool accept() override;
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetLeft() override;
    bool escapePressed() override; // the parent is let go first

protected:
    void begin() override;

private:
    void setParent(const QUuid& parent);
    void show(drawing::P2 at);

    QUuid m_parent;
    QLabel* m_info = nullptr;
    ViewLook m_look;
    std::array<std::optional<drawing::View>, 4> m_shown; // by side, with their projections
};

// Section View: two points of the cutting line, then the place.
class SectionViewCommand : public SheetCommand {
    Q_OBJECT
public:
    explicit SectionViewCommand(CommandHost& host) : SheetCommand(host) {}

    QString id() const override { return QStringLiteral("drawing.section"); }
    QString title() const override { return tr("Section View"); }
    QString iconName() const override { return QStringLiteral("drawing-section"); }
    int wanted() const override { return m_points < 2 ? Lines | Views : Nothing; }
    bool accept() override;
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    bool escapePressed() override; // one point back
    std::vector<drawing::Item> overlay() const override;

protected:
    void begin() override;

private:
    drawing::P2 pointFor(const SheetHit& hit) const; // in the parent's coordinates
    void prompt();
    void show(drawing::P2 at);

    QUuid m_parent;
    int m_points = 0;
    drawing::P2 m_from, m_to; // the parent's coordinates
    drawing::P2 m_at;
    QLineEdit* m_label = nullptr;
    QCheckBox* m_flip = nullptr;
    ViewLook m_look;
    std::array<std::optional<drawing::View>, 2> m_shown; // looking each way
};

// Detail View: the circle, then the place.
class DetailViewCommand : public SheetCommand {
    Q_OBJECT
public:
    explicit DetailViewCommand(CommandHost& host) : SheetCommand(host) {}

    QString id() const override { return QStringLiteral("drawing.detail"); }
    QString title() const override { return tr("Detail View"); }
    QString iconName() const override { return QStringLiteral("detail-view"); }
    int wanted() const override { return m_step == 0 ? Lines | Views : Nothing; }
    bool accept() override;
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    bool escapePressed() override;
    std::vector<drawing::Item> overlay() const override;

protected:
    void begin() override;

private:
    void prompt();
    void show(drawing::P2 at);

    QUuid m_parent;
    int m_step = 0; // 0 centre, 1 radius, 2 place
    drawing::P2 m_center; // the parent's coordinates
    double m_radius = 0.0;
    drawing::P2 m_at;
    QLineEdit* m_label = nullptr;
    QComboBox* m_scale = nullptr;
};

// Changing a view that is there.
class ViewPropertiesCommand : public SheetCommand {
    Q_OBJECT
public:
    ViewPropertiesCommand(CommandHost& host, const QUuid& view) : SheetCommand(host), m_id(view) {}

    QString id() const override { return QStringLiteral("drawing.viewProperties"); }
    QString title() const override;
    QString iconName() const override { return QStringLiteral("tree-view"); }
    bool accept() override;

protected:
    void begin() override;

private:
    void replaceModel();
    void show();

    QUuid m_id;
    QString m_file; // another model
    QLabel* m_fileText = nullptr;
    QComboBox* m_configuration = nullptr;
    void configurationChoices(const drawing::View& view);
    QComboBox* m_orientation = nullptr;
    QComboBox* m_turns = nullptr;
    QLineEdit* m_label = nullptr;
    QCheckBox* m_flip = nullptr;
    QCheckBox* m_cutAll = nullptr;
    QCheckBox* m_aligned = nullptr;
    LengthField* m_radius = nullptr;
    ViewLook m_look;
};

} // namespace bl::ui
