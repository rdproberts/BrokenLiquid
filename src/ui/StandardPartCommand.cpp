#include "ui/StandardPartCommand.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/MateGeometry.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <Bnd_Box.hxx>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScopedValueRollback>
#include <algorithm>

namespace bl::ui {
namespace {

using assembly::StandardFamily;

const Quantity_Color kAccent(0.133, 0.765, 0.902, Quantity_TOC_sRGB);

// Where a part goes when it is not in a hole: beside what the view shows, as Insert Component puts it.
gp_Trsf besideAll(const DocumentView& view, const doc::PartModel& part) {
    gp_Trsf at;
    if (Bnd_Box box; view.bounds(box)) {
        double x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
        box.Get(x0, y0, z0, x1, y1, z1);
        const assembly::Extent e = assembly::extentOf(part);
        const double gap = 0.25 * std::max(e.size, 10.0);
        at.SetTranslation(gp_Vec(x1 + gap + e.size - e.middle.x(), 0.5 * (y0 + y1) - e.middle.y(),
                                 0.5 * (z0 + z1) - e.middle.z()));
    }
    return at;
}

// The length of `size` nearest `wanted` (the middle one for none).
double nearestLength(const StandardFamily& f, const QString& size, double wanted) {
    const std::vector<double> lengths = f.lengths(size);
    if (lengths.empty()) {
        return 0.0;
    }
    if (wanted <= 0.0) {
        return lengths[lengths.size() / 2];
    }
    return *std::ranges::min_element(lengths, {}, [wanted](double l) { return std::abs(l - wanted); });
}

} // namespace

StandardPartCommand::StandardPartCommand(CommandHost& host) : InteractiveCommand(host) {
    const StandardFamily& screws = *assembly::standardFamily(QStringLiteral("ISO 4762"));
    m_part.family = screws.id;
    m_part.size = QStringLiteral("M6");
    m_part.length = nearestLength(screws, m_part.size, 20.0);
}

QString StandardPartCommand::id() const {
    return QStringLiteral("assembly.standard");
}

QString StandardPartCommand::title() const {
    return tr("Insert Standard Part");
}

QString StandardPartCommand::iconName() const {
    return QStringLiteral("standard-part");
}

assembly::AssemblyDocument* StandardPartCommand::document() const {
    const DocumentView* view = m_host.activeView();
    return view ? view->assembly() : nullptr;
}

const StandardFamily& StandardPartCommand::family() const {
    return *assembly::standardFamily(m_part.family);
}

void StandardPartCommand::start() {
    DocumentView* view = m_host.activeView();
    if (!view || !document()) {
        return;
    }
    const std::vector<render::OcctViewer::Pick> selected = view->viewer()->selection();
    {
        const QScopedValueRollback selecting(m_selecting, true);
        view->viewer()->clearSelection();
        view->viewer()->setSelectionFilter(true, false, false); // faces
    }
    // A hole picked before the command started is the one to fill.
    for (const auto& p : selected) {
        if (const assembly::Component* c = document()->model().component(view->bodyOf(p.object))) {
            if (const auto ref = assembly::referenceTo(*c, p.local); ref && pickHole(*ref)) {
                return;
            }
        }
    }
    buildPanel();
    preview();
}

void StandardPartCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
    }
}

