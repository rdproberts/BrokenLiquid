#include "ui/TutorialPanel.h"

#include "ui/Icons.h"
#include "ui/KeyNames.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

TutorialPanel::TutorialPanel(QWidget* parent)
    : QWidget(parent), m_title(new QLabel(this)), m_progress(new QProgressBar(this)), m_stepTitle(new QLabel(this)),
      m_text(new QLabel(this)), m_tick(new QLabel(this)), m_back(new QPushButton(tr("Back"), this)),
      m_next(new QPushButton(this)), m_advance(new QTimer(this)) {
    setObjectName(QStringLiteral("TutorialPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(8);

    auto* head = new QHBoxLayout();
    m_title->setObjectName(QStringLiteral("PanelTitle"));
    auto* close = new QToolButton(this);
    close->setIcon(icon(QStringLiteral("close")));
    close->setAutoRaise(true);
    close->setToolTip(tr("Close the tutorial"));
    close->setAccessibleName(tr("Close the tutorial"));
    connect(close, &QToolButton::clicked, this, &TutorialPanel::closeRequested);
    head->addWidget(m_title, 1);
    head->addWidget(close);
    layout->addLayout(head);

    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    layout->addWidget(m_progress);

    m_stepTitle->setWordWrap(true);
    m_stepTitle->setTextFormat(Qt::RichText);
    layout->addWidget(m_stepTitle);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_text->setWordWrap(true);
    m_text->setTextFormat(Qt::MarkdownText);
    m_text->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_text->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(m_text, &QLabel::linkActivated, this, [this](const QString& link) {
        const QUrl url(link);
        if (url.scheme() == QLatin1String("command")) {
            emit commandRequested(url.path());
        }
    });
    scroll->setWidget(m_text);
    layout->addWidget(scroll, 1);

    m_tick->setObjectName(QStringLiteral("TutorialTick"));
    layout->addWidget(m_tick);
    auto* buttons = new QHBoxLayout();
    buttons->addWidget(m_back);
    buttons->addStretch(1);
    buttons->addWidget(m_next);
    layout->addLayout(buttons);
    connect(m_back, &QPushButton::clicked, this, [this] {
        show(m_step - 1);
        m_ticked = true; // it has been done: stays until Next
        m_next->setText(tr("Next"));
    });
    connect(m_next, &QPushButton::clicked, this, [this] {
        if (atEnd()) {
            emit closeRequested();
        } else {
            show(m_step + 1);
        }
    });

    m_advance->setSingleShot(true);
    m_advance->setInterval(900); // long enough to see the tick
    connect(m_advance, &QTimer::timeout, this, &TutorialPanel::advance);
}

void TutorialPanel::advance() { show(m_step + 1); }

void TutorialPanel::start(Tutorial tutorial) {
    m_tutorial = std::move(tutorial);
    m_title->setText(m_tutorial.title);
    m_progress->setRange(0, static_cast<int>(m_tutorial.steps.size()));
    show(0);
}

void TutorialPanel::show(int step) {
    m_advance->stop();
    const int count = static_cast<int>(m_tutorial.steps.size());
    m_step = std::clamp(step, 0, count);
    m_ticked = false;
    m_tick->clear();
    m_progress->setValue(m_step);
    m_back->setEnabled(m_step > 0);
    if (atEnd()) {
        m_stepTitle->setText(QStringLiteral("<b>%1</b>").arg(tr("Well done!")));
        m_text->setText(tr("That was the whole tutorial. Find the others on the Home screen and in **Help > Tutorials**. "
                           "[Getting Started](command:help.basics) has more to read."));
        m_next->setText(tr("Close"));
        emit finished(m_tutorial.id);
        return;
    }
    const TutorialStep& s = m_tutorial.steps[static_cast<size_t>(m_step)];
    m_stepTitle->setText(QStringLiteral("<b>%1. %2</b>").arg(m_step + 1).arg(s.title.toHtmlEscaped()));
    m_text->setText(keyNames(s.text));
    m_next->setText(s.done ? tr("Skip") : tr("Next"));
    QTimer::singleShot(0, this, &TutorialPanel::check); // it may have been done already
}

void TutorialPanel::check() {
    if (m_ticked || atEnd()) {
        return;
    }
    const TutorialStep& s = m_tutorial.steps[static_cast<size_t>(m_step)];
    if (s.done && s.done()) {
        m_ticked = true;
        m_tick->setText(tr("✔ Done"));
        m_progress->setValue(m_step + 1);
        m_advance->start();
    }
}

} // namespace bl::ui
