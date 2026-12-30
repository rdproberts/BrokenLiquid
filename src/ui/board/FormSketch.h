#pragma once

// The sketch editor on the outline or a keep-out of a board. It is the editor of a part: only the view and the document it
// works on are others, and the parts of the layout stand faintly behind the sketch.

#include "board/BoardDocument.h"
#include "ui/SketchEditor.h"

#include <AIS_InteractiveObject.hxx>

#include <QCoreApplication>
#include <QPointer>

namespace bl::board {
class LayoutScene;
}

namespace bl::ui {

class BoardPage;

// The window for the editor, with the sketches of the board in place of the board.
class FormHost : public CommandHost {
public:
    FormHost(CommandHost& window, DocumentView* sketches);

    PropertyPanel& panel() override { return m_window.panel(); }
    DocumentView* activeView() override;
    doc::Document* activeDocument() override;
    Units units() const override { return m_window.units(); }
    void showStatus(const QString& text, int ms = 4000) override { m_window.showStatus(text, ms); }
    void setStateText(const QString& text) override { m_window.setStateText(text); }

private:
    CommandHost& m_window;
    QPointer<QWidget> m_sketches;
};
struct FormHostFirst { // the editor needs it from its beginning to its end
    FormHost sketches;
};

class FormSketch : private FormHostFirst, public SketchEditor {
    Q_DECLARE_TR_FUNCTIONS(FormSketch)
public:
    // The page has to show its sketches already. A new sketch is the outline, or that of `keepOut`.
    FormSketch(CommandHost& window, BoardPage* page, doc::SketchFeature sketch, bool isNew, std::optional<board::KeepOut> keepOut = {});
    ~FormSketch() override;

    void start() override;
    bool accept() override;
    void cancel() override;

    void putInto(board::Design& design) const; // as it is now, for autosaves

private:
    void add(board::Design& design) const; // what a new sketch is for
    void leave();

    CommandHost& m_window;
    QPointer<BoardPage> m_page;
    bool m_new;
    std::optional<board::KeepOut> m_keepOut;
    std::vector<Handle(AIS_InteractiveObject)> m_behind;
};

// The parts of a layout as lines and areas in one pale colour, for behind a sketch. Without `texts` nothing that is written on
// them. Null: there are none.
Handle(AIS_InteractiveObject) partsBehind(const board::LayoutScene& layout, const QColor& colour, bool texts);

} // namespace bl::ui