void StandardPartCommand::buildPanel() {
    const QScopedValueRollback building(m_building, true);
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    m_holeBox = nullptr;
    if (electricalPanel()) return;
    panel.setMessage(m_hole
                         ? tr("Sized for the hole. OK puts it in, mated on its axis and seated on its end.")
                         : tr("Pick the round face of a hole to size the part for it and mate it in, or OK "
                              "to put it beside the assembly."));

    const StandardFamily& f = family();
    PanelGroup* standard = panel.addGroup(tr("Standard Part"));
    QStringList names;
    int current = 0;
    for (const StandardFamily& each : assembly::standardFamilies()) {
        if (each.id == f.id) {
            current = static_cast<int>(names.size());
        }
        names << QStringLiteral("%1  %2").arg(each.id, each.name);
    }
    QComboBox* kind = standard->addChoice(tr("Standard"), names, current);
    connect(kind, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < static_cast<int>(assembly::standardFamilies().size())) {
            setFamily(assembly::standardFamilies()[static_cast<std::size_t>(i)].id);
        }
    });
    QComboBox* size =
        standard->addChoice(tr("Size"), f.sizes, std::max(0, static_cast<int>(f.sizes.indexOf(m_part.size))));
    connect(size, &QComboBox::currentTextChanged, this, [this](const QString& s) {
        if (!m_building) {
            setSize(s);
        }
    });
    if (f.hasLength()) {
        const std::vector<double> lengths = f.lengths(m_part.size);
        QStringList items;
        int at = 0;
        for (const double l : lengths) {
            if (l == m_part.length) {
                at = static_cast<int>(items.size());
            }
            items << f.lengthName(l);
        }
        QComboBox* length = standard->addChoice(tr("Length"), items, at);
        connect(length, &QComboBox::currentIndexChanged, this, [this, lengths](int i) {
            if (!m_building && i >= 0 && i < static_cast<int>(lengths.size())) {
                m_part.length = lengths[static_cast<std::size_t>(i)];
                preview();
            }
        });
    }
    if (f.threaded()) {
        QCheckBox* thread = standard->addCheck(tr("Model the thread"), m_part.modelledThread);
        thread->setToolTip(tr("A helical thread instead of a plain shank or bore: slower to build"));
        connect(thread, &QCheckBox::toggled, this, [this](bool on) {
            m_part.modelledThread = on;
            preview();
        });
    }

    PanelGroup* hole = panel.addGroup(tr("Hole"));
    m_holeBox = hole->addSelectionBox(tr("The round face of a hole (optional)"), 1);
    if (m_hole) {
        const assembly::Component* c = document()->model().component(m_hole->bore.component);
        const QString across = QString::fromStdString(
            units::formatLength(m_hole->tapped > 0.0 ? m_hole->tapped : m_hole->diameter, m_host.units()));
        m_holeBox->setEntries({(m_hole->tapped > 0.0 ? tr("Tapped %1 hole in %2") : tr("%1 hole in %2"))
                                   .arg(across, c ? c->name : QString())});
    }
    m_holeBox->setActive(true);
    const auto clearHole = [this] {
        m_holeFace.reset();
        m_hole.reset();
        buildPanel();
        preview();
    };
    connect(m_holeBox, &SelectionBox::removeRequested, this, clearHole);
    connect(m_holeBox, &SelectionBox::clearRequested, this, clearHole);
    if (m_hole) {
        QCheckBox* flip = hole->addCheck(tr("From the other end"), m_flipped);
        connect(flip, &QCheckBox::toggled, this, [this](bool on) { setFlipped(on); });
    }
    m_state = hole->addText();
    m_state->setWordWrap(true);
    m_state->hide();
}

void StandardPartCommand::selectionChanged() {
    DocumentView* view = m_host.activeView();
    if (m_part.fitting || m_selecting || m_done || !view || !document()) {
        return;
    }
    const std::vector<render::OcctViewer::Pick> selected = view->viewer()->selection();
    if (selected.empty()) {
        return;
    }
    {
        const QScopedValueRollback selecting(m_selecting, true);
        view->viewer()->clearSelection();
    }
    for (const auto& p : selected) {
        if (const assembly::Component* c = document()->model().component(view->bodyOf(p.object))) {
            if (const auto ref = assembly::referenceTo(*c, p.local)) {
                pickHole(*ref);
            }
        }
    }
}

bool StandardPartCommand::pickHole(const assembly::MateRef& face) {
    const assembly::AssemblyDocument* a = document();
    if (!a || m_done || m_part.fitting) {
        return false;
    }
    QString why;
    if (!assembly::holeAt(a->model(), face, std::nullopt, &why)) {
        m_host.showStatus(why, 6000);
        return false;
    }
    m_holeFace = face;
    m_flipped = false;
    fitHole();
    sizeForHole();
    buildPanel();
    preview();
    return true;
}

void StandardPartCommand::fitHole() {
    m_hole.reset();
    if (!m_holeFace || !document()) {
        return;
    }
    const assembly::StandardKind kind = family().kind;
    m_hole = assembly::holeAt(document()->model(), *m_holeFace, std::nullopt, nullptr, kind);
    if (m_hole && m_flipped) {
        // From the end the other side: the point beyond it is nearest that one.
        const gp_Pnt beyond =
            m_hole->axis.Location().Translated(gp_Vec(m_hole->axis.Direction()) * -(std::max(m_hole->depth, m_hole->stack) + 1.0));
        m_hole = assembly::holeAt(document()->model(), *m_holeFace, beyond, nullptr, kind);
    }
}

void StandardPartCommand::sizeForHole() {
    if (!m_hole) {
        return;
    }
    if (const std::optional<assembly::StandardPart> sized = assembly::partForHole(family(), *m_hole)) {
        m_part.size = sized->size;
        m_part.length = sized->length;
    }
}

void StandardPartCommand::setFamily(const QString& idOrName) {
    const StandardFamily* f = assembly::standardFamily(idOrName);
    if (!f || m_done) {
        return;
    }
    const double d = family().diameter(m_part.size);
    const double length = m_part.length;
    m_part.family = f->id;
    fitHole(); // a bearing sits elsewhere in it
    if (m_hole && assembly::partForHole(*f, *m_hole)) {
        sizeForHole();
    } else {
        // The size nearest the one before.
        m_part.size = *std::ranges::min_element(
            f->sizes, {}, [&](const QString& s) { return std::abs(f->diameter(s) - d); });
        m_part.length = nearestLength(*f, m_part.size, length);
    }
    if (!f->threaded()) {
        m_part.modelledThread = false;
    }
    buildPanel();
    preview();
}

