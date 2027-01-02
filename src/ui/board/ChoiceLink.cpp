#include "ui/board/ChoiceLink.h"

#include "core/Settings.h"

#include <QSet>
#include <QWidget>

#include <algorithm>

namespace bl::ui {
namespace {

constexpr const char* kFollowing = "board.follow";

QSet<ChoiceLink*>& links() { // all there are: the user's wish is one for all boards
    static QSet<ChoiceLink*> all;
    return all;
}

} // namespace

Following following() { return Following(std::clamp(Settings::global().get<int>(kFollowing, int(Following::Light)), 0, 2)); }

void setFollowing(Following how) {
    if (how != following()) {
        Settings::global().set(kFollowing, int(how));
        for (ChoiceLink* link : QSet<ChoiceLink*>(links())) {
            link->wishChanged();
        }
    }
}

ChoiceLink::ChoiceLink(board::Choice& choice, QWidget* view, Show show) : QObject(view), m_choice(&choice), m_view(view), m_show(std::move(show)),
      m_foreign(!choice.chosen().isEmpty()) { // a view that is opened later shows it too
    connect(&choice, &board::Choice::changed, this, [this](const QObject* by) {
        if (by == m_view) {
            return;
        }
        m_foreign = true;
        m_asked = !by;
        m_bring = following() == Following::Bring;
        refresh();
    });
    links().insert(this);
}

ChoiceLink::~ChoiceLink() { links().remove(this); }

void ChoiceLink::wishChanged() {
    m_bring = m_foreign && following() == Following::Bring;
    refresh();
}

void ChoiceLink::set(board::Chosen chosen) {
    m_foreign = m_bring = false;
    if (m_choice) {
        m_choice->set(std::move(chosen), m_view);
    }
}

void ChoiceLink::refresh() {
    if (!m_foreign || !m_choice || !m_view->isVisible()) {
        return;
    }
    const bool on = m_asked || following() != Following::Off;
    quietly([&] { m_show(on ? m_choice->chosen() : board::Chosen(), on && std::exchange(m_bring, false)); });
}

} // namespace bl::ui
