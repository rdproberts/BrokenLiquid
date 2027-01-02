#include "ui/DocumentView.h"
#include "ui/board/BoardAreas.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/Context.h"
#include "doc/Document.h"
#include "doc/Route.h"
#include "doc/PartExchange.h"
#include "drawing/DrawingDocument.h"
#include "kernel/ShapeInfo.h"
#include "ui/ComponentDragger.h"
#include "ui/ConfirmCorner.h"
#include "ui/SheetView.h"
#include "ui/board/BoardPage.h"
#include "ui/board/LayoutView.h"
#include "ui/board/SchematicView.h"
#include "ui/SketchEditor.h"
#include "ui/Theme.h"
#include "ui/ViewHud.h"
#include "ui/electrical/ConnectionMarker.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_ColoredShape.hxx>
#include <AIS_Shape.hxx>
#include <AIS_TextLabel.hxx>
#include <AIS_Trihedron.hxx>
#include <Geom_Axis2Placement.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRep_Builder.hxx>
#include <NCollection_Map.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Circ.hxx>
#include <Prs3d_PointAspect.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>

#include <QApplication>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <numbers>
#include <ranges>

namespace bl::ui {
namespace {

Quantity_Color toOcct(const QColor& c) { return Quantity_Color(c.redF(), c.greenF(), c.blueF(), Quantity_TOC_sRGB); }

// Colouring a shape colours its face boundaries too (they share the line aspect): back to the
// viewer's edge colour.
void keepEdgeColor(const Handle(Prs3d_Drawer)& drawer, const Handle(AIS_InteractiveContext)& context) {
    const Handle(Graphic3d_AspectLine3d)& edges = context->DefaultDrawer()->FaceBoundaryAspect()->Aspect();
    drawer->SetFaceBoundaryAspect(new Prs3d_LineAspect(edges->Color(), Aspect_TOL_SOLID, edges->Width()));
}

void finishBody(const Handle(AIS_ColoredShape)& shape, const doc::Scene& scene, const doc::Body& body,
                const Handle(AIS_InteractiveContext)& context) {
    const auto apply = [&](const TopoDS_Shape& sub, const doc::Appearance& a) {
        const auto color = toOcct(a.color);
        Graphic3d_PBRMaterial pbr;
        pbr.SetColor(color);
        pbr.SetMetallic(static_cast<float>(a.metalness));
        pbr.SetRoughness(static_cast<float>(a.roughness));
        pbr.SetAlpha(static_cast<float>(1 - a.transparency));
        pbr.SetIOR(static_cast<float>(a.refraction));
        const NCollection_Vec3<float> rgb = color;
        pbr.SetEmission(rgb * static_cast<float>(a.emission));
        auto bsdf = Graphic3d_BSDF::CreateMetallicRoughness(pbr);
        if (a.transparency > 0) {
            bsdf = Graphic3d_BSDF::CreateGlass(NCollection_Vec3<float>(1.f, 1.f, 1.f), rgb,
                                               static_cast<float>(1 - a.transparency),
                                               static_cast<float>(a.refraction));
        }
        bsdf.Le = pbr.Emission();
        Graphic3d_MaterialAspect mat(Graphic3d_NameOfMaterial_UserDefined);
        mat.SetColor(color);
        mat.SetTransparency(static_cast<float>(a.transparency));
        mat.SetRefractionIndex(static_cast<float>(a.refraction));
        mat.SetPBRMaterial(pbr);
        mat.SetBSDF(bsdf);
        shape->SetCustomColor(sub, color);
        shape->SetCustomTransparency(sub, a.transparency);
        auto drawer = shape->CustomAspects(sub);
        drawer->SetupOwnShadingAspect(context->DefaultDrawer());
        drawer->ShadingAspect()->SetMaterial(mat);
        drawer->ShadingAspect()->Aspect()->SetShadingModel(Graphic3d_TypeOfShadingModel_Pbr);
        drawer->SetOwnMaterial();
        keepEdgeColor(drawer, context);
    };
    const auto* base = scene.appearance(body.id);
    if (!base && !body.color) {
        base = scene.appearance();
    }
    if (base) {
        apply(body.shape, *base);
    }
    for (const auto& f : scene.finishes) {
        if (f.body == body.id && !f.face.isNull()) {
            const auto resolved = kernel::resolve({&body.named}, f.face);
            if (resolved.status != kernel::RefStatus::Missing) {
                apply(resolved.face, f.look);
            }
        }
    }
}

// Gives faces their colours. Those of one colour go together: each group is drawn in one go, and a board has thousands of faces.
void paintFaces(const Handle(AIS_ColoredShape)& shape, const std::vector<std::pair<TopoDS_Face, QColor>>& faces, const Handle(AIS_InteractiveContext)& context) {
    std::map<QRgb, TopoDS_Compound> groups;
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> known;
    const BRep_Builder builder;
    for (const auto& [face, color] : std::views::reverse(faces)) {
        if (!known.Add(face)) {
            continue; // the last colour given to a face is the one it has
        }
        const auto [it, isNew] = groups.try_emplace(color.rgb());
        if (isNew) {
            builder.MakeCompound(it->second);
        }
        builder.Add(it->second, face);
    }
    for (const auto& [color, group] : groups) {
        shape->SetCustomColor(group, toOcct(QColor(color)));
        keepEdgeColor(shape->CustomAspects(group), context);
    }
}

// How a part looks as a component: its visible bodies in their colours (and faces in theirs).
Handle(AIS_ColoredShape) partPresentation(const doc::PartModel& part, const Handle(AIS_InteractiveContext)& context) {
    TopoDS_Compound compound;
    BRep_Builder builder;
    builder.MakeCompound(compound);
    for (const doc::Body& body : part.bodies) {
        if (body.visible && !body.shape.IsNull()) {
            builder.Add(compound, body.shape);
        }
    }
    Handle(AIS_ColoredShape) prs = new AIS_ColoredShape(compound);
    if (part.color) {
        prs->SetColor(toOcct(*part.color));
        keepEdgeColor(prs->Attributes(), context);
    }
    std::vector<std::pair<TopoDS_Face, QColor>> faces;
    for (const doc::Body& body : part.bodies) {
        if (body.visible && !body.shape.IsNull()) {
            if (body.color) {
                prs->SetCustomColor(body.shape, toOcct(*body.color));
                keepEdgeColor(prs->CustomAspects(body.shape), context);
            }
            const auto own = doc::coloredFaces(body);
            faces.insert(faces.end(), own.begin(), own.end());
        }
    }
    paintFaces(prs, faces, context);
    for (const doc::Body& body : part.bodies) {
        if (body.visible && !body.shape.IsNull()) {
            finishBody(prs, part.scene, body, context);
        }
    }
    return prs;
}

bool sameTrsf(const gp_Trsf& a, const gp_Trsf& b) {
    for (int row = 1; row <= 3; ++row) {
        for (int col = 1; col <= 4; ++col) {
            if (a.Value(row, col) != b.Value(row, col)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

Handle(AIS_Shape) planeSquare(const gp_Ax3& axes, const Bnd_Box& around, const Quantity_Color& fill,
                              const Quantity_Color& edge) {
    gp_Pnt centre(0, 0, 0);
    double half = 50.0;
    if (!around.IsVoid()) {
        double x0, y0, z0, x1, y1, z1;
        around.Get(x0, y0, z0, x1, y1, z1);
        centre = gp_Pnt((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
        half = std::max(25.0, 0.6 * std::sqrt(around.SquareExtent()));
    }
    const gp_Vec n(axes.Direction()), x(axes.XDirection()), y(axes.YDirection());
    const gp_Pnt c = centre.Translated(-n * gp_Vec(axes.Location(), centre).Dot(n));
    BRepBuilderAPI_MakePolygon square(c.Translated(-x * half - y * half), c.Translated(x * half - y * half),
                                      c.Translated(x * half + y * half), c.Translated(-x * half + y * half), true);
    Handle(AIS_Shape) prs = new AIS_Shape(BRepBuilderAPI_MakeFace(square.Wire(), true).Face());
    prs->SetColor(fill);
    prs->SetDisplayMode(AIS_Shaded);
    prs->Attributes()->SetFaceBoundaryDraw(true);
    prs->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(edge, Aspect_TOL_SOLID, 1.0));
    return prs;
}

Handle(AIS_Shape) axisLine(const gp_Ax1& axis, const Bnd_Box& around, const Quantity_Color& color) {
    gp_Pnt centre(0, 0, 0);
    double half = 30.0;
    if (!around.IsVoid()) {
        double x0, y0, z0, x1, y1, z1;
        around.Get(x0, y0, z0, x1, y1, z1);
        centre = gp_Pnt((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
        half = std::max(20.0, 0.6 * std::sqrt(around.SquareExtent()));
    }
    // Centred on the point of the axis nearest the middle of the model.
    const gp_Vec d(axis.Direction());
    const gp_Pnt c = axis.Location().Translated(d * gp_Vec(axis.Location(), centre).Dot(d));
    Handle(AIS_Shape) prs = new AIS_Shape(BRepBuilderAPI_MakeEdge(c.Translated(-d * half), c.Translated(d * half)).Edge());
    prs->SetColor(color);
    prs->Attributes()->SetWireAspect(new Prs3d_LineAspect(color, Aspect_TOL_DOTDASH, 1.5));
    return prs;
}

// A cosmetic thread: dashed circles at its major diameter where it starts and where it ends.
Handle(AIS_Shape) threadMarker(const doc::BuiltThread& t, const Quantity_Color& color) {
    BRep_Builder builder;
    TopoDS_Compound circles;
    builder.MakeCompound(circles);
    for (const double at : {0.0, t.length}) {
        const gp_Pnt centre = t.axis.Location().Translated(gp_Vec(t.axis.Direction()) * at);
        builder.Add(circles,
                    BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(centre, t.axis.Direction()), 0.5 * t.diameter)).Edge());
    }
    Handle(AIS_Shape) prs = new AIS_Shape(circles);
    prs->SetColor(color);
    prs->Attributes()->SetWireAspect(new Prs3d_LineAspect(color, Aspect_TOL_DASH, 1.5));
    return prs;
}

Handle(AIS_Shape) pointMarker(const gp_Pnt& point, const Quantity_Color& color) {
    Handle(AIS_Shape) prs = new AIS_Shape(BRepBuilderAPI_MakeVertex(point).Vertex());
    prs->SetColor(color);
    prs->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_STAR, color, 3.0));
    return prs;
}

Handle(AIS_InteractiveObject) csysMarker(const gp_Ax3& axes, const Bnd_Box& around,
                                         const std::optional<Quantity_Color>& color) {
    const double size = around.IsVoid() ? 20.0 : std::max(10.0, 0.15 * std::sqrt(around.SquareExtent()));
    Handle(AIS_Trihedron) prs = new AIS_Trihedron(new Geom_Axis2Placement(axes.Ax2()));
    prs->SetDatumDisplayMode(Prs3d_DM_WireFrame);
    prs->SetSize(size);
    prs->SetDrawArrows(true);
    const Quantity_Color x = color.value_or(Quantity_Color(0.82, 0.22, 0.20, Quantity_TOC_sRGB));
    const Quantity_Color y = color.value_or(Quantity_Color(0.18, 0.60, 0.25, Quantity_TOC_sRGB));
    const Quantity_Color z = color.value_or(Quantity_Color(0.20, 0.38, 0.86, Quantity_TOC_sRGB));
    prs->SetXAxisColor(x);
    prs->SetYAxisColor(y);
    prs->SetAxisColor(z);
    prs->SetArrowColor(Prs3d_DatumParts_XArrow, x);
    prs->SetArrowColor(Prs3d_DatumParts_YArrow, y);
    prs->SetArrowColor(Prs3d_DatumParts_ZArrow, z);
    prs->SetTextColor(Prs3d_DatumParts_XAxis, x);
    prs->SetTextColor(Prs3d_DatumParts_YAxis, y);
    prs->SetTextColor(Prs3d_DatumParts_ZAxis, z);
    prs->SetOriginColor(color.value_or(Quantity_Color(0.25, 0.25, 0.25, Quantity_TOC_sRGB)));
    return prs;
}


render::OcctViewer* DocumentView::viewer() const { return inner() == this ? m_viewer : inner()->viewer(); }

DocumentView* DocumentView::inner() { return m_board && m_board->inner() ? m_board->inner() : this; }

DocumentView* DocumentView::shown() { return m_board && m_board->showsSolid() ? m_board->inner() : this; }

SheetCanvas* DocumentView::canvas() const { return !m_board ? m_sheets : m_board->inner() ? nullptr : m_board->canvas(); }

QList<SheetCanvas*> DocumentView::canvases() const {
    return m_board ? QList<SheetCanvas*>{m_board->schematic(), m_board->layout()} : m_sheets ? QList<SheetCanvas*>{m_sheets} : QList<SheetCanvas*>{};
}

DocumentView::DocumentView(doc::DocumentBase* document, CommandRegistry& registry, Factory create, QWidget* parent)
    : QWidget(parent), m_base(document), m_document(qobject_cast<doc::Document*>(document)),
      m_assembly(qobject_cast<assembly::AssemblyDocument*>(document)),
      m_drawing(qobject_cast<drawing::DrawingDocument*>(document)) {
    setObjectName(QStringLiteral("GraphicsArea"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    QWidget* canvas = create(document, this);
    layout->addWidget(canvas);
    m_sheets = qobject_cast<SheetView*>(canvas);
    m_board = qobject_cast<BoardPage*>(canvas);
    m_viewer = qobject_cast<render::OcctViewer*>(canvas);
    if (!m_viewer) {
        m_hud = new ViewHud(registry, this);
        if (m_sheets || m_board) {
            m_hud->addCommand(QStringLiteral("view.fit"));
            m_hud->addCommand(QStringLiteral("view.zoomArea"));
            m_hud->addCommand(QStringLiteral("view.previous"));
        } else {
            m_hud->hide();
        }
        m_corner = new ConfirmCorner(this);
        if (m_board) {
            m_hud->within(m_board->canvas()); // and not over the lists beside it
            connect(m_board, &BoardPage::switched, this, [this] {
                m_corner->within(m_board->shown());
                m_hud->within(m_board->canvas());
                m_hud->setVisible(!m_board->showsSolid()); // which has its own
            });
        }
        return;
    }

    m_hud = new ViewHud(registry, this);
    m_hud->addCommand(QStringLiteral("view.fit"));
    m_hud->addCommand(QStringLiteral("view.zoomArea"));
    m_hud->addCommand(QStringLiteral("view.previous"));
    m_hud->addSeparator();
    m_hud->addCommand(QStringLiteral("view.section"));
    m_hud->addFlyout(QStringLiteral("view-orientation"), tr("View Orientation"),
                     {QStringLiteral("view.front"), QStringLiteral("view.back"), QStringLiteral("view.left"),
                      QStringLiteral("view.right"), QStringLiteral("view.top"), QStringLiteral("view.bottom"),
                      QStringLiteral("view.isometric"), QStringLiteral("view.dimetric"),
                      QStringLiteral("view.trimetric"), QStringLiteral("view.normalTo")});
    m_hud->addFlyout(QStringLiteral("view-style"), tr("Display Style"),
                     {QStringLiteral("view.style.shadedEdges"), QStringLiteral("view.style.shaded"),
                      QStringLiteral("view.style.hlr"), QStringLiteral("view.style.hlv"),
                      QStringLiteral("view.style.wireframe")});

    m_corner = new ConfirmCorner(this);

    connect(m_viewer, &render::OcctViewer::glReady, this, [this] {
        m_viewer->setStandardView(render::StandardView::Isometric);
        m_fitted = hasGeometry();
        sync();
    });
    if (m_assembly) {
        m_dragger = std::make_unique<ComponentDragger>(*this);
        m_viewer->setInput(m_dragger.get());
    }
    connect(m_base, &doc::DocumentBase::modelChanged, this, [this] {
        if (m_scanCompared) {
            displayScan();
        }
        if (!m_flatId.isNull()) {
            toggleFlatPattern();
        } else {
            sync();
        }
    });
    sync();
}

DocumentView::~DocumentView() {
    if (m_viewer) {
        m_viewer->setInput(nullptr);
    }
}

bool DocumentView::hasGeometry() const {
    if (m_assembly) {
        const auto& components = m_assembly->model().components;
        return std::any_of(components.begin(), components.end(), [](const assembly::Component& c) { return c.part; });
    }
    return m_document && (!m_document->model().bodies.empty() || m_document->model().scan);
}

static std::vector<Handle(AIS_InteractiveObject)> bendMarkers(const doc::PartModel& model) {
    std::vector<Handle(AIS_InteractiveObject)> marks;
    for (const auto& f : model.features) {
        if (!f.routed || f.routed->bends.empty()) continue;
        if (std::ranges::none_of(model.bodies, [&](const auto& b) { return b.feature == f.id && b.visible; }))
            continue;
        for (const auto& bend : f.routed->bends) {
            auto mark = pointMarker(bend.at, Quantity_Color(1., .23, .04, Quantity_TOC_sRGB));
            mark->SetZLayer(Graphic3d_ZLayerId_Topmost);
            marks.push_back(mark);
        }
    }
    return marks;
}

void DocumentView::showAssembly(const assembly::AssemblyModel& model) {
    const Handle(AIS_InteractiveContext)& ctx = m_viewer->context();
    auto shown = [&model](const QUuid& id) {
        const assembly::Component* c = model.component(id);
        return c && !c->suppressed && c->part;
    };
    for (auto it = m_objects.begin(); it != m_objects.end();) {
        if (!shown(it->first) || it->second.part != model.component(it->first)->shownPart()) {
            for (const auto& block : it->second.areas) ctx->Remove(block, false);
            for (const auto& print : it->second.prints) m_viewer->remove(print);
            m_viewer->remove(it->second.object);
            it = m_objects.erase(it);
        } else {
            ++it;
        }
    }
    for (const assembly::Component& c : model.components) {
        if (c.suppressed || !c.part) {
            continue;
        }
        const gp_Trsf placement = c.shown(); // moved by the exploded view shown
        const bool visible = !c.hidden;
        auto it = m_objects.find(c.id);
        if (it == m_objects.end()) {
            Entry entry;
            entry.part = c.shownPart();
            entry.placement = placement;
            entry.visible = visible;
            entry.transparent = c.transparent;
            putBoardExtras(entry);
            Handle(AIS_ColoredShape) prs = partPresentation(*c.shownPart(), ctx);
            entry.shape = prs->Shape();
            prs->SetLocalTransformation(placement);
            entry.object = prs;
            if (visible) {
                m_viewer->display(entry.object, false);
                if (c.transparent) {
                    ctx->SetTransparency(entry.object, 0.7, false);
                }
            }
            m_objects.emplace(c.id, entry);
            continue;
        }
        Entry& entry = it->second;
        if (!sameTrsf(entry.placement, placement)) {
            entry.placement = placement;
            ctx->SetLocation(entry.object, TopLoc_Location(placement));
            for (const auto& block : entry.areas) ctx->SetLocation(block, TopLoc_Location(placement));
            for (const auto& print : entry.prints) ctx->SetLocation(print, TopLoc_Location(placement));
        }
        if ((entry.visible && !entry.transparent) != (visible && !c.transparent)) { // the board would not be seen through its copper
            for (const auto& print : entry.prints) {
                if (visible && !c.transparent) m_viewer->displayPlain(print);
                else ctx->Erase(print, false);
            }
        }
        if (entry.visible != visible) {
            for (const auto& block : entry.areas) {
                if (visible) ctx->Display(block, AIS_Shaded, -1, false);
                else ctx->Erase(block, false);
            }
            entry.visible = visible;
            if (visible) {
                m_viewer->display(entry.object, false);
            } else {
                ctx->Erase(entry.object, false);
            }
        }
        if (entry.transparent != c.transparent) {
            entry.transparent = c.transparent;
            if (c.transparent) {
                ctx->SetTransparency(entry.object, 0.7, false);
            } else {
                ctx->UnsetTransparency(entry.object, false);
            }
        }
    }
    syncExplodeLines(model);
    if (!m_fitted && hasGeometry() && m_viewer->isGlReady()) {
        m_fitted = true;
        m_viewer->setStandardView(render::StandardView::Isometric);
    }
    m_viewer->applyScene(model.scene);
    m_viewer->updateGround();
    m_viewer->redraw();
}

void DocumentView::syncExplodeLines(const assembly::AssemblyModel& model) {
    if (model.explodeLines == m_explodeShown) {
        return;
    }
    for (const auto& lines : m_explodeLines) {
        m_viewer->remove(lines);
    }
    m_explodeLines.clear();
    m_explodeShown = model.explodeLines;
    BRep_Builder builder;
    std::map<std::pair<bool, QRgb>, TopoDS_Compound> looks; // all of one look together
    for (const assembly::ExplodeLine& l : m_explodeShown) {
        if (l.from.Distance(l.to) <= 1e-6) {
            continue;
        }
        TopoDS_Compound& all = looks[{l.isCable, l.colour.value_or(QColor(217, 115, 26)).rgb()}];
        if (all.IsNull()) {
            builder.MakeCompound(all);
        }
        builder.Add(all, BRepBuilderAPI_MakeEdge(l.from, l.to).Edge());
    }
    for (const auto& [look, all] : looks) {
        const auto& [isCable, rgb] = look;
        const Quantity_Color color(qRed(rgb) / 255.0, qGreen(rgb) / 255.0, qBlue(rgb) / 255.0, Quantity_TOC_sRGB);
        Handle(AIS_Shape) prs = new AIS_Shape(all);
        prs->SetColor(color);
        prs->Attributes()->SetWireAspect(
            new Prs3d_LineAspect(color, isCable ? Aspect_TOL_SOLID : Aspect_TOL_DOTDASH, isCable ? 3.0 : 1.5));
        m_viewer->showOverlay(prs, false);
        m_explodeLines.push_back(prs);
    }
}

void DocumentView::toggleFlatPattern(const QUuid& id) {
    if (!m_document || (id.isNull() && m_flatId.isNull())) {
        return;
    }
    if (!m_bendLines.IsNull()) {
        m_viewer->remove(m_bendLines);
        m_bendLines.Nullify();
    }
    const auto* f = m_document->model().feature(id);
    if (id == m_flatId || !f || !f->after || !f->after->flat) {
        m_flatId = {};
        setBodiesOverride(std::nullopt);
        return;
    }
    m_flatId = id;
    const auto& flat = *f->after->flat;
    doc::Body body;
    body.id = id;
    body.named = flat.blank;
    body.shape = flat.blank.shape;
    setBodiesOverride(std::vector<doc::Body>{body});
    BRep_Builder builder;
    TopoDS_Compound lines;
    builder.MakeCompound(lines);
    for (const auto& line : flat.lines) {
        builder.Add(lines, BRepBuilderAPI_MakeEdge(line.a, line.b).Edge());
    }
    auto grain = flat.axes.XDirection();
    grain.Rotate(flat.axes.Axis(), flat.grain * std::numbers::pi / 180);
    GProp_GProps props;
    kernel::volumeProperties(body.shape, props);
    const auto c = props.CentreOfMass();
    const gp_Vec d(grain);
    const auto tip = c.Translated(8 * d);
    builder.Add(lines, BRepBuilderAPI_MakeEdge(c.Translated(-8 * d), tip).Edge());
    for (double sign : {-1., 1.}) {
        const auto wing = tip.Translated(-3 * d + sign * d.Crossed(flat.axes.Direction()));
        builder.Add(lines, BRepBuilderAPI_MakeEdge(tip, wing).Edge());
    }
    Handle(AIS_Shape) marks = new AIS_Shape(lines);
    marks->SetColor(Quantity_Color(0.9, 0.4, 0.1, Quantity_TOC_sRGB));
    marks->SetWidth(2);
    m_viewer->showOverlay(marks, true);
    m_bendLines = marks;
    m_viewer->fitAll();
}

void DocumentView::setBodiesOverride(std::optional<std::vector<doc::Body>> bodies) {
    m_override = bodies ? std::make_shared<const std::vector<doc::Body>>(std::move(*bodies)) : nullptr;
    sync();
}

void DocumentView::sync() {
    if (m_assembly) {
        if (m_assembly->dragging() && !m_assembly->model().contextBuilds.empty()) {
            auto preview = m_assembly->model();
            assembly::previewRoutes(preview);
            showAssembly(preview);
        } else {
            showAssembly(m_assembly->model());
        }
        return;
    }
    const doc::PartModel& model = m_document->model();
    if (model.scan != m_scan) {
        displayScan();
    }
    const Handle(AIS_InteractiveContext)& ctx = m_viewer->context();
    const std::vector<doc::Body>& bodies = m_override ? *m_override : model.bodies;
    const bool changed = m_finishes != model.scene.finishes;
    if (changed) {
        m_finishes = model.scene.finishes;
    }
    auto shown = [&bodies](const QUuid& id) {
        return std::any_of(bodies.begin(), bodies.end(), [&id](const doc::Body& b) { return b.id == id; });
    };

    // Drop objects whose body is gone.
    for (auto it = m_objects.begin(); it != m_objects.end();) {
        if (!shown(it->first)) {
            m_viewer->remove(it->second.object);
            it = m_objects.erase(it);
        } else {
            ++it;
        }
    }

    for (const doc::Body& body : bodies) {
        auto it = m_objects.find(body.id);
        const std::optional<QColor> color = body.color ? body.color : model.color;
        const bool rebuild = it == m_objects.end() || !it->second.shape.IsSame(body.shape) ||
                             it->second.color != color || it->second.faceColors != body.faceColors || changed;
        if (rebuild) {
            if (it != m_objects.end()) {
                m_viewer->remove(it->second.object);
                m_objects.erase(it);
            }
            Entry entry;
            entry.shape = body.shape;
            entry.color = color;
            entry.faceColors = body.faceColors;
            entry.visible = body.visible;
            if (body.faceColors.empty() && model.scene.finishes.empty()) {
                Handle(AIS_Shape) shape = new AIS_Shape(body.shape);
                if (color) {
                    shape->SetColor(toOcct(*color));
                    keepEdgeColor(shape->Attributes(), ctx);
                }
                entry.object = shape;
            } else {
                Handle(AIS_ColoredShape) shape = new AIS_ColoredShape(body.shape);
                if (color) {
                    shape->SetColor(toOcct(*color));
                }
                paintFaces(shape, doc::coloredFaces(body), ctx);
                finishBody(shape, model.scene, body, ctx);
                keepEdgeColor(shape->Attributes(), ctx);
                entry.object = shape;
            }
            if (body.isSurface()) {
                const auto& drawer = entry.object->Attributes();
                drawer->SetupOwnShadingAspect(ctx->DefaultDrawer());
                drawer->ShadingAspect()->Aspect()->SetFaceCulling(Graphic3d_TypeOfBackfacingModel_DoubleSided);
            }
            if (body.visible) {
                m_viewer->display(entry.object, false);
            }
            m_objects.emplace(body.id, entry);
            continue;
        }
        Entry& entry = it->second;
        if (entry.visible != body.visible) {
            entry.visible = body.visible;
            if (body.visible) {
                m_viewer->display(entry.object, false);
            } else {
                ctx->Erase(entry.object, false);
                m_viewer->redraw();
            }
        }
    }

    for (const auto& block : m_areas) ctx->Remove(block, false);
    m_areas = boardAreaBlocks(model, m_print.areas);
    for (const auto& block : m_areas) ctx->Display(block, AIS_Shaded, -1, false);

    std::vector<doc::PartModel::PlacedPrint> prints;
    if (!m_override && std::ranges::any_of(model.features, [&](const doc::Feature& f) { // each on its own board
            const doc::Body* plate = f.board ? model.body(f.body) : nullptr;
            return plate && plate->visible;
        })) {
        prints = model.prints;
    }
    if (!std::ranges::equal(prints, m_printsOf, {}, &doc::PartModel::PlacedPrint::print, &doc::PartModel::PlacedPrint::print)) {
        doc::PartModel only;
        only.prints = prints;
        for (const auto& print : m_prints) m_viewer->remove(print);
        m_prints = boardPrints(only, m_print);
        for (const auto& print : m_prints) m_viewer->displayPlain(print);
        m_printsOf = std::move(prints);
    }

    // Finished sketches: rebuilt each time (cheap), the one being edited is left to the editor.
    for (auto& [id, prs] : m_sketches) {
        m_viewer->remove(prs);
    }
    m_sketches.clear();
    const bool dark = currentTheme() == ThemeKind::Dark;
    for (const doc::SketchFeature& f : model.sketches) {
        if (!f.visible || f.id == m_editingSketch) {
            continue;
        }
        Handle(render::SketchPresentation) prs = new render::SketchPresentation(f.plane);
        prs->setDrawing(inactiveSketchDrawing(f.sketch, dark));
        m_viewer->showOverlay(prs, false);
        m_sketches.emplace(f.id, prs);
    }

    // Reference planes: see-through squares about the model, never picked (rebuilt each time).
    for (const Handle(AIS_InteractiveObject)& prs : m_planes) {
        m_viewer->remove(prs);
    }
    m_planes.clear();
    for (const auto& mark : bendMarkers(model)) {
        m_viewer->showOverlay(mark, true, false);
        m_planes.push_back(mark);
    }
    if (!model.planes.empty() || !model.axes.empty() || !model.points.empty() || !model.csystems.empty() ||
        !model.connections.empty()) {
        Bnd_Box box;
        bounds(box);
        const Quantity_Color fill(0.47, 0.63, 0.86, Quantity_TOC_sRGB);
        const Quantity_Color edge(0.25, 0.42, 0.70, Quantity_TOC_sRGB);
        for (const doc::BuiltPlane& p : model.planes) {
            Handle(AIS_Shape) prs = planeSquare(p.axes, box, fill, edge);
            m_viewer->showOverlay(prs, false, false);
            m_viewer->context()->SetDisplayMode(prs, AIS_Shaded, false);
            m_viewer->context()->SetTransparency(prs, 0.85, false);
            m_planes.push_back(prs);
        }
        // Axes, points and coordinate systems often lie inside the model (down a hole, at a
        // centre of mass): drawn over it, so they never get lost.
        for (const doc::BuiltAxis& a : model.axes) {
            Handle(AIS_Shape) prs = axisLine(a.axis, box, edge);
            m_viewer->showOverlay(prs, true, false);
            m_planes.push_back(prs);
        }
        for (const doc::BuiltPoint& p : model.points) {
            Handle(AIS_Shape) prs = pointMarker(p.point, edge);
            m_viewer->showOverlay(prs, true, false);
            m_planes.push_back(prs);
        }
        for (const doc::BuiltCsys& c : model.csystems) {
            Handle(AIS_InteractiveObject) prs = csysMarker(c.axes, box);
            m_viewer->showOverlay(prs, true, false);
            m_planes.push_back(prs);
        }
        for (const doc::BuiltConnection& c : model.connections) {
            if (!c.owner.isNull()) continue; // a board has many: they are shown when somebody asks for them
            Handle(AIS_InteractiveObject) prs = new ConnectionMarker(c, box, ConnectionMarker::standardColor(), pinNumbersShown());
            m_viewer->showOverlay(prs, true, false);
            m_planes.push_back(prs);
        }
    }
    // Curves (helices, spirals, projected and intersection curves): solid lines, hidden by the
    // model like its own edges, so a spring swept along a helix covers it.
    for (const doc::BuiltCurve& c : model.curves) {
        const Quantity_Color color(0.85, 0.42, 0.12, Quantity_TOC_sRGB);
        Handle(AIS_Shape) prs = new AIS_Shape(c.shape);
        prs->SetColor(color);
        prs->Attributes()->SetWireAspect(new Prs3d_LineAspect(color, Aspect_TOL_SOLID, 2.0));
        m_viewer->showOverlay(prs, false);
        m_planes.push_back(prs);
    }
    // Cosmetic threads, at the mouth of each tapped hole (hidden by the model further down).
    for (const doc::BuiltThread& t : model.threads) {
        if (!t.cosmetic) {
            continue;
        }
        Handle(AIS_Shape) prs = threadMarker(t, Quantity_Color(0.30, 0.30, 0.34, Quantity_TOC_sRGB));
        m_viewer->showOverlay(prs, false);
        m_planes.push_back(prs);
    }

    if (!m_fitted && (!model.bodies.empty() || model.scan) && m_viewer->isGlReady()) {
        m_fitted = true;
        m_viewer->setStandardView(render::StandardView::Isometric);
    }
    m_viewer->applyScene(model.scene);
    m_viewer->updateGround();
    m_viewer->redraw();
}

// What is seen of a component beside its bodies.
void DocumentView::putBoardExtras(Entry& entry) {
    entry.areas = boardAreaBlocks(*entry.part, m_print.areas);
    const auto marks = bendMarkers(*entry.part);
    entry.areas.insert(entry.areas.end(), marks.begin(), marks.end());
    for (const auto& block : entry.areas) {
        block->SetLocalTransformation(entry.placement);
        if (entry.visible) m_viewer->context()->Display(block, AIS_Shaded, -1, false);
    }
    entry.prints = boardPrints(*entry.part, m_print);
    for (const auto& print : entry.prints) {
        print->SetLocalTransformation(entry.placement);
        if (entry.visible && !entry.transparent) m_viewer->displayPlain(print); // the board would not be seen through its copper
    }
}

void DocumentView::refreshPrints() {
    if (!m_viewer || m_print == printShown()) {
        return;
    }
    m_print = printShown();
    m_printsOf.clear();
    for (const auto& print : m_prints) m_viewer->remove(print);
    m_prints.clear();
    for (auto& [id, entry] : m_objects) {
        if (entry.part && !entry.part->prints.empty()) {
            for (const auto& print : entry.prints) m_viewer->remove(print);
            for (const auto& block : entry.areas) m_viewer->remove(block);
            putBoardExtras(entry);
        }
    }
    sync();
}

void DocumentView::setEditingSketch(const QUuid& id) {
    if (id != m_editingSketch) {
        m_editingSketch = id;
        sync();
    }
}

void DocumentView::showDefaultPlanes(bool on) {
    for (const Handle(AIS_InteractiveObject)& prs : m_defaultPlanes) {
        m_viewer->remove(prs);
    }
    m_defaultPlanes.clear();
    if (!on || !m_document) {
        return;
    }
    Bnd_Box box;
    const bool empty = !bounds(box);
    const Quantity_Color fill(0.47, 0.63, 0.86, Quantity_TOC_sRGB);
    const Quantity_Color edge(0.25, 0.42, 0.70, Quantity_TOC_sRGB);
    for (int i = 0; i < 3; ++i) {
        const gp_Ax3 axes = referencePlane(i);
        Handle(AIS_Shape) prs = planeSquare(axes, box, fill, edge);
        m_viewer->display(prs, false);
        m_viewer->context()->SetDisplayMode(prs, AIS_Shaded, false);
        prs->Attributes()->SetFaceBoundaryDraw(true);
        m_viewer->context()->SetTransparency(prs, 0.85, false);
        // Behind the model, so that its faces stay the first to be picked.
        m_viewer->context()->SetZLayer(prs, Graphic3d_ZLayerId_BotOSD);
        m_viewer->context()->Redisplay(prs, false);
        m_defaultPlanes.push_back(prs);
    }
    for (int i = 0; i < 3; ++i) { // the names, at a corner of each
        double x0 = -50, y0 = -50, z0 = -50, x1 = 50, y1 = 50, z1 = 50;
        TopoDS_Shape square = Handle(AIS_Shape)::DownCast(m_defaultPlanes[static_cast<size_t>(i)])->Shape();
        Bnd_Box around;
        BRepBndLib::Add(square, around);
        around.Get(x0, y0, z0, x1, y1, z1);
        const gp_Ax3 axes = referencePlane(i);
        const gp_Vec x(axes.XDirection()), y(axes.YDirection());
        const gp_Pnt middle((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
        const double half = std::sqrt(around.SquareExtent() / 8.0) * 0.97;
        Handle(AIS_TextLabel) name = new AIS_TextLabel();
        const QByteArray utf8 = referencePlaneName(i).toUtf8();
        name->SetText(TCollection_ExtendedString(utf8.constData(), true));
        name->SetPosition(middle.Translated(-x * half + y * half));
        name->SetFont(QApplication::font().family().toUtf8().constData());
        name->SetHeight(14);
        name->SetVJustification(Graphic3d_VTA_TOP);
        name->SetColor(currentTheme() == ThemeKind::Dark ? Quantity_Color(0.75, 0.85, 1.0, Quantity_TOC_sRGB) : edge);
        m_viewer->showOverlay(name, true, false);
        m_defaultPlanes.push_back(name);
    }
    if (empty && m_document->model().sketches.empty() && !m_document->model().scan) {
        m_viewer->setStandardView(render::StandardView::Isometric);
    }
}

int DocumentView::defaultPlaneOf(const Handle(AIS_InteractiveObject)& object) const {
    for (size_t i = 0; i < std::min<size_t>(3, m_defaultPlanes.size()); ++i) {
        if (m_defaultPlanes[i] == object) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

QUuid DocumentView::bodyOf(const Handle(AIS_InteractiveObject)& object) const {
    for (const auto& [id, entry] : m_objects) {
        if (entry.object == object) {
            return id;
        }
    }
    return {};
}

Handle(AIS_InteractiveObject) DocumentView::objectOf(const QUuid& body) const {
    const auto it = m_objects.find(body);
    return it == m_objects.end() ? Handle(AIS_InteractiveObject)() : it->second.object;
}

bool DocumentView::bounds(Bnd_Box& box) const {
    box.SetVoid();
    if (m_assembly) {
        for (const auto& [id, entry] : m_objects) {
            if (entry.visible && !entry.shape.IsNull()) {
                Bnd_Box part;
                BRepBndLib::Add(entry.shape, part);
                box.Add(part.Transformed(entry.placement));
            }
        }
        return !box.IsVoid();
    }
    for (const doc::Body& body : m_document->model().bodies) {
        if (body.visible && !body.shape.IsNull()) {
            BRepBndLib::Add(body.shape, box);
        }
    }
    return !box.IsVoid();
}

QList<QUuid> DocumentView::selectedBodies() const {
    QList<QUuid> ids;
    if (!m_viewer) {
        return ids;
    }
    for (const render::OcctViewer::Pick& pick : m_viewer->selection()) {
        const QUuid id = bodyOf(pick.object);
        if (!id.isNull() && !ids.contains(id)) {
            ids << id;
        }
    }
    return ids;
}

void DocumentView::setSection(const std::optional<SectionSpec>& spec) {
    m_section = spec;
    previewSection(spec);
}

void DocumentView::previewSection(const std::optional<SectionSpec>& spec) {
    if (spec) {
        m_viewer->setSection(spec->plane(), spec->cap);
    } else {
        m_viewer->clearSection();
    }
}

void DocumentView::selectBodies(const QList<QUuid>& ids) {
    const Handle(AIS_InteractiveContext)& ctx = m_viewer->context();
    ctx->ClearSelected(false);
    for (const QUuid& id : ids) {
        const auto it = m_objects.find(id);
        if (it != m_objects.end() && it->second.visible) {
            ctx->AddOrRemoveSelected(it->second.object, false);
        }
    }
    m_viewer->redraw();
}

} // namespace bl::ui
