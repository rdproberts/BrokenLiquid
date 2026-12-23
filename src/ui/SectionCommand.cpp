#include "ui/SectionCommand.h"

#include "doc/Document.h"
#include "ui/LengthHandle.h"
#include "ui/PropertyPanel.h"
#include "kernel/Naming.h"

#include <BRepAdaptor_Surface.hxx>
#include <Bnd_Box.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

namespace bl::ui {
namespace {

// Planar face -> plane with its outward normal, anchored at the face's middle so offsets are
// measured from the face itself.
std::optional<gp_Pln> sectionPlaneOfFace(const TopoDS_Shape& shape) {
    std::optional<gp_Pln> plane = kernel::planeOfFace(shape);
    if (plane) {
        BRepAdaptor_Surface surface(TopoDS::Face(shape));
        const double u = (surface.FirstUParameter() + surface.LastUParameter()) / 2.0;
        const double v = (surface.FirstVParameter() + surface.LastVParameter()) / 2.0;
        plane->SetLocation(surface.Value(u, v));
    }
    return plane;
}

} // namespace

void SectionCommand::start() {
    DocumentView* view = m_host.activeView();
    const Units u = m_host.units();
    if (view && view->section()) {
        m_spec = *view->section(); // edit the current section
    }

    PropertyPanel& panel = m_host.panel();
    panel.setMessage(tr("Choose a plane or pick a planar face, then set the offset: type it, or drag the "
                        "arrow on the plane. The cut face is filled (capped) so you can see inside solids."));

    PanelGroup* group = panel.addGroup(tr("Section 1"));
    m_reference = group->addChoice(tr("Plane"), {tr("Front Plane"), tr("Top Plane"), tr("Right Plane"), tr("Selected face")},
                                   static_cast<int>(m_spec.reference));
    m_faceBox = group->addSelectionBox(tr("Pick a planar face"), 1);
    m_offset = group->addLength(tr("Offset"), m_spec.offset, u);
    m_flip = group->addCheck(tr("Flip side"), m_spec.flip);
    m_cap = group->addCheck(tr("Fill cut faces"), m_spec.cap);
    m_hasFace = m_spec.reference == SectionSpec::Face;
    m_faceBox->setEntries(m_hasFace ? QStringList{tr("Face<1>")} : QStringList{});
    m_faceBox->setActive(true);

    Bnd_Box box;
    if (view && view->bounds(box)) {
        const double size = std::sqrt(box.SquareExtent());
        m_offset->setStep(std::max(0.1, size / 100.0));
    }

    connect(m_reference, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index == SectionSpec::Face && !m_hasFace) {
            m_host.showStatus(tr("Pick a planar face in the graphics area."));
            return; // keep the old plane until a face is picked
        }
        m_spec.reference = static_cast<SectionSpec::Reference>(index);
        resetOffset();
        preview();
    });
    connect(m_offset, &LengthField::valueChanged, this, [this](double mm) {
        m_spec.offset = mm;
        preview();
    });
    connect(m_flip, &QCheckBox::toggled, this, [this](bool on) {
        m_spec.flip = on;
        preview();
    });
    connect(m_cap, &QCheckBox::toggled, this, [this](bool on) {
        m_spec.cap = on;
        preview();
    });
    connect(m_faceBox, &SelectionBox::clearRequested, this, [this] {
        if (DocumentView* v = m_host.activeView()) {
            v->viewer()->clearSelection();
        }
    });

    if (auto* document = m_host.activeDocument()) {
        savedViews(*document);
    }
    if (view) {
        view->viewer()->setSelectionFilter(true, false, false);
        view->viewer()->clearSelection();
    }
    if (!view || !view->section()) {
        resetOffset();
    }
    preview();
}

void SectionCommand::savedViews(doc::Document& document) {
    auto* group = m_host.panel().addGroup(tr("Saved sections"));
    auto* names = group->addChoice(tr("Name"), document.model().sections.keys());
    names->setObjectName(QStringLiteral("sectionNames"));
    names->setEditable(true);
    names->setInsertPolicy(QComboBox::NoInsert);
    names->setCurrentIndex(-1);
    names->lineEdit()->setPlaceholderText(tr("Enter a name or choose a view"));
    names->lineEdit()->setAccessibleName(tr("Name of the section"));
    auto* save = new QPushButton(tr("Save or update"));
    auto* remove = new QPushButton(tr("Delete"));
    save->setObjectName(QStringLiteral("saveSection"));
    remove->setObjectName(QStringLiteral("deleteSection"));
    group->addRow({}, save);
    group->addRow({}, remove);
    connect(names, &QComboBox::activated, this, [this, names, &document](int index) {
        const auto& views = document.model().sections;
        const auto it = views.constFind(names->itemText(index));
        if (it == views.cend()) {
            return;
        }
        m_spec = *it;
        const QSignalBlocker reference(m_reference), offset(m_offset), flip(m_flip), cap(m_cap);
        m_reference->setCurrentIndex(m_spec.reference);
        m_offset->setValue(m_spec.offset);
        m_flip->setChecked(m_spec.flip);
        m_cap->setChecked(m_spec.cap);
        m_hasFace = m_spec.reference == SectionSpec::Face;
        m_faceBox->setEntries(m_hasFace ? QStringList{tr("Face<1>")} : QStringList{});
        preview();
    });
    connect(save, &QPushButton::clicked, this, [this, names, &document] {
        const QString name = names->currentText().trimmed();
        if (name.isEmpty() || m_reference->currentIndex() != m_spec.reference) {
            m_host.showStatus(tr("Enter a name and choose a plane or a flat face."));
            return;
        }
        document.transact(tr("Save section"), [&](doc::PartModel& model) {
            model.sections.insert(name, m_spec);
            return true;
        });
        if (names->findText(name) < 0) {
            names->addItem(name);
        }
        names->setCurrentText(name);
        preview();
    });
    connect(remove, &QPushButton::clicked, this, [this, names, &document] {
        const int index = names->findText(names->currentText().trimmed());
        if (index < 0) {
            m_host.showStatus(tr("Choose a saved section to delete."));
            return;
        }
        document.transact(tr("Delete section"), [&](doc::PartModel& model) {
            return model.sections.remove(names->itemText(index)) > 0;
        });
        names->removeItem(index);
        names->setCurrentIndex(-1);
        preview();
    });
}

