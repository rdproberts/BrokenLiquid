#include "ui/Controller.h"

#include "core/Settings.h"
#include "render/ControllerInput.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/SheetView.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include <spdlog/spdlog.h>

#include <bit>

namespace bl::ui {
namespace {

// Advance in small, equal intervals. A slow paint can combine several steps
// without changing the path when zoom and rotation happen together.
class Navigation : public QObject {
public:
    Navigation(QWidget* owner, CommandRegistry& commands, QAction* search,
               std::function<DocumentView*()> active)
        : QObject(owner), m_owner(owner), m_commands(commands), m_search(search),
          m_active(std::move(active)) {
        m_timer.setTimerType(Qt::PreciseTimer);
        connect(&m_timer, &QTimer::timeout, this, [this] { advance(); });
        connect(qApp, &QApplication::applicationStateChanged, this, [this] { stop(); });
        connect(qApp, &QApplication::focusWindowChanged, this, [this] {
            if (!ready()) stop();
        });
        render::listenForController(this, owner->winId(), [this](const auto& state) { input(state); });
    }

private:
    bool ready() const {
        return m_owner->isActiveWindow() && !QApplication::activeModalWidget();
    }

    void stop() {
        m_timer.stop();
        m_view = nullptr;
        m_axes = {};
        m_buttons = 0;
    }

    void input(const sixaxis::State& state) {
        if (!ready()) {
            stop();
            return;
        }
        if (m_timer.isActive()) advance();
        if (!m_timer.isActive()) m_options = sixaxis::Options::read(Settings::global());
        auto pressed = state.buttons & ~m_buttons;
        m_buttons = state.buttons;
        while (pressed) {
            const auto& id = m_options.buttons[std::countr_zero(pressed)];
            pressed &= pressed - 1;
            if (id.empty()) continue;
            auto* action = id == "search" ? m_search : m_commands.action(QString::fromStdString(id));
            if (action && action->isEnabled()) QMetaObject::invokeMethod(action, "trigger", Qt::QueuedConnection);
        }
        auto* view = m_active();
        m_axes = state.axes;
        if (!view || sixaxis::motion(m_axes, m_options, 1, view->sheets() != nullptr) == sixaxis::Motion{}) {
            m_timer.stop();
            return;
        }
        if (!m_timer.isActive()) {
            m_first = true;
            m_view = view;
            m_elapsed.start();
            m_remainder = 0;
            m_timer.start(8);
        }
    }

    void advance() {
        if (!ready() || !m_view || m_view != m_active()) {
            stop();
            return;
        }
        constexpr double interval = 1. / 120;
        m_remainder += std::min(.1, m_elapsed.nsecsElapsed() * 1e-9);
        m_elapsed.restart();
        while (m_remainder >= interval) {
            m_remainder -= interval;
            auto* sheet = m_view->sheets();
            const auto delta = sixaxis::motion(m_axes, m_options, interval, sheet != nullptr);
            if (sheet) sheet->navigate(delta, m_first);
            else if (auto* viewer = m_view->viewer()) viewer->navigate(delta, m_first);
            m_first = false;
        }
    }

