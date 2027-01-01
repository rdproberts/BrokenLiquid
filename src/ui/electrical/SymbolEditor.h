#pragma once

#include "electrical/SymbolEdit.h"
#include "ui/electrical/SheetCanvas.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QLabel;
class QListWidget;

namespace bl::ui {

class SymbolPane;

// Draws a symbol of its own, away from any document, and saves it in a library: Place Component finds it there.
class SymbolEditor : public QDialog {
public:
    explicit SymbolEditor(QWidget* parent);
    void run(const QString& demo);
    bool mayDiscard(); // asks when there are unsaved edits
    void start(electrical::Symbol symbol, const QUuid& from); // of this library, where it goes back to; null: of none
    electrical::SymbolEdit model;
    enum Tool { Select, Line, Rectangle, Circle, Arc, Fill, Text, Pin, Field };
    int tool() const;
    void refresh(bool fit = false);
    void apply(electrical::Symbol next, bool fit = false);
    void edit(electrical::Pick pick);
    void choose(SymbolPane* pane);
    void selectMode();
    bool editPin(electrical::Pin& pin);

protected:
    void reject() override;

private:
    SymbolPane* first = nullptr;
    SymbolPane* second = nullptr;
    SymbolPane* active = nullptr;
    QLineEdit *name, *title, *prefix;
    QComboBox *units, *tools;
    QCheckBox* supply;
    QLabel* hint;
    QListWidget* faults;
    QByteArray saved;
    QString savedName; // in `library`; empty: it is in none yet
    QUuid library;     // where it goes; null: the user's own

    void step(bool done);
    void metadata();
    void setSupply(bool on);
    void load(bool copy);
    void save();
    void makeComponent(const QString& demo = {});
    void importDrawing();
    void table();
    void check();
};

std::optional<electrical::Symbol> pastePins(QWidget* parent, const QString& name, const QString& prefix);

class SymbolPane : public QObject, public SheetOwner, public SheetTool {
public:
    SymbolPane(SymbolEditor& window, electrical::SymbolStyle style);
    SheetCanvas* canvas;
    electrical::SymbolStyle style;
    QList<electrical::Pick> selection() const;
    void selectGroup();
    void setMode();
    void fitPage();
    QPointF pixelOf(drawing::P2 at) const { return canvas->toPixel(at + origin); } // of a place in the symbol
    void change(electrical::Edit edit);
    QStringList pageNames() const override { return {}; }
    int pageIndex() const override { return 0; }
    void activatePage(int) override {}
    SheetPage page() const override;
    void previewMove(const QList<QUuid>&, const SheetHit&, drawing::P2 delta) override;
    void finishMove(const QList<QUuid>&, const SheetHit&, bool keep) override;
    void nudge(const QList<QUuid>&, drawing::P2 delta) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetMoved(const SheetHit& hit) override;
    std::vector<drawing::Item> overlay() const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    SymbolEditor& editor;
    mutable QList<QUuid> ids;
    mutable QList<electrical::Pick> picks;
    std::optional<electrical::Symbol> preview;
    drawing::P2 origin, pointer;
    double width = 0, height = 0;
    std::vector<drawing::P2> points;
};

} // namespace bl::ui
