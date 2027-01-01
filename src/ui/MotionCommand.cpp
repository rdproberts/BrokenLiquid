#include "ui/MotionCommand.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/Interference.h"
#include "ui/electrical/CablePanel.h"
#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace bl::ui {
using namespace assembly;

class MotionGraph : public QWidget {
public:
    std::vector<double> times, values;
    int frame = 0;

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), palette().base());
        p.setPen(palette().text().color());
        if (values.empty()) {
            p.drawText(rect(), Qt::AlignCenter, tr("Record to see a plot"));
            return;
        }
        const QRectF area = QRectF(rect()).adjusted(8, 24, -8, -25);
        const auto [lo, hi] = std::minmax_element(values.begin(), values.end());
        QPolygonF line;
        for (size_t i = 0; i < values.size(); ++i) {
            const double x = times[i] / std::max(times.back(), 1e-9);
            const double y = *hi == *lo ? 0.5 : (values[i] - *lo) / (*hi - *lo);
            line << QPointF(area.left() + x * area.width(), area.bottom() - y * area.height());
        }
        p.drawText(6, 16, tr("%1 to %2").arg(*lo, 0, 'g', 5).arg(*hi, 0, 'g', 5));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(palette().mid(), 1));
        p.drawLine(area.bottomLeft(), area.bottomRight());
        p.setPen(QPen(palette().highlight(), 2));
        p.drawPolyline(line);
        if (frame >= 0 && frame < line.size()) {
            p.drawEllipse(line[frame], 4, 4);
            p.setPen(palette().text().color());
            p.drawText(6, height() - 6, tr("%1 s    %2").arg(times[frame], 0, 'f', 3).arg(values[frame], 0, 'g', 6));
        }
    }
};

void MotionCommand::start() {
    auto* view = m_host.activeView();
    m_previous = view->viewer()->input();
    view->viewer()->setInput(nullptr);
    timeline();
    const auto& studies = view->assembly()->model().studies;
    load(studies.empty() ? QUuid() : studies.front().id);
}

void MotionCommand::cancel() {
    m_timer.stop();
    m_bar->hide();
    m_bar->deleteLater();
    if (auto* view = m_host.activeView()) {
        view->viewer()->setInput(m_previous);
        view->showAssembly(view->assembly()->model());
    }
}