void SectionCommand::selectionChanged() {
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    const auto picks = view->viewer()->selection();
    if (picks.empty()) {
        return;
    }
    const std::optional<gp_Pln> plane = sectionPlaneOfFace(picks.back().shape);
    if (!plane) {
        m_host.showStatus(tr("Section View needs a planar face."));
        return;
    }
    m_spec.reference = SectionSpec::Face;
    m_spec.face = *plane;
    m_spec.offset = 0.0;
    m_hasFace = true;
    m_faceBox->setEntries({tr("Face<1>")});
    {
        const QSignalBlocker block(m_reference);
        m_reference->setCurrentIndex(SectionSpec::Face);
    }
    {
        const QSignalBlocker block(m_offset);
        m_offset->setValue(0.0);
    }
    preview();
}

void SectionCommand::unitsChanged() {
    if (m_offset) {
        m_offset->setUnits(m_host.units());
    }
}

void SectionCommand::resetOffset() {
    DocumentView* view = m_host.activeView();
    double offset = 0.0;
    Bnd_Box box;
    if (view && view->bounds(box) && m_spec.reference != SectionSpec::Face) {
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        const gp_Pnt centre((x0 + x1) / 2.0, (y0 + y1) / 2.0, (z0 + z1) / 2.0);
        const gp_Pln base = m_spec.basePlane();
        offset = gp_Vec(base.Location(), centre).Dot(gp_Vec(base.Axis().Direction()));
    }
    m_spec.offset = offset;
    const QSignalBlocker block(m_offset);
    m_offset->setValue(offset);
}

void SectionCommand::preview() {
    if (DocumentView* view = m_host.activeView()) {
        view->previewSection(m_spec);
    }
    showPlane();
}

void SectionCommand::showPlane() {
    DocumentView* view = m_host.activeView();
    if (!view || !view->viewer()) {
        hidePlane();
        return;
    }
    render::OcctViewer& viewer = *view->viewer();
    if (m_planeView != view) {
        hidePlane();
        m_planeView = view;
        connect(lengthHandle(m_handle, viewer, this), &LengthHandle::dragged, this,
                [this](int, double mm) { m_offset->setValue(m_spec.flip ? -mm : mm); });
    }
    Bnd_Box box;
    view->bounds(box);
    const gp_Pln cut = m_spec.plane();
    if (!m_square.IsNull()) {
        viewer.removeTemporary(m_square);
    }
    // See-through, and left whole by the cut it stands for.
    m_square = planeSquare(cut.Position(), box, Quantity_Color(0.45, 0.70, 0.95, Quantity_TOC_sRGB),
                           Quantity_Color(0.10, 0.45, 0.85, Quantity_TOC_sRGB));
    m_square->SetTransparency(0.75);
    viewer.showTemporary(m_square, false);

    // The arrow stands where the plane passes the model's middle and drags along the plane's normal.
    const gp_Pln base = m_spec.basePlane();
    const gp_Dir n = base.Axis().Direction();
    gp_Pnt middle = base.Location();
    double size = 20.0;
    if (!box.IsVoid()) {
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        const gp_Pnt centre((x0 + x1) / 2.0, (y0 + y1) / 2.0, (z0 + z1) / 2.0);
        middle = centre.Translated(-gp_Vec(n) * gp_Vec(base.Location(), centre).Dot(gp_Vec(n)));
        size = std::max(2.0, 0.15 * std::sqrt(box.SquareExtent()));
    }
    m_handle->show(0, gp_Ax1(middle, m_spec.flip ? n.Reversed() : n), m_spec.flip ? -m_spec.offset : m_spec.offset, size);
}

void SectionCommand::hidePlane() {
    if (m_planeView && !m_square.IsNull() && m_planeView->viewer()) {
        m_planeView->viewer()->removeTemporary(m_square);
    }
    m_square.Nullify();
    delete m_handle.data();
    m_planeView = nullptr;
}

bool SectionCommand::accept() {
    hidePlane();
    if (DocumentView* view = m_host.activeView()) {
        view->setSection(m_spec);
        view->viewer()->clearSelection();
    }
    return true;
}

void SectionCommand::cancel() {
    hidePlane();
    if (DocumentView* view = m_host.activeView()) {
        view->restoreSection();
        view->viewer()->clearSelection();
    }
}

} // namespace bl::ui
