#include "ui/ThinGroup.h"

#include "doc/Document.h"
#include "ui/ExtrudeCommand.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"
#include "ui/RevolveCommand.h"

#include <QCheckBox>
#include <QComboBox>
#include <spdlog/spdlog.h>

namespace bl::ui {

void ThinGroup::build(CommandHost& host, InteractiveCommand* command, doc::ThinParams& thin,
                      const std::function<void()>& preview) {
    auto* group = host.panel().addGroup(tr("Thin"), true);
    m_group = group;
    group->setChecked(thin.enabled);
    group->setExpanded(thin.enabled);
    m_thickness = group->addLength(tr("Thickness"), thin.thickness, host.units());
    auto* side = group->addChoice(tr("Side"),
                                  {tr("Both (centred)"), tr("First (right / outside)"), tr("Second (left / inside)")},
                                  static_cast<int>(thin.side));
    auto* caps = group->addCheck(tr("Cap ends"), thin.capEnds);
    caps->setToolTip(tr("Close both ends of a closed profile with the wall thickness. A full turn has no ends."));
    QObject::connect(group, &PanelGroup::toggled, command, [group, &thin, preview](bool on) {
        thin.enabled = on;
        group->setExpanded(on);
        preview();
    });
    QObject::connect(m_thickness, &LengthField::valueChanged, command, [&thin, preview](double mm) {
        thin.thickness = mm;
        preview();
    });
    QObject::connect(side, &QComboBox::currentIndexChanged, command, [&thin, preview](int index) {
        thin.side = static_cast<doc::ThinSide>(index);
        preview();
    });
    QObject::connect(caps, &QCheckBox::toggled, command, [&thin, preview](bool on) {
        thin.capEnds = on;
        preview();
    });
}

void ThinGroup::setThickness(double mm) {
    m_group->setChecked(true);
    m_thickness->setValue(mm);
}

bool ThinGroup::valid(CommandHost& host) const {
    if (m_thickness->property("invalid").toBool()) {
        host.panel().setMessage(tr("Enter a length for the wall thickness."));
        m_thickness->setFocus();
        return false;
    }
    return true;
}

void MainWindow::runThinDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid corner, section;
    d->transact(tr("Wall profiles"), [&](doc::PartModel& m) {
        for (bool turn : {false, true}) {
            auto& s = m.sketches.emplace_back();
            s.name = tr("Sketch%1").arg(++m.sketchCount);
            if (turn) {
                section = s.id;
                const auto axis = s.sketch.addLine(20, -10, 20, 10);
                s.sketch.curve(axis)->construction = true;
                s.sketch.addLine(28, -10, 28, 6);
                s.sketch.addLine(28, 6, 32, 10);
            } else {
                corner = s.id;
                s.sketch.addLine(-28, -10, -4, -10);
                s.sketch.addLine(-4, -10, -4, 10);
            }
            auto& entry = m.features.emplace_back();
            entry.type = doc::FeatureType::Sketch;
            entry.id = s.id;
        }
        return true;
    });
    for (bool turn : {false, true}) {
        if (turn) {
            startCommand(std::make_unique<RevolveCommand>(*this, section, false));
        } else {
            startCommand(std::make_unique<ExtrudeCommand>(*this, corner, false));
        }
        if (auto* extrude = dynamic_cast<ExtrudeCommand*>(m_command.get())) {
            extrude->setThin(2);
        } else if (auto* revolve = dynamic_cast<RevolveCommand*>(m_command.get())) {
            revolve->setThin(2);
        }
        finishCommand(true);
        const auto& f = d->model().features.back();
        const auto& thin = turn ? f.revolve.thin : f.extrude.thin;
        if (m_command || !thin.enabled || thin.thickness != 2 || d->model().bodies.size() != (turn ? 2u : 1u)) {
            spdlog::error("demo part-thin: wall refused");
            return;
        }
    }
    spdlog::info("demo part-thin: extruded and revolved two open profiles into 2 mm walls");
}

} // namespace bl::ui