void MotionCommand::load(const QUuid& id) {
    play(false);
    auto* view = m_host.activeView();
    auto* doc = view->assembly();
    const auto& model = doc->model();
    const auto* saved = studyOf(model, id);
    m_study = saved ? *saved : MotionStudy{};
    if (!saved) {
        for (size_t n = model.studies.size() + 1; m_study.name.isEmpty() || studyNameTaken(model, m_study.id, m_study.name); ++n) {
            m_study.name = tr("Study %1").arg(n);
        }
    }
    auto& panel = m_host.panel();
    m_cables = nullptr;
    m_scrub->marks.clear();
    panel.clearContent();
    auto* group = panel.addGroup(tr("Study"));
    auto* choose = new QComboBox;
    choose->setAccessibleName(tr("Study"));
    choose->addItem(tr("New study"));
    for (const auto& s : model.studies) {
        choose->addItem(s.name, s.id);
        if (s.id == id) {
            choose->setCurrentIndex(choose->count() - 1);
        }
    }
    group->addRow({}, choose);
    connect(choose, &QComboBox::activated, this, [this, choose](int i) { load(choose->itemData(i).toUuid()); });
    m_name = new QLineEdit(m_study.name);
    group->addRow(tr("Name"), m_name);
    m_seconds = new QDoubleSpinBox;
    m_seconds->setDecimals(6);
    m_seconds->setRange(.001, 100000);
    m_seconds->setValue(m_study.seconds);
    group->addRow(tr("Seconds"), m_seconds);
    m_rate = new QSpinBox;
    m_rate->setRange(1, 1000);
    m_rate->setValue(m_study.fps);
    group->addRow(tr("Frames/s"), m_rate);
    auto button = [this](PanelGroup* group, const QString& text, auto action) {
        auto* b = new QPushButton(text);
        group->addRow({}, b);
        connect(b, &QPushButton::clicked, this, action);
    };
    if (saved) {
        button(group, tr("Delete study"), [this, doc] {
            doc->transact(tr("Delete Motion Study"), [&](AssemblyModel& m) {
                return std::erase_if(m.studies, [&](const auto& s) { return s.id == m_study.id; }) > 0;
            });
            load({});
        });
    }

    auto* motors = panel.addGroup(tr("Motors"));
    m_motors = new QListWidget;
    m_motors->setAccessibleName(tr("Motors"));
    m_motors->setFixedHeight(70);
    motors->addRow({}, m_motors);
    showMotors();
    button(motors, tr("Add motor"), [this] { editMotor(-1); });
    button(motors, tr("Edit selected motor"), [this] { editMotor(m_motors->currentRow()); });
    button(motors, tr("Remove selected motor"), [this] {
        if (const int i = m_motors->currentRow(); i >= 0) {
            m_study.motors.erase(m_study.motors.begin() + i);
            showMotors();
        }
    });
    motors->addText(tr("Stop at contact between checked components"));
    m_solids = new QListWidget;
    m_solids->setAccessibleName(tr("Stop at contact between checked components"));
    m_solids->setFixedHeight(84);
    motors->addRow({}, m_solids);
    for (const auto& c : model.components) {
        if (!c.suppressed && c.part) {
            auto* item = new QListWidgetItem(c.name, m_solids);
            item->setData(Qt::UserRole, c.id);
            const auto& ids = m_study.solids;
            item->setCheckState(std::find(ids.begin(), ids.end(), c.id) == ids.end() ? Qt::Unchecked : Qt::Checked);
        }
    }
    button(motors, tr("Record and save"), [this] { record(); });

    if (m_study.result && !m_study.result->frames.empty() && hasHarness(model)) {
        m_cables = new CablePanel(m_scrub, [this](int i) { play(false); showFrame(i); },
            [doc] { return doc->committed(); }, m_study.result, m_host.units());
        panel.addGroup(tr("Cables · estimate"))->addRow({}, m_cables);
    }
    auto* chart = panel.addGroup(tr("Recorded results"));
    m_source = new QComboBox;
    m_other = new QComboBox;
    m_other->addItem(tr("World"));
    for (const auto& c : model.components) {
        m_source->addItem(c.name, c.id);
        m_other->addItem(c.name, c.id);
    }
    chart->addRow(tr("Component"), m_source);
    m_quantity = chart->addChoice(tr("Plot"), {tr("X (mm)"), tr("Y (mm)"), tr("Z (mm)"),
                                    tr("Turn (°)"), tr("Speed (mm/s)"), tr("Distance (mm)")});
    m_axis = chart->addChoice(tr("Axis"), {tr("X"), tr("Y"), tr("Z")}, 2);
    m_from = new QLineEdit(QStringLiteral("0, 0, 0"));
    m_to = new QLineEdit(QStringLiteral("0, 0, 0"));
    chart->addRow(tr("Point (mm)"), m_from);
    chart->addRow(tr("Measure to"), m_other);
    chart->addRow(tr("Point (mm)"), m_to);
    m_graph = new MotionGraph;
    m_graph->setMinimumHeight(145);
    chart->addRow({}, m_graph);
    for (auto* field : {m_source, m_quantity, m_other, m_axis}) {
        connect(field, &QComboBox::currentIndexChanged, this, [this] { plot(); });
    }
    for (auto* field : {m_from, m_to}) {
        connect(field, &QLineEdit::editingFinished, this, [this] { plot(); });
    }
    const auto& result = m_study.result;
    const int n = result ? int(result->frames.size()) : 0;
    m_bar->setEnabled(n > 0);
    m_scrub->setRange(0, std::max(0, n - 1));
    m_time->clear();
    plot();
    view->showAssembly(model);
    if (n) {
        button(chart, tr("Export CSV"), [this] {
            const auto file = QFileDialog::getSaveFileName(m_bar, tr("Motion results"), {}, tr("CSV (*.csv)"));
            QString error;
            if (!file.isEmpty() && !exportMotionCsv(m_host.activeView()->assembly()->committed(), *m_study.result, file, &error)) {
                m_host.panel().setMessage(error);
            }
        });
        button(chart, tr("Export PNG frames"), [this] { exportFrames(); });
        showFrame(0);
    }
    showOutcome();
}

// How the recording went, and whether it still shows the assembly as it is.
void MotionCommand::showOutcome() {
    const auto& result = m_study.result;
    if (!result) {
        m_host.panel().setMessage(tr("Add a motor and record the study."));
        return;
    }
    QStringList say{result->stopped, result->notes};
    if (outOfDate(m_host.activeView()->assembly()->committed(), *result)) {
        say.prepend(tr("The assembly has changed since this was recorded. Record it again."));
    }
    say.removeAll(QString());
    m_host.panel().setMessage(say.join(QLatin1Char('\n')));
}