void StandardPartCommand::setSize(const QString& size) {
    const StandardFamily& f = family();
    if (!f.sizes.contains(size) || m_done) {
        return;
    }
    m_part.size = size;
    if (f.hasLength()) {
        m_part.length = m_hole ? assembly::partForHole(f, *m_hole, size).value_or(m_part).length
                               : nearestLength(f, size, m_part.length);
    }
    buildPanel();
    preview();
}

void StandardPartCommand::setFlipped(bool other) {
    if (m_flipped == other || !m_holeFace) {
        return;
    }
    m_flipped = other;
    fitHole();
    buildPanel();
    preview();
}

void StandardPartCommand::preview() {
    DocumentView* view = m_host.activeView();
    assembly::AssemblyDocument* a = document();
    if (!view || !a || m_done || m_building) {
        return;
    }
    const QString name = assembly::standardPartName(m_part);
    QString error;
    if (!m_built || name != m_builtName) {
        m_builtName = name;
        std::optional<doc::PartModel> built = assembly::standardPart(m_part, &error);
        m_built = built ? std::make_shared<const doc::PartModel>(std::move(*built)) : nullptr;
    }
    view->viewer()->clearTemporary();
    if (m_state) {
        m_state->setText(m_built ? name : error);
        m_state->setVisible(true);
    }
    if (m_built) {
        // Where it will go: fitted into the hole, or beside the assembly.
        gp_Trsf at;
        if (m_hole) {
            assembly::AssemblyModel scratch = a->model();
            assembly::Component c;
            scratch.components.push_back(c);
            assembly::fitInHole(scratch, c.id, *m_built, family(), *m_hole);
            at = scratch.component(c.id)->placement.trsf();
            if (const assembly::Component* owner = a->model().component(m_hole->bore.component)) {
                gp_Trsf exploded; // shown by the hole, as it is
                exploded.SetTranslation(owner->exploded);
                at.PreMultiply(exploded);
            }
        } else {
            at = besideAll(*view, *m_built);
        }
        for (const doc::Body& b : m_built->bodies) {
            Handle(AIS_Shape) ghost = new AIS_Shape(b.shape);
            ghost->SetColor(kAccent);
            ghost->SetLocalTransformation(at);
            view->viewer()->showTemporary(ghost);
            view->viewer()->context()->SetDisplayMode(ghost, AIS_Shaded, false);
            view->viewer()->context()->SetTransparency(ghost, 0.35, false);
        }
    }
    view->viewer()->redraw();
}

bool StandardPartCommand::accept() {
    DocumentView* view = m_host.activeView();
    assembly::AssemblyDocument* a = document();
    if (!view || !a) {
        return true;
    }
    if (!m_built) {
        m_host.showStatus(m_state ? m_state->text() : tr("That part cannot be made."), 8000);
        return false;
    }
    assembly::Placement placement;
    if (!m_hole) {
        placement.position = besideAll(*view, *m_built).TranslationPart(); // as previewed
    }
    QString error;
    assembly::IfChanged changed = assembly::IfChanged::Use;
    if (const QString why = assembly::changedStandardPart(*a, m_part); !why.isEmpty()) {
        QMessageBox box(QMessageBox::Question, tr("Insert Standard Part"),
                        tr("The file of %1 was changed since it was made: %2.").arg(assembly::standardPartName(m_part), why),
                        QMessageBox::NoButton, view);
        const auto* use = box.addButton(tr("Use It"), QMessageBox::AcceptRole);
        const auto* fresh = box.addButton(tr("Make a New File"), QMessageBox::AcceptRole);
        auto* replace = box.addButton(tr("Replace It"), QMessageBox::DestructiveRole);
        replace->setToolTip(tr("Makes the file again, for every assembly that uses it"));
        box.addButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() == fresh) {
            changed = assembly::IfChanged::New;
        } else if (box.clickedButton() == replace) {
            changed = assembly::IfChanged::Replace;
        } else if (box.clickedButton() != use) {
            return false;
        }
    }
    m_inserted = assembly::insertStandardPart(*a, m_part, m_hole, placement, std::nullopt, &error, changed);
    if (m_inserted.isNull()) {
        m_host.showStatus(error, 8000);
        return false;
    }
    m_done = true;
    view->viewer()->clearTemporary();
    view->selectBodies({m_inserted});
    view->viewer()->redraw();
    return true;
}

void StandardPartCommand::cancel() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->redraw();
    }
}

} // namespace bl::ui
