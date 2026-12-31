#include "ui/board/PagesDialog.h"

#include "core/Settings.h"
#include "ui/PrintSheets.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace bl::ui {

// A sheet on its paper, as large as there is room.
class PagePreview : public QWidget {
public:
    explicit PagePreview(QWidget* parent = nullptr) : QWidget(parent) { setMinimumSize(420, 320); }

    void present(drawing::Display sheet, QSizeF paper, bool shrink, drawing::ColorOf color) {
        m_sheet = std::move(sheet), m_paper = paper, m_shrink = shrink, m_color = std::move(color);
        m_picture = {};
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(0xd5, 0xda, 0xe0));
        if (m_paper.isEmpty()) {
            return;
        }
        const QSizeF size = m_paper.scaled(QSizeF(width() - 28, height() - 28), Qt::KeepAspectRatio);
        const QRectF where(QPointF(0.5 * (width() - size.width()), 0.5 * (height() - size.height())), size);
        const qreal ratio = devicePixelRatioF();
        const QSize pixels = (size * ratio).toSize();
        if (m_picture.size() != pixels) {
            m_picture = QImage(pixels, QImage::Format_RGB32);
            m_picture.fill(Qt::white);
            QPainter on(&m_picture);
            on.setRenderHint(QPainter::Antialiasing);
            const double dots = pixels.width() / m_paper.width(); // for each mm; lines are nearly as wide, or a large sheet would be grey
            drawing::paintPage(on, m_sheet, 25.4 * dots, m_paper, m_shrink, {.color = m_color, .minWidth = 0.8 / dots});
        }
        p.fillRect(where.translated(3, 3), QColor(0, 0, 0, 60));
        p.drawImage(where, m_picture);
    }
    void resizeEvent(QResizeEvent*) override { m_picture = {}; }

private:
    drawing::Display m_sheet;
    QSizeF m_paper;
    bool m_shrink = false;
    drawing::ColorOf m_color;
    QImage m_picture;
};

namespace {

constexpr const char* kFormats[] = {"pdf", "svg", "dxf", "png"};

QSizeF lyingFlat(drawing::Paper paper) {
    const drawing::PaperSize& size = drawing::sizeOf(paper);
    return {size.width, size.height};
}

} // namespace