void MotionCommand::showMotors() {
    const auto& model = m_host.activeView()->assembly()->model();
    m_motors->clear();
    for (const auto& motor : m_study.motors) {
        const auto* mate = model.mate(motor.mate);
        m_motors->addItem(mate ? mate->name : tr("Missing mate"));
    }
    m_motors->setCurrentRow(0);
}

void MotionCommand::editMotor(int index) {
    const auto& model = m_host.activeView()->assembly()->model();
    QDialog dialog(m_bar);
    dialog.setWindowTitle(tr("Motor"));
    auto* form = new QFormLayout(&dialog);
    auto* mate = new QComboBox;
    const auto old = index < 0 ? Motor{} : m_study.motors.at(index);
    for (const auto& m : model.mates) {
        if (m.type == MateType::Distance || m.type == MateType::Angle ||
            m.type == MateType::Concentric || m.type == MateType::Hinge) {
            mate->addItem(m.name + (m.type == MateType::Distance ? tr(" (mm)") : tr(" (°)")), m.id);
            if (m.id == old.mate) {
                mate->setCurrentIndex(mate->count() - 1);
            }
        }
    }
    if (mate->count() == 0) {
        m_host.panel().setMessage(tr("Add a distance, angle, concentric or hinge mate first."));
        return;
    }
    form->addRow(tr("Drive"), mate);
    auto* law = new QComboBox;
    law->addItems({tr("Constant speed"), tr("Linear table"), tr("Smooth table"), tr("Expression")});
    law->setCurrentIndex(!old.expression.isEmpty() ? 3 : old.keys.empty() ? 0 : old.smooth ? 2 : 1);
    form->addRow(tr("Motion"), law);
    auto* start = new QDoubleSpinBox;
    auto* speed = new QDoubleSpinBox;
    for (auto* field : {start, speed}) {
        field->setDecimals(6);
        field->setRange(-1e8, 1e8);
    }
    const auto defaults = [mate, &model, start, speed] {
        const auto* m = model.mate(mate->currentData().toUuid());
        if (m) {
            start->setValue(m->type == MateType::Angle || m->type == MateType::Distance ? m->value : 0);
            speed->setValue(m->type == MateType::Distance ? 10 : 60);
        }
    };
    if (index < 0) {
        defaults();
    } else {
        start->setValue(old.start);
        speed->setValue(old.speed);
    }
    connect(mate, &QComboBox::activated, &dialog, defaults);
    form->addRow(tr("Start"), start);
    form->addRow(tr("Per second"), speed);
    auto* keys = new QPlainTextEdit;
    keys->setPlaceholderText(tr("One time and value per line\n0, 0\n1, 90"));
    for (auto [t, v] : old.keys) {
        keys->appendPlainText(QStringLiteral("%1, %2").arg(t, 0, 'g', 16).arg(v, 0, 'g', 16));
    }
    form->addRow(tr("Seconds, value"), keys);
    auto* formula = new QLineEdit(old.expression);
    formula->setPlaceholderText(QStringLiteral("90 * t"));
    form->addRow(tr("t in seconds"), formula);
    const auto fields = [=] {
        const int i = law->currentIndex();
        form->setRowVisible(start, i == 0);
        form->setRowVisible(speed, i == 0);
        form->setRowVisible(keys, i == 1 || i == 2);
        form->setRowVisible(formula, i == 3);
    };
    connect(law, &QComboBox::currentIndexChanged, &dialog, fields);
    fields();
    auto* problem = new QLabel;
    problem->setWordWrap(true);
    form->addRow(problem);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        Motor motor;
        motor.mate = mate->currentData().toUuid();
        const int mode = law->currentIndex();
        if (mode == 0) {
            motor.start = start->value();
            motor.speed = speed->value();
        } else if (mode == 3) {
            motor.expression = formula->text().trimmed();
            if (motor.expression.isEmpty()) {
                problem->setText(tr("Enter an expression in t."));
                return;
            }
        } else {
            motor.smooth = mode == 2;
            for (const auto& line : keys->toPlainText().trimmed().split('\n')) {
                const auto pair = line.split(',');
                bool a, b;
                const double t = pair.value(0).toDouble(&a);
                const double v = pair.value(1).toDouble(&b);
                if (!a || !b || pair.size() != 2) {
                    problem->setText(tr("Enter seconds and a value separated by a comma on each line."));
                    return;
                }
                motor.keys.emplace_back(t, v);
            }
        }
        if (auto why = motorError(model, motor); !why.isEmpty()) {
            problem->setText(why);
            return;
        }
        if (index < 0) {
            m_study.motors.push_back(motor);
        } else {
            m_study.motors[index] = motor;
        }
        showMotors();
        dialog.accept();
    });
    dialog.exec();
}