    QWidget* m_owner;
    CommandRegistry& m_commands;
    QAction* m_search;
    std::function<DocumentView*()> m_active;
    QPointer<DocumentView> m_view;
    QTimer m_timer;
    QElapsedTimer m_elapsed;
    double m_remainder = 0;
    bool m_first = true;
    sixaxis::Options m_options;
    sixaxis::Axes m_axes{};
    std::uint32_t m_buttons = 0;
};

} // namespace

void startController(QWidget* parent, CommandRegistry& commands, QAction* search,
                     std::function<DocumentView*()> active) {
    new Navigation(parent, commands, search, std::move(active));
}

ControllerPage::ControllerPage(QWidget* parent) : QWidget(parent) {
    auto* tabs = new QTabWidget;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(tabs);
    auto* general = new QWidget;
    tabs->addTab(general, tr("Motion"));
    auto* form = new QFormLayout(general);
    const auto percent = [](int low, int high) {
        auto* box = new QDoubleSpinBox;
        box->setRange(low, high);
        box->setDecimals(1);
        box->setSingleStep(1);
        box->setSuffix(QStringLiteral(" %"));
        return box;
    };
    form->addRow(tr("Sensitivity"), m_speed = percent(10, 500));
    form->addRow(tr("Dead zone"), m_deadZone = percent(0, 90));
    form->addRow(m_dominant = new QCheckBox(tr("Dominant axis only")));
    form->addRow(m_translation = new QCheckBox(tr("Lock translation and zoom")));
    form->addRow(m_rotation = new QCheckBox(tr("Lock rotation")));

    auto* axes = new QWidget;
    tabs->addTab(axes, tr("Axes"));
    auto* grid = new QGridLayout(axes);
    const QString labels[] = {tr("Pan X"), tr("Pan Y"), tr("Zoom Z"), tr("Pitch X"), tr("Yaw Y"), tr("Roll Z")};
    for (int i = 0; i < 6; ++i) {
        grid->addWidget(new QLabel(labels[i]), i, 0);
        grid->addWidget(m_gains[i] = percent(0, 500), i, 1);
        grid->addWidget(m_invert[i] = new QCheckBox(tr("Invert")), i, 2);
    }
    grid->setRowStretch(6, 1);

    auto* area = new QScrollArea;
    auto* buttons = new QWidget;
    auto* rows = new QFormLayout(buttons);
    for (int i = 0; i < int(m_buttons.size()); ++i) {
        auto* box = m_buttons[i] = new QComboBox;
        box->addItem(tr("Unassigned"), QStringLiteral(""));
        box->addItem(tr("Zoom to Fit"), "view.fit");
        box->addItem(tr("Command search"), "search");
        box->addItem(tr("Front"), "view.front");
        box->addItem(tr("Back"), "view.back");
        box->addItem(tr("Left"), "view.left");
        box->addItem(tr("Right"), "view.right");
        box->addItem(tr("Top"), "view.top");
        box->addItem(tr("Bottom"), "view.bottom");
        box->addItem(tr("Isometric"), "view.isometric");
        box->addItem(tr("Dimetric"), "view.dimetric");
        box->addItem(tr("Trimetric"), "view.trimetric");
        box->addItem(tr("Normal To"), "view.normalTo");
        rows->addRow(tr("Button %1").arg(i + 1), box);
    }
    area->setWidget(buttons);
    area->setWidgetResizable(true);
    tabs->addTab(area, tr("Buttons"));
}

void ControllerPage::load(const sixaxis::Options& s) {
    m_speed->setValue(s.sensitivity * 100);
    m_deadZone->setValue(s.deadZone * 100);
    m_dominant->setChecked(s.dominant);
    m_translation->setChecked(s.lockTranslation);
    m_rotation->setChecked(s.lockRotation);
    for (size_t i = 0; i < m_gains.size(); ++i) {
        m_gains[i]->setValue(s.gain[i] * 100);
        m_invert[i]->setChecked(s.invert[i]);
    }
    for (size_t i = 0; i < m_buttons.size(); ++i) {
        m_buttons[i]->setCurrentIndex(m_buttons[i]->findData(QString::fromStdString(s.buttons[i])));
    }
}

sixaxis::Options ControllerPage::options() const {
    sixaxis::Options s;
    s.sensitivity = m_speed->value() / 100;
    s.deadZone = m_deadZone->value() / 100;
    s.dominant = m_dominant->isChecked();
    s.lockTranslation = m_translation->isChecked();
    s.lockRotation = m_rotation->isChecked();
    for (size_t i = 0; i < m_gains.size(); ++i) {
        s.gain[i] = m_gains[i]->value() / 100;
        s.invert[i] = m_invert[i]->isChecked();
    }
    for (size_t i = 0; i < m_buttons.size(); ++i) {
        s.buttons[i] = m_buttons[i]->currentData().toString().toStdString();
    }
    return s;
}

void demoController(QWidget* parent) {
    auto* dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QObject::tr("3D Mouse"));
    auto* page = new ControllerPage(dialog);
    (new QVBoxLayout(dialog))->addWidget(page);
    sixaxis::Options settings;
    settings.invert[2] = true;
    settings.sensitivity = 1.25;
    page->load(settings);
    dialog->show();
    const auto read = page->options();
    spdlog::info("part-controller: {} axes, {} buttons, sensitivity {}, zoom inverted {}",
                 read.gain.size(), read.buttons.size(), read.sensitivity, read.invert[2]);
}

} // namespace bl::ui
