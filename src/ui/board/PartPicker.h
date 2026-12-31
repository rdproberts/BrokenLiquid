#pragma once

// Finding a component in the libraries. The same widget wherever a part is placed: in a dialog, or beside a page.

#include "board/Library.h"
#include "electrical/Symbol.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QImage>

class QComboBox;
class QLabel;
class QLineEdit;
class QListView;
class QMenu;
class QPushButton;
class QToolButton;

namespace bl::ui {

class PartPictures;

// What somebody picked, with the value it gets.
struct PickedPart {
    board::PartKey key;
    board::WholePart whole;
    QString value;     // empty: the component's own
    QString footprint; // its name in the library; empty: it has none
};

class PartPicker : public QWidget {
    Q_OBJECT
public:
    explicit PartPicker(board::Libraries& libraries = board::Libraries::global(), QWidget* parent = nullptr);
    ~PartPicker() override;

    void setStyle(electrical::SymbolStyle style); // of the pictures: the design's
    void setText(const QString& text);            // searches for it
    void electricalOnly(); // choose a connector, cable or terminal, including those with no circuit symbol
    std::optional<PickedPart> picked() const;     // nothing while a value is missing or cannot be read
    QString missing() const;                      // why there is nothing, in words
    bool isDrawing() const;                       // the picture of the 3D body, still

signals:
    void changed();   // something else is picked, or its value or footprint is
    void activated(); // by a double click, or Enter

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    class Found;

    void search();
    void show();
    void drawBody();
    void fillScopes();
    void fillLibraries();
    void setNote();
    void fail(const QString& text);
    std::optional<board::FoundPart> current() const;

    board::Libraries& m_libraries;
    electrical::SymbolStyle m_style = electrical::SymbolStyle::Iec;
    Found* m_found;
    std::optional<board::PartKey> m_shown;
    std::shared_ptr<const board::LibraryPart> m_part;
    board::WholePart m_whole;
    QLineEdit* m_find;
    QComboBox* m_scope;
    QListView* m_list;
    QLabel* m_note;
    QMenu* m_menu;
    QLabel* m_name;
    QToolButton* m_star;
    QLabel* m_description;
    PartPictures* m_pictures;
    QLabel* m_footprintLabel;
    QComboBox* m_footprint;
    QLabel* m_valueLabel;
    QLineEdit* m_value;
    QLabel* m_facts;
    QLabel* m_faults;
    QFutureWatcher<QImage> m_drawing;
    bool m_drawAgain = false, m_electrical = false;
};

// Asks for a component in a dialog. Nothing when it was closed without one.
class PartDialog : public QDialog {
    Q_OBJECT
public:
    explicit PartDialog(electrical::SymbolStyle style, QWidget* parent = nullptr, board::Libraries& libraries = board::Libraries::global());

    PartPicker& picker() { return *m_picker; }

private:
    PartPicker* m_picker;
};

} // namespace bl::ui