void MotionCommand::record() {
    play(false);
    auto* doc = m_host.activeView()->assembly();
    auto study = m_study;
    study.name = m_name->text().trimmed();
    if (const auto* saved = studyOf(doc->model(), study.id); (!saved || saved->name != study.name) && studyNameTaken(doc->model(), study.id, study.name)) {
        m_host.panel().setMessage(tr("There is a study called %1 already. Give this one another name.").arg(study.name));
        return;
    }
    study.seconds = m_seconds->value();
    // Keep a saved interval such as 359/60 exact if the field was left alone.
    if (std::abs(study.seconds - m_study.seconds) < 5.1e-7) {
        study.seconds = m_study.seconds;
    }
    study.fps = m_rate->value();
    study.solids.clear();
    for (int i = 0; i < m_solids->count(); ++i) {
        const auto* item = m_solids->item(i);
        if (item->checkState() == Qt::Checked) {
            study.solids.push_back(item->data(Qt::UserRole).toUuid());
        }
    }
    if (study.solids.size() == 1) {
        m_host.panel().setMessage(tr("Contact is between two components or more: check another one."));
        return;
    }
    QProgressDialog progress(tr("Recording motion…"), tr("Cancel"), 0, 100, m_bar);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(800);
    const auto initial = doc->model();
    study.result = recordMotion(initial, study, [&](int i, int n) {
        progress.setValue(int(100. * i / n));
        return !progress.wasCanceled();
    });
    if (progress.wasCanceled()) {
        return;
    }
    progress.close();
    if (study.result->frames.empty()) {
        m_host.panel().setMessage(study.result->stopped);
        return;
    }
    doc->transact(tr("Record Motion"), [&](AssemblyModel& m) {
        for (auto& s : m.studies) {
            if (s.id == study.id) {
                s = study;
                return true;
            }
        }
        m.studies.push_back(study);
        return true;
    });
    load(study.id);
}

void MotionCommand::timeline() {
    auto* view = m_host.activeView();
    m_bar = new QWidget(view);
    m_bar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed); // one row: the model gets the rest
    view->layout()->addWidget(m_bar);
    auto* row = new QHBoxLayout(m_bar);
    row->setContentsMargins(6, 2, 6, 4);
    const auto button = [&](const QString& text, auto action) {
        auto* b = new QPushButton(text);
        row->addWidget(b);
        connect(b, &QPushButton::clicked, this, action);
    };
    button(tr("Previous"), [this] { play(false); showFrame(m_scrub->value() - 1); });
    button(tr("Play"), [this] { play(true); });
    button(tr("Pause"), [this] { play(false); });
    button(tr("Next"), [this] { play(false); showFrame(m_scrub->value() + 1); });
    m_scrub = new MotionTime;
    m_scrub->setAccessibleName(tr("Time"));
    row->addWidget(m_scrub, 1);
    m_time = new QLabel;
    m_time->setMinimumWidth(125);
    row->addWidget(m_time);
    m_loop = new QCheckBox(tr("Loop"));
    row->addWidget(m_loop);
    m_speed = new QComboBox;
    m_speed->setAccessibleName(tr("Speed"));
    for (double speed : {0.25, 0.5, 1., 2., 4.}) {
        m_speed->addItem(tr("%1×").arg(speed), speed);
    }
    m_speed->setCurrentIndex(2);
    row->addWidget(m_speed);
    connect(m_scrub, &QSlider::sliderPressed, this, [this] { play(false); });
    connect(m_scrub, &QSlider::valueChanged, this, &MotionCommand::showFrame);
    connect(m_speed, &QComboBox::activated, this, [this] { play(m_timer.isActive()); });
    connect(&m_timer, &QTimer::timeout, this, [this] {
        const int next = m_scrub->value() + 1;
        if (next > m_scrub->maximum() && !m_loop->isChecked()) {
            play(false);
        } else {
            showFrame(next > m_scrub->maximum() ? 0 : next);
        }
    });
}