PagesDialog::PagesDialog(const board::Design& design, const QString& title, int page, Purpose purpose, QWidget* parent)
    : QDialog(parent), m_design(design), m_title(title), m_current(page), m_purpose(purpose), m_shown(page) {
    const bool print = purpose == Purpose::Print;
    const int count = static_cast<int>(design.circuit.pages.size());
    setWindowTitle(print ? tr("Print Pages") : tr("Export Pages"));
    setObjectName(QStringLiteral("PagesDialog"));
    const Settings& s = Settings::global();

    m_all = new QRadioButton(tr("All pages (%1)").arg(count));
    m_this = new QRadioButton(tr("This page"));
    m_some = new QRadioButton(tr("Pages"));
    m_all->setChecked(true);
    m_this->setEnabled(count > 1);
    m_some->setEnabled(count > 1);
    m_range = new QLineEdit;
    m_range->setPlaceholderText(QStringLiteral("1-3, 5"));
    m_range->setEnabled(count > 1);
    m_range->setMaximumWidth(120);
    m_color = new QComboBox;
    m_color->addItems({tr("Black and white"), tr("Colour")});
    m_color->setCurrentIndex(s.get<bool>("board.pagesInColour", false) ? 1 : 0);

    auto* form = new QFormLayout;
    form->addRow(tr("Pages"), m_all);
    form->addRow({}, m_this);
    auto* some = new QHBoxLayout;
    some->addWidget(m_some);
    some->addWidget(m_range, 1);
    form->addRow({}, some);
    if (print) {
        m_paper = new QComboBox;
        m_paper->addItem(tr("As large as each page"));
        for (const drawing::PaperSize& size : drawing::paperSizes()) {
            m_paper->addItem(QString::fromLatin1(size.name), static_cast<int>(size.paper));
        }
        m_paper->setCurrentIndex(std::max(0, m_paper->findText(QString::fromStdString(s.get<std::string>("board.printPaper", "")))));
        m_size = new QComboBox;
        m_size->addItems({tr("Fit to paper"), tr("True size")});
        m_size->setCurrentIndex(s.get<bool>("board.printTrueSize", false) ? 1 : 0);
        form->addRow(tr("Paper"), m_paper);
        form->addRow(tr("Size"), m_size);
        connect(m_paper, &QComboBox::currentIndexChanged, this, &PagesDialog::refresh);
        connect(m_size, &QComboBox::currentIndexChanged, this, &PagesDialog::refresh);
    } else {
        m_format = new QComboBox;
        m_format->addItem(tr("PDF"));
        m_format->addItem(tr("SVG"));
        m_format->addItem(tr("DXF"));
        m_format->addItem(tr("PNG picture, 300 dpi"));
        const auto last = std::ranges::find(kFormats, s.get<std::string>("export.lastPageFormat", "pdf"));
        m_format->setCurrentIndex(last == std::end(kFormats) ? 0 : static_cast<int>(last - kFormats));
        form->addRow(tr("Format"), m_format);
        connect(m_format, &QComboBox::currentIndexChanged, this, &PagesDialog::refresh);
    }
    form->addRow(tr("Colours"), m_color);
    m_status = new QLabel;
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setAlignment(Qt::AlignTop | Qt::AlignLeft);

    m_preview = new PagePreview;
    m_back = new QToolButton;
    m_back->setArrowType(Qt::LeftArrow);
    m_back->setToolTip(tr("The page before"));
    m_next = new QToolButton;
    m_next->setArrowType(Qt::RightArrow);
    m_next->setToolTip(tr("The next page"));
    m_name = new QLabel;
    m_name->setAlignment(Qt::AlignCenter);
    m_name->setTextFormat(Qt::PlainText);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_ok = buttons->addButton(print ? tr("Print…") : tr("Export…"), QDialogButtonBox::AcceptRole);
    m_ok->setDefault(true);

    auto* left = new QVBoxLayout;
    left->addLayout(form);
    left->addSpacing(8);
    left->addWidget(m_status, 1);
    auto* turn = new QHBoxLayout;
    turn->addWidget(m_back);
    turn->addWidget(m_name, 1);
    turn->addWidget(m_next);
    auto* right = new QVBoxLayout;
    right->addWidget(m_preview, 1);
    right->addLayout(turn);
    auto* both = new QHBoxLayout;
    both->addLayout(left);
    both->addSpacing(8);
    both->addLayout(right, 1);
    m_status->setFixedWidth(270);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(both, 1);
    layout->addWidget(buttons);
    resize(980, 600);

    for (QRadioButton* button : {m_all, m_this, m_some}) {
        connect(button, &QRadioButton::toggled, this, [this](bool on) {
            if (on) {
                refresh();
            }
        });
    }
    connect(m_range, &QLineEdit::textEdited, this, [this] {
        m_some->setChecked(true);
        refresh();
    });
    connect(m_color, &QComboBox::currentIndexChanged, this, &PagesDialog::refresh);
    const auto step = [this](int by) {
        const QList<int> all = pages();
        look(all.value(all.indexOf(m_shown) + by, m_shown));
    };
    connect(m_back, &QToolButton::clicked, this, [step] { step(-1); });
    connect(m_next, &QToolButton::clicked, this, [step] { step(1); });
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        remember();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    refresh();
}

QList<int> PagesDialog::pages(QString* problem) const {
    if (m_this->isChecked()) {
        return {m_current};
    }
    const QString text = m_some->isChecked() ? m_range->text().trimmed() : QString();
    if (m_some->isChecked() && text.isEmpty()) {
        if (problem) {
            *problem = tr("Type the pages, for example 1-3, 5.");
        }
        return {};
    }
    return board::pagesFrom(text, static_cast<int>(m_design.circuit.pages.size()), problem);
}

board::PagesWanted PagesDialog::wanted() const { return {pages(), m_color->currentIndex() == 1}; }

drawing::SheetSet PagesDialog::sheets() const { return board::sheetsFor(m_design, m_title, wanted()); }

QString PagesDialog::format() const { return m_format ? QString::fromLatin1(kFormats[m_format->currentIndex()]) : QString(); }

