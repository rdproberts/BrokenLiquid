#include "ui/board/FilesPanel.h"

#include "board/BoardDocument.h"
#include "board/CopperFill.h"
#include "board/LayoutLook.h"
#include "core/Settings.h"
#include "ui/board/LayoutView.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QTimer>
#include <QToolButton>
#include <QtConcurrentRun>

namespace bl::ui {

FilesPanel::FilesPanel(LayoutView* view, QWidget* parent)
    : FindingsPanel(QStringLiteral("FilesPanel"), parent), m_view(view), m_tick(new QTimer(this)),
      m_again(addTool(tr("Again"), tr("Read the same files again and compare them with the board as it is now"))) {
    setIgnoring(false); // files are right, or they are made again
    const QToolButton* other = addTool(tr("Other Files…"), tr("Choose other files to compare with this board"));
    connect(m_again, &QToolButton::clicked, this, [this] { check(QStringList(m_paths)); });
    connect(other, &QToolButton::clicked, this, &FilesPanel::otherWanted);
    connect(this, &FindingsPanel::picked, this, &FilesPanel::mark);
    connect(&m_work, &QFutureWatcher<Result>::finished, this, [this] {
        if (m_count->stop) {
            return;
        }
        Result result = m_work.result();
        m_report = std::move(result.report);
        m_error = result.error;
        showReport();
    });
    m_tick->setInterval(100);
    connect(m_tick, &QTimer::timeout, this, [this] {
        if (isBusy() && m_count && m_count->total > 0) {
            list({}, tr("Comparing… %1 of %2").arg(m_count->done.load()).arg(m_count->total.load()));
        }
    });
    connect(view->document(), &doc::DocumentBase::modelChanged, this, [this] {
        if (!m_paths.isEmpty() && !m_changed) {
            m_changed = true;
            if (!isBusy()) {
                showReport();
            }
        }
    });
}

FilesPanel::~FilesPanel() { stop(); }

void FilesPanel::stop() {
    m_tick->stop();
    if (m_count) {
        m_count->stop = true;
    }
    m_work.waitForFinished(); // it stops after the file it is at
}

void FilesPanel::forget() {
    stop();
    m_paths.clear();
    m_report = {};
    m_error.clear();
    list({}, {});
    mark(-1);
}

void FilesPanel::check(const QStringList& paths) {
    board::BoardDocument* document = m_view->document();
    if (!document || paths.isEmpty()) {
        return;
    }
    stop();
    m_paths = paths;
    m_report = {};
    m_changed = false;
    m_error = document->copper().whyNotReady(); // or the areas would be compared with what they are not
    if (!m_error.isEmpty()) {
        showReport();
        return;
    }
    m_count = std::make_shared<Count>();
    setNothing({});
    list({}, tr("Reading the files…"));
    mark(-1);
    m_again->setEnabled(false);
    m_work.setFuture(QtConcurrent::run([count = m_count, paths, design = document->design()] {
        Result out;
        try {
            const std::vector<board::BoardFile> files = board::boardFilesIn(paths);
            if (!count->stop) {
                out.report = board::FileCheck(design, {.made = board::madeOf(files)}).of(files, [&](int done, int total) {
                    count->total = total;
                    count->done = done;
                    return !count->stop;
                });
            }
        } catch (const std::exception& e) {
            out.error = QString::fromUtf8(e.what());
        }
        return out;
    }));
    m_tick->start();
}

void FilesPanel::showReport() {
    m_tick->stop();
    m_again->setEnabled(!m_paths.isEmpty());
    if (!m_error.isEmpty()) {
        setNothing(m_error);
        list({}, tr("The files could not be compared"));
        mark(-1);
        return;
    }
    QStringList notes{tr("Compared: %1.").arg(m_report.compared.join(QStringLiteral(", ")))};
    if (!m_report.others.isEmpty()) {
        notes << tr("Not compared, as it is for no layer of the board: %1.").arg(m_report.others.join(QStringLiteral(", ")));
    }
    if (m_report.origin) {
        notes << tr("The files count from another place than the layout. That is no mistake.");
    }
    notes << tr("This says that the files show this layout, and not that the board will work.");
    setNothing(notes.join(QStringLiteral("\n\n")));
    QList<FindingRow> rows;
    for (const board::FileFinding& f : std::as_const(m_report.findings)) {
        rows << FindingRow{int(f.fault), board::titleOf(f.fault), QString::number(rows.size()), f.text, f.help, f.weight == board::FindingWeight::Error, {}};
    }
    const QString summary = board::summaryOf(m_report);
    list(std::move(rows), m_changed ? tr("%1. The board has changed since.").arg(summary) : summary);
    mark(-1);
}

void FilesPanel::mark(int row) {
    std::vector<planar::Point> all;
    for (const board::FileFinding& f : std::as_const(m_report.findings)) {
        if (f.at) {
            all.push_back(*f.at);
        }
    }
    m_view->setFound(std::move(all));
    if (row < 0 || row >= m_report.findings.size()) {
        m_view->setRings({});
        return;
    }
    const board::FileFinding& f = m_report.findings.at(row);
    if (f.layer) { // what is hidden cannot be looked at
        const int layer = board::sceneLayer(*f.layer);
        const auto isHidden = [&](const board::LayerLook& l) { return l.layer == layer && !l.visible; };
        if (std::ranges::any_of(m_view->layout().look().layers, isHidden)) {
            m_view->changeLook([&](board::Look& look) { std::ranges::find_if(look.layers, isHidden)->visible = true; });
        }
    }
    m_view->setRings(f.at ? std::vector{*f.at} : std::vector<planar::Point>());
    if (f.at) {
        m_view->centreOn(*f.at);
    }
}

QStringList chooseBoardFiles(QWidget* parent) {
    Settings& settings = Settings::global();
    const QString dir = QString::fromStdString(settings.get<std::string>("files.boardFilesDir", settings.get<std::string>("files.lastDir", "")));
    const QStringList files = QFileDialog::getOpenFileNames(parent, QObject::tr("Check Factory Files: choose a ZIP file, or one file of a folder for all in it"), dir,
                                                            QObject::tr("Files for a factory (%1 *.csv);;All files (*)").arg(board::gerberPatterns()));
    if (files.isEmpty()) {
        return {};
    }
    const QFileInfo first(files.front());
    settings.set("files.boardFilesDir", first.absolutePath().toStdString());
    return files.size() == 1 && first.suffix().compare(QLatin1String("zip"), Qt::CaseInsensitive) != 0 ? QStringList{first.absolutePath()} : files;
}

} // namespace bl::ui
