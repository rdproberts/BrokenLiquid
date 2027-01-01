#include "ui/electrical/CablePanel.h"

#include "assembly/Interference.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyleOptionSlider>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <limits>

namespace bl::ui {
using namespace assembly;
namespace {
const QColor kBad(218, 93, 46);
}

void MotionTime::paintEvent(QPaintEvent* event) {
    QSlider::paintEvent(event);
    if (marks.empty())
        return;
    QStyleOptionSlider opt;
    initStyleOption(&opt);
    const int handle = style()->pixelMetric(QStyle::PM_SliderLength, &opt, this);
    QPainter p(this);
    p.setPen(QPen(kBad, 2));
    for (int tick : marks) {
        const int x = handle / 2 + QStyle::sliderPositionFromValue(minimum(), maximum(), tick,
                                                                   width() - handle, opt.upsideDown);
        p.drawLine(x, height() - 5, x, height() - 1);
    }
}

// Two curves over time, one above the other, what is too little in orange.
class CableGraph final : public QWidget {
public:
    const MovingCable* cable = nullptr;
    int index = 0;
    std::function<QString(double)> length;

    void paintEvent(QPaintEvent*) override {
        if (!cable)
            return;
        const auto& series = cable->samples;
        const auto& now = series.at(index);
        double least = std::numeric_limits<double>::infinity(), most = 0;
        for (const auto& s : series) {
            least = std::min(least, s.slack);
            most = std::max(most, s.slack);
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        curve(p, 0, tr("Slack  %1").arg(length(now.slack)), std::min(least, 0.), most, 0.,
              [](const CableSample& s) { return s.slack; });
        // What is nearly straight has a radius of metres: the curve ends at four times what matters.
        const double tightest = series.at(cable->tightest).radius;
        const double top = 4 * std::max(cable->limit, std::isfinite(tightest) ? tightest : 0.);
        curve(p, height() / 2, std::isfinite(now.radius) ? tr("Bend radius  %1").arg(length(now.radius)) : tr("Bend radius  straight"),
              0., top, cable->limit, [&](const CableSample& s) { return std::min(s.radius, top); });
    }

private:
    void curve(QPainter& p, int top, const QString& title, double lo, double hi, double limit, auto value) {
        const QRectF box(5, top + 21, width() - 10, height() / 2 - 27);
        const auto& series = cable->samples;
        const double span = std::max(series.back().time, 1e-9);
        const auto at = [&](const CableSample& s) {
            return QPointF(box.left() + s.time / span * box.width(),
                           box.bottom() - box.height() * (value(s) - lo) / std::max(1e-9, hi - lo));
        };
        p.setPen(palette().text().color());
        p.drawText(4, top + 15, title);
        const double line = box.bottom() - box.height() * (limit - lo) / std::max(1e-9, hi - lo);
        p.setPen(QPen(palette().mid(), 1, Qt::DashLine));
        p.drawLine(QPointF(box.left(), line), QPointF(box.right(), line));
        for (size_t i = 1; i < series.size(); ++i) {
            const bool isBad = value(series[i - 1]) < limit - 1e-9 || value(series[i]) < limit - 1e-9;
            p.setPen(QPen(isBad ? QBrush(kBad) : palette().highlight(), 2));
            p.drawLine(at(series[i - 1]), at(series[i]));
        }
        const double x = at(series.at(index)).x();
        p.setPen(palette().text().color());
        p.drawLine(QPointF(x, box.top()), QPointF(x, box.bottom()));
    }
};

CablePanel::CablePanel(MotionTime* time, std::function<void(int)> go, std::function<AssemblyModel()> model,
                       std::shared_ptr<const Recording> recording, Units units)
    : m_time(time), m_units(units) {
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    auto* hits = new QCheckBox(tr("Include clashes with parts"));
    auto* run = new QPushButton(tr("Check Cables"));
    run->setObjectName(QStringLiteral("CheckCables"));
    m_info = new QLabel(tr("Are they long enough, and bent wide enough, at every recorded moment? What a cable does not need "
                           "hangs between its guides: an estimate."));
    m_info->setWordWrap(true);
    m_info->setTextFormat(Qt::PlainText);
    m_which = new QComboBox;
    m_which->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_which->setAccessibleName(tr("Cable"));
    m_graph = new CableGraph;
    m_graph->length = [this](double mm) { return length(mm); };
    m_graph->setMinimumHeight(158);
    m_shortest = new QPushButton;
    m_shortest->setObjectName(QStringLiteral("LeastSlack"));
    m_tightest = new QPushButton;
    m_tightest->setObjectName(QStringLiteral("TightestBend"));
    m_clash = new QPushButton;
    m_current = new QLabel;
    m_current->setTextFormat(Qt::PlainText);
    m_current->setWordWrap(true);
    box->addWidget(hits);
    box->addWidget(run);
    box->addWidget(m_info);
    box->addWidget(m_which);
    box->addWidget(m_graph);
    box->addWidget(m_current);
    for (auto* b : {m_shortest, m_tightest, m_clash}) {
        box->addWidget(b);
        connect(b, &QPushButton::clicked, this, [=] { go(b->property("step").toInt()); });
    }
    connect(m_which, &QComboBox::currentIndexChanged, this, [this] { choose(); });
    connect(run, &QPushButton::clicked, this, [=, this] {
        go(m_index); // stops playing
        check(model(), *recording, hits->isChecked());
    });
    choose();
}

QString CablePanel::length(double mm) const { return QString::fromStdString(units::formatLength(mm, m_units)); }

void CablePanel::check(const AssemblyModel& model, const Recording& recording, bool clashes) {
    QProgressDialog progress(tr("Checking cables…"), tr("Cancel"), 0, int(recording.frames.size()), this);
    progress.setWindowModality(Qt::WindowModal);
    std::vector<MovingCable> result;
    try {
        result = checkCables(model, recording, clashes, [&](int i, int) {
            progress.setValue(i);
            return !progress.wasCanceled();
        });
    } catch (const std::exception& e) {
        m_info->setText(QString::fromUtf8(e.what()));
        return;
    }
    m_graph->cable = nullptr;
    m_result = std::move(result);
    {
        const QSignalBlocker guard(m_which);
        m_which->clear();
        for (const auto& cable : m_result) {
            const bool isBad = std::ranges::any_of(cable.samples, [&](const CableSample& s) {
                return cable.isShort(s) || cable.isTight(s) || !s.clashes.isEmpty();
            });
            m_which->addItem((isBad ? QStringLiteral("! ") : QString()) + cable.name);
        }
    }
    m_others = std::ranges::any_of(model.components, [](const Component& c) { return !c.suppressed && c.assembly && hasHarness(*c.assembly); })
                   ? tr("Cables inside a sub-assembly are checked in a study of that.")
                   : QString();
    if (m_result.empty())
        m_info->setText(m_others.isEmpty() ? tr("There is no cable to check.") : m_others);
    choose();
}

void CablePanel::choose() {
    m_time->marks.clear();
    m_time->update();
    const int i = m_which->currentIndex();
    m_which->setVisible(i >= 0);
    m_graph->setVisible(i >= 0);
    m_current->setVisible(i >= 0);
    m_shortest->setVisible(i >= 0);
    m_tightest->hide();
    m_clash->hide();
    if (i < 0)
        return;
    const auto& cable = m_result.at(i);
    m_graph->cable = &cable;
    m_which->setToolTip(cable.name);
    const auto& slack = cable.samples[cable.shortest];
    const auto& bend = cable.samples[cable.tightest];
    const auto where = [this](gp_Pnt p) {
        const auto value = [this](double mm) { return QString::fromStdString(units::formatLength(mm, m_units, false)); };
        return QStringLiteral("(%1, %2, %3)").arg(value(p.X()), value(p.Y()), value(p.Z()));
    };
    QStringList report{tr("Length between its ends: %1").arg(length(cable.available)),
                       slack.slack < 0 ? tr("Too short by up to %1, near %2").arg(length(-slack.slack), where(slack.at))
                                       : tr("Least slack: %1, near %2").arg(length(slack.slack), where(slack.at))};
    m_shortest->setProperty("step", cable.shortest);
    m_shortest->setText(tr("Go to Least Slack · %1 s").arg(slack.time, 0, 'f', 3));
    if (std::isfinite(bend.radius)) {
        report << tr("Tightest bend: %1, near %2").arg(length(bend.radius), where(bend.bend));
        m_tightest->setProperty("step", cable.tightest);
        m_tightest->setText(tr("Go to Tightest Bend · %1 s").arg(bend.time, 0, 'f', 3));
        m_tightest->show();
    }
    report << (cable.limit <= 0  ? tr("Its data gives no smallest bend.")
               : cable.flexes ? tr("Smallest bend for a cable that moves: %1").arg(length(cable.limit))
                              : tr("It is carried along as it is. Smallest bend: %1").arg(length(cable.limit)));
    if (!m_others.isEmpty())
        report << m_others;
    for (int j = 0; j < int(cable.samples.size()); ++j) {
        const auto& s = cable.samples[j];
        if (cable.isShort(s) || cable.isTight(s) || !s.clashes.empty() || j == cable.shortest ||
            (j == cable.tightest && std::isfinite(bend.radius)))
            m_time->marks.push_back(j);
        if (!s.clashes.empty() && m_clash->isHidden()) {
            m_clash->setProperty("step", j);
            m_clash->setText(tr("Go to First Clash · %1 s").arg(s.time, 0, 'f', 3));
            m_clash->show();
        }
    }
    m_info->setText(report.join('\n'));
    showSample();
}

void CablePanel::frame(int index) {
    m_index = index;
    showSample();
}

void CablePanel::showSample() {
    const auto* cable = m_graph->cable;
    if (!cable || m_index >= int(cable->samples.size()))
        return;
    m_graph->index = m_index;
    m_graph->update();
    const auto& s = cable->samples[m_index];
    QStringList messages;
    if (cable->isShort(s))
        messages << tr("Too short");
    if (cable->isTight(s))
        messages << tr("Bend too tight");
    if (!s.clashes.empty())
        messages << tr("Clash with %1").arg(s.clashes.join(", "));
    m_current->setText(messages.join('\n'));
}
} // namespace bl::ui