std::optional<drawing::Paper> PagesDialog::paper() const {
    return m_paper && m_paper->currentIndex() > 0 ? std::optional(static_cast<drawing::Paper>(m_paper->currentData().toInt())) : std::nullopt;
}

bool PagesDialog::fitted() const { return m_size && m_size->currentIndex() == 0; }

void PagesDialog::choose(const QString& pages, bool color) {
    m_range->setText(pages);
    m_some->setChecked(true);
    m_color->setCurrentIndex(color ? 1 : 0);
    refresh();
}

void PagesDialog::setPaper(int index) { m_paper->setCurrentIndex(index); }

void PagesDialog::look(int page) {
    m_shown = page;
    refresh();
}

void PagesDialog::refresh() {
    QString problem;
    const QList<int> all = pages(&problem);
    m_ok->setEnabled(!all.isEmpty());
    if (!all.isEmpty() && !all.contains(m_shown)) {
        m_shown = all.front();
    }
    const qsizetype at = all.indexOf(m_shown);
    m_back->setEnabled(at > 0);
    m_next->setEnabled(at >= 0 && at + 1 < all.size());
    const drawing::SheetSet shown = board::sheetsFor(m_design, m_title, {{m_shown}, m_color->currentIndex() == 1});
    const drawing::Display sheet = shown.sheet(0);
    QSizeF onto(sheet.width, sheet.height);
    if (const auto chosen = paper()) {
        onto = lyingFlat(*chosen);
        if (sheet.width < sheet.height) {
            onto.transpose();
        }
    }
    m_preview->present(sheet, onto, fitted(), shown.color);
    const QString name = m_design.circuit.pages.at(m_shown).name, number = tr("Page %1").arg(m_shown + 1);
    m_name->setText(name == number ? number : tr("%1: %2").arg(number, name));
    if (all.isEmpty()) {
        m_status->setText(problem);
        return;
    }
    QStringList said;
    const int count = static_cast<int>(all.size());
    if (m_purpose == Purpose::Print) {
        const QString pages = count == 1 ? tr("One page") : tr("%1 pages").arg(count);
        said << (paper() ? tr("%1 on %2.").arg(pages, m_paper->currentText()) : tr("%1 on paper as large as the page.").arg(pages));
        if (!fitsOn(sheet, onto)) {
            const double size = std::min(onto.width() / sheet.width, onto.height() / sheet.height);
            said << (fitted() ? tr("This page is printed at %1 % of its size.").arg(std::lround(100.0 * size))
                              : tr("This page is larger than the paper: its edges are cut off."));
        }
    } else if (format() == QLatin1String("pdf")) {
        said << (count == 1 ? tr("One PDF with this page. Its texts can be searched.")
                            : tr("One PDF with %1 pages. The marks beside signals are links, so are blocks and references. Pages have bookmarks, and texts can be searched.").arg(count));
    } else {
        QStringList names;
        for (const int page : all) {
            names << m_design.circuit.pages.at(page).name;
        }
        const QStringList files = drawing::filesFor(names, m_title + QLatin1Char('.') + format());
        said << (count == 1 ? tr("One file.") : tr("%1 files, one for each page: %2, and so on.").arg(count).arg(QFileInfo(files.front()).fileName()));
    }
    QStringList numbers;
    for (const int page : all) {
        if (!m_off.contains(page)) {
            m_off.insert(page, !board::pagesOffPaper(m_design, {page}).isEmpty());
        }
        if (m_off.value(page)) {
            numbers << QString::number(page + 1);
        }
    }
    if (!numbers.isEmpty()) {
        said << tr("Something is drawn over the edge of the paper and cut off there. Pages: %1.").arg(numbers.join(QStringLiteral(", ")));
    }
    m_status->setText(said.join(QStringLiteral("\n\n")));
}

void PagesDialog::remember() const {
    Settings& s = Settings::global();
    s.set("board.pagesInColour", m_color->currentIndex() == 1);
    if (m_format) {
        s.set("export.lastPageFormat", format().toStdString());
    }
    if (m_paper) {
        s.set("board.printPaper", paper() ? m_paper->currentText().toStdString() : std::string());
        s.set("board.printTrueSize", !fitted());
    }
}

} // namespace bl::ui