void MotionCommand::play(bool on) {
    m_timer.stop();
    if (on && m_study.result && m_study.fps > 0) {
        if (m_scrub->value() == m_scrub->maximum()) {
            showFrame(0);
        }
        m_timer.start(std::max(1, qRound(1000. / m_study.fps / m_speed->currentData().toDouble())));
    }
}

void MotionCommand::showFrame(int index) {
    const auto& recording = m_study.result;
    if (!recording || index < 0 || index >= int(recording->frames.size())) {
        return;
    }
    auto* view = m_host.activeView();
    auto model = view->assembly()->model();
    try {
        if (!(m_cables ? showMovingCables(model, *recording, index) : restoreFrame(model, *recording, index))) {
            play(false);
            m_host.panel().setMessage(tr("The components have changed. Record this study again."));
            return;
        }
    } catch (const std::exception& e) {
        play(false);
        m_host.panel().setMessage(QString::fromUtf8(e.what()));
        return;
    }
    if (m_cables) m_cables->frame(index);
    view->showAssembly(model);
    QSignalBlocker guard(m_scrub);
    m_scrub->setValue(index);
    const auto& frame = recording->frames[index];
    m_time->setText(tr("%1  ·  %2 s%3").arg(index).arg(frame.time, 0, 'f', 3)
                        .arg(frame.contact ? tr("  Contact") : QString()) +
                    (m_cables ? tr("  ·  Cable estimate") : QString()));
    m_graph->frame = index;
    m_graph->update();
}

void MotionCommand::plot() {
    MotionPlot spec;
    spec.component = m_source->currentData().toUuid();
    spec.other = m_other->currentData().toUuid();
    spec.quantity = MotionQuantity(m_quantity->currentIndex());
    spec.axis = m_axis->currentIndex();
    const bool distance = spec.quantity == MotionQuantity::Distance;
    m_other->setEnabled(distance);
    m_to->setEnabled(distance);
    m_axis->setEnabled(spec.quantity == MotionQuantity::Angle);
    m_from->setEnabled(spec.quantity != MotionQuantity::Angle);
    if (!m_study.result) {
        return;
    }
    const auto read = [](QLineEdit* field, gp_Pnt& p) {
        const auto xyz = field->text().split(',');
        for (int i = 0; i < 3; ++i) {
            bool ok;
            const double n = xyz.value(i).toDouble(&ok);
            if (!ok || !std::isfinite(n) || xyz.size() != 3) {
                return false;
            }
            p.SetCoord(i + 1, n);
        }
        return true;
    };
    if ((m_from->isEnabled() && !read(m_from, spec.point)) || (distance && !read(m_to, spec.otherPoint))) {
        m_host.panel().setMessage(tr("Enter three coordinates in mm, separated by commas."));
        return;
    }
    m_graph->times.clear();
    for (const auto& frame : m_study.result->frames) {
        m_graph->times.push_back(frame.time);
    }
    m_graph->values = motionValues(*m_study.result, spec);
    m_graph->update();
    showOutcome();
}

void MotionCommand::exportFrames() {
    play(false);
    const auto folder = QFileDialog::getExistingDirectory(m_bar, tr("Choose a folder for the PNG frames"));
    if (folder.isEmpty()) {
        return;
    }
    QDir dir(folder);
    const int count = int(m_study.result->frames.size());
    const auto path = [&](int i) {
        return dir.filePath(QStringLiteral("frame-%1.png").arg(i, 6, 10, QLatin1Char('0')));
    };
    for (int i = 0; i < count; ++i) {
        if (QFile::exists(path(i))) {
            m_host.panel().setMessage(tr("That folder already contains frame images. Choose another folder."));
            return;
        }
    }
    const int was = m_scrub->value();
    auto* view = m_host.activeView();
    auto model = view->assembly()->model();
    if (!restoreFrame(model, *m_study.result, 0)) {
        m_host.panel().setMessage(tr("Record this study again before exporting changed components."));
        return;
    }
    QProgressDialog progress(tr("Saving frames…"), tr("Cancel"), 0, count, m_bar);
    progress.setWindowModality(Qt::WindowModal);
    for (int i = 0; i < count; ++i) {
        progress.setValue(i);
        if (progress.wasCanceled()) {
            break;
        }
        showFrame(i);
        if (!view->viewer()->grabFramebuffer().save(path(i))) {
            m_host.panel().setMessage(tr("Could not save %1. Check the view and output folder.").arg(path(i)));
            break;
        }
    }
    showFrame(was);
}

} // namespace bl::ui
