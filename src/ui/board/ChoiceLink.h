#pragma once

// Ties a view of a board to what is chosen in its document: what is picked here, and what the view lights up because it was picked
// elsewhere. A view that nobody sees does nothing until it is shown.

#include "board/Chosen.h"

#include <QPointer>

#include <functional>
#include <utility>

class QWidget;

namespace bl::ui {

enum class Following { Off, Light, Bring }; // Bring: what lights up is also brought to where it can be seen
Following following(); // for all boards, kept in the settings
void setFollowing(Following how);

class ChoiceLink : public QObject {
    Q_OBJECT
public:
    // `show` lights up what is chosen, and nothing when that is empty.
    using Show = std::function<void(const board::Chosen&, bool bring)>;
    ChoiceLink(board::Choice& choice, QWidget* view, Show show);
    ~ChoiceLink() override;

    void set(board::Chosen chosen); // picked in this view
    void refresh();                 // after the view has been shown, or has drawn itself again
    void wishChanged();             // after setFollowing()
    bool isForeign() const { return m_foreign; } // what is chosen was picked elsewhere
    bool isShowing() const { return m_showing; } // what changes in the view now has not been picked in it
    template <class F> void quietly(F&& change) { // likewise
        const bool before = std::exchange(m_showing, true);
        change();
        m_showing = before;
    }

private:
    QPointer<board::Choice> m_choice;
    QWidget* m_view;
    Show m_show;
    bool m_foreign = false; // what is chosen was not picked here
    bool m_asked = false;   // by somebody beside the views: it lights up in any case
    bool m_bring = false;
    bool m_showing = false;
};

} // namespace bl::ui
