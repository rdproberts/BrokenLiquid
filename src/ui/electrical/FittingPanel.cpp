#include "ui/StandardPartCommand.h"

#include "core/Settings.h"
#include "doc/Fitting.h"
#include "ui/PropertyPanel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QMap>
#include <QSpinBox>

#include <algorithm>

namespace bl::ui {
namespace {

QString labelOf(const QString& size) {
    static const QMap<QString, QString> labels{
        {"Barrel", StandardPartCommand::tr("Barrel diameter")}, {"Base", StandardPartCommand::tr("Base width")},
        {"Body", StandardPartCommand::tr("Body height")}, {"Bore", StandardPartCommand::tr("Bore for the wire")},
        {"Centres", StandardPartCommand::tr("Cable to screw")}, {"Collar", StandardPartCommand::tr("Collar bore")},
        {"Depth", StandardPartCommand::tr("Depth")}, {"Diameter", StandardPartCommand::tr("Cable diameter")},
        {"Entry", StandardPartCommand::tr("Wire entry")}, {"Flange", StandardPartCommand::tr("Flange diameter")},
        {"Flats", StandardPartCommand::tr("Across flats")}, {"Grip", StandardPartCommand::tr("Barrel length")},
        {"Head", StandardPartCommand::tr("Head size")}, {"Height", StandardPartCommand::tr("Height")},
        {"Hole", StandardPartCommand::tr("Hole")}, {"Length", StandardPartCommand::tr("Length")},
        {"Minimum", StandardPartCommand::tr("Thinnest cable")}, {"Mount", StandardPartCommand::tr("Hole in the panel")},
        {"Pad", StandardPartCommand::tr("Pad thickness")}, {"Panel", StandardPartCommand::tr("Panel thickness")},
        {"Pin", StandardPartCommand::tr("Pin width")}, {"Pitch", StandardPartCommand::tr("Pitch")},
        {"Screw", StandardPartCommand::tr("Screw opening")}, {"Tail", StandardPartCommand::tr("Tail length")},
        {"Thickness", StandardPartCommand::tr("Thickness")}, {"Thread", StandardPartCommand::tr("Thread diameter")},
        {"Wall", StandardPartCommand::tr("Wall thickness")}, {"Width", StandardPartCommand::tr("Width")},
        {"Wire", StandardPartCommand::tr("Wire")}, {"WireMax", StandardPartCommand::tr("Thickest wire")},
        {"WireMin", StandardPartCommand::tr("Thinnest wire")}};
    return labels.value(size, size);
}

} // namespace

void StandardPartCommand::setFitting(const doc::Fitting& fitting) {
    m_part.fitting = fitting;
    if (const auto* family = doc::fittingFamily(fitting.kind)) {
        const auto same = std::ranges::find(family->choices, fitting);
        m_preset = same == family->choices.end() ? 0 : static_cast<int>(same - family->choices.begin());
    }
    buildPanel();
    preview();
}

bool StandardPartCommand::electricalPanel() {
    if (!Settings::global().get<bool>("ui.previewElectrical", false) && !m_part.fitting) return false;
    auto& panel = m_host.panel();
    const auto& families = doc::fittingFamilies();
    QStringList names{tr("Mechanical standard part")};
    int selected = 0;
    for (const auto& f : families) {
        if (m_part.fitting && m_part.fitting->kind == f.kind) selected = int(names.size());
        names << f.name;
    }
    auto* group = panel.addGroup(tr("Electrical (preview)"));
    auto* kinds = group->addChoice(tr("Part"), names, selected);
    connect(kinds, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (m_building || i < 0) return;
        m_hole.reset();
        m_holeFace.reset();
        m_preset = 0;
        m_part.fitting.reset();
        if (i) m_part.fitting = doc::fittingFamilies().at(i - 1).choices.front();
        buildPanel();
        preview();
    });
    if (!m_part.fitting) return false;
    auto& p = *m_part.fitting;
    panel.setMessage(tr("OK places the part beside the assembly. Check estimated dimensions against the part you buy."));
    QStringList sizes;
    for (const auto& preset : families.at(selected - 1).choices) sizes << doc::fittingDescription(preset);
    auto* preset = group->addChoice(tr("Preset"), sizes, m_preset);
    connect(preset, &QComboBox::currentIndexChanged, this, [this, selected](int i) {
        if (m_building || i < 0) return;
        m_preset = i;
        m_part.fitting = doc::fittingFamilies().at(selected - 1).choices.at(i);
        buildPanel();
        preview();
    });
    const auto count = [&](const QString& title, int doc::Fitting::*field) {
        auto* spin = new QSpinBox(group);
        spin->setRange(1, 500);
        spin->setKeyboardTracking(false);
        spin->setValue(p.*field);
        group->addRow(title, spin);
        connect(spin, &QSpinBox::valueChanged, this, [this, field](int n) {
            (*m_part.fitting).*field = n;
            preview();
        });
    };
    if (p.kind == "header" || p.kind == "socket") {
        count(tr("Rows"), &doc::Fitting::rows);
        auto* elbow = group->addCheck(tr("Right angle"), p.angled);
        connect(elbow, &QCheckBox::toggled, this, [this](bool on) {
            m_part.fitting->angled = on;
            preview();
        });
    }
    if (p.sizes.contains("Pitch")) count(tr("Pins per row"), &doc::Fitting::count);
    for (auto it = p.sizes.cbegin(); it != p.sizes.cend(); ++it) {
        const auto key = it.key();
        auto update = [this, key](double value) {
            m_part.fitting->sizes[key] = value;
            preview();
        };
        if (key.startsWith("Wire")) {
            auto* area = new QDoubleSpinBox(group);
            area->setDecimals(3);
            area->setRange(.001, 10000);
            area->setKeyboardTracking(false);
            area->setSuffix(tr(" mm²"));
            area->setValue(it.value());
            group->addRow(labelOf(key), area);
            connect(area, &QDoubleSpinBox::valueChanged, this, update);
        } else {
            auto* length = group->addLength(labelOf(key), it.value(), m_host.units());
            connect(length, &LengthField::valueChanged, this, update);
        }
    }
    group->addText(tr("Catalogue dimensions from %1. Other sizes are estimates.").arg(p.source))->setWordWrap(true);
    m_state = group->addText();
    m_state->setWordWrap(true);
    return true;
}

} // namespace bl::ui
