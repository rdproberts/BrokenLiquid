#pragma once

// Quick starts for the outline of a board: a rectangle from its numbers, a DXF file, a board file, or a flat face of a part.
// What is chosen is shown before it is taken.

#include "board/Form.h"
#include "core/Units.h"

#include <QDialog>
#include <QUuid>
#include <QWidget>

#include <TopoDS_Face.hxx>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QStackedWidget;

namespace bl::ui {

class LengthField;

// The outline of a board with its cut-outs, holes and keep-outs, as large as it fits.
class FormPicture : public QWidget {
public:
    explicit FormPicture(const board::Design& design, QWidget* parent = nullptr);
    void set(const board::FormStart* start); // null: nothing yet

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    const board::Design& m_design; // its parts stand faintly behind
    board::FormShape m_shape;
    std::vector<std::vector<planar::Ring>> m_areas;
};

class OutlineDialog : public QDialog {
    Q_OBJECT
public:
    enum class From { Rectangle, Dxf, BoardFile, Face };
    struct Part { // that is open
        QString name;
        struct Side {
            QString name;
            TopoDS_Face face;
        };
        std::vector<Side> sides; // its flat faces: the selected ones first, then the largest
    };
    OutlineDialog(const board::Design& design, std::vector<Part> parts, QWidget* parent);

    void begin(From from, const QString& file = {}); // as if somebody had chosen that
    const board::FormStart& start() const { return m_start; }

    static std::vector<Part::Side> flatSides(const doc::PartModel& part, const std::vector<TopoDS_Face>& selected = {});

private:
    void work(); // what is chosen, as a picture and in words
    void choosePart();
    QWidget* filePage(From from);

    const board::Design& m_design;
    std::vector<Part> m_parts;
    board::FormStart m_start;
    QString m_dxf, m_board; // the files
    QComboBox* m_from;
    QStackedWidget* m_pages;
    LengthField *m_width, *m_height, *m_radius, *m_hole, *m_inset;
    QLabel *m_dxfName, *m_boardName, *m_said;
    QComboBox* m_part;
    QListWidget* m_sides;
    FormPicture* m_picture;
    QPushButton* m_ok;
};

} // namespace bl::ui
