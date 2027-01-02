#pragma once

#include "board/Find.h"

#include <QFrame>
#include <QPointer>

class QLabel;
class QLineEdit;
class QToolButton;

namespace bl::board {
class BoardDocument;
}

namespace bl::ui {

// A line above a board's views to find parts, values, nets and pins in the one that is shown. It goes to the first while one types.
class FindBar : public QFrame {
    Q_OBJECT
public:
    explicit FindBar(board::BoardDocument* document, QWidget* parent = nullptr);

    void start();                       // shows it, with what was looked for last
    void look(const QString& text);     // as if it had been typed
    int count() const { return static_cast<int>(m_found.size()); }
    const board::Found* current() const { return m_found.empty() ? nullptr : &m_found[m_at]; }
    void step(int by);

signals:
    void found(const bl::board::Chosen& chosen);
    void closed();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override; // the arrows in the line

private:
    void search(bool go);
    void tell();

    QPointer<board::BoardDocument> m_document;
    QLineEdit* m_text;
    QLabel* m_said;
    QToolButton *m_before, *m_after;
    std::vector<board::Found> m_found;
    std::size_t m_at = 0;
};

} // namespace bl::ui
