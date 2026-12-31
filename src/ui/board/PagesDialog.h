#pragma once

// Which pages of a circuit go into a file or onto paper, and how. Beside the choices one sees each page as it comes out.

#include "board/PageOutput.h"

#include <QDialog>

#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QToolButton;

namespace bl::ui {

class PagePreview;

class PagesDialog : public QDialog {
    Q_OBJECT
public:
    enum class Purpose { Export, Print };
    // `page`: the one that is shown in the window.
    PagesDialog(const board::Design& design, const QString& title, int page, Purpose purpose, QWidget* parent);

    board::PagesWanted wanted() const;
    drawing::SheetSet sheets() const; // of these
    QString format() const;           // "pdf", "svg", "dxf" or "png"
    std::optional<drawing::Paper> paper() const; // to print on; none: each on paper of its own size
    bool fitted() const;              // a page larger than the paper is printed smaller

    void choose(const QString& pages, bool color); // as a person does: "1-3, 5"
    void setPaper(int index);
    void look(int page); // at this one, among those that are chosen

private:
    QList<int> pages(QString* problem = nullptr) const;
    void refresh(); // the preview and what is said under the choices
    void remember() const;

    const board::Design m_design;
    const QString m_title;
    const int m_current;
    const Purpose m_purpose;
    int m_shown = 0; // its place in the circuit
    QHash<int, bool> m_off; // pages that were looked at: whether something hangs over the edge of the paper

    QRadioButton *m_all, *m_this, *m_some;
    QLineEdit* m_range;
    QComboBox *m_format = nullptr, *m_paper = nullptr, *m_size = nullptr, *m_color;
    QLabel *m_status, *m_name;
    PagePreview* m_preview;
    QToolButton *m_back, *m_next;
    QPushButton* m_ok;
};

} // namespace bl::ui
