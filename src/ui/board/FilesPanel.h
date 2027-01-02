#pragma once

// Beside the layout: whether files for a factory show this board. They are read and compared in the background, and each difference is
// marked on the layout. A click goes there. What the board was when they were compared is what counts: after a change it says so.

#include "board/FileCheck.h"
#include "ui/electrical/FindingsPanel.h"

#include <QFutureWatcher>
#include <QPointer>

#include <atomic>
#include <memory>

class QTimer;

namespace bl::board {
class BoardDocument;
}

namespace bl::ui {

class LayoutView;

class FilesPanel : public FindingsPanel {
    Q_OBJECT
public:
    FilesPanel(LayoutView* view, QWidget* parent);
    ~FilesPanel() override;

    void check(const QStringList& paths); // of files, folders and ZIP files. A comparison that runs is given up
    bool isBusy() const { return m_work.isRunning(); }
    void stop();
    void forget(); // the list and the marks
    const board::FileReport& report() const { return m_report; }

signals:
    void otherWanted(); // somebody wants to choose other files

private:
    struct Result {
        board::FileReport report;
        QString error;
    };
    struct Count { // shared with the work, which may outlast a change of mind
        std::atomic_int done = 0, total = 0;
        std::atomic_bool stop = false;
    };
    void showReport();
    void mark(int row); // -1: none is chosen

    LayoutView* m_view;
    QStringList m_paths;
    board::FileReport m_report;
    QString m_error;
    bool m_changed = false; // the board, since then
    QFutureWatcher<Result> m_work;
    std::shared_ptr<Count> m_count;
    QTimer* m_tick;
    QToolButton* m_again;
};

// A dialog for the files: a ZIP file, some files, or one that stands for all in its folder. Empty: none.
QStringList chooseBoardFiles(QWidget* parent);

} // namespace bl::ui
