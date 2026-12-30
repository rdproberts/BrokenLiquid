#include "ui/board/FormSketch.h"

#include "board/LayoutLook.h"
#include "board/LayoutScene.h"
#include "doc/Rebuild.h"
#include "render/OcctViewer.h"
#include "render/SketchPresentation.h"
#include "ui/DocumentView.h"
#include "ui/Theme.h"
#include "ui/board/BoardPage.h"
#include "ui/board/LayoutView.h"

#include <Graphic3d_ArrayOfSegments.hxx>
#include <Graphic3d_ArrayOfTriangles.hxx>
#include <Graphic3d_AspectFillArea3d.hxx>
#include <Graphic3d_AspectLine3d.hxx>
#include <Graphic3d_Group.hxx>
#include <Prs3d_Presentation.hxx>

#include <numbers>

namespace bl::ui {
namespace {

constexpr double kBehind = -0.02; // mm: under the lines of the sketch
constexpr int kMostNames = 150;   // more of them would hide the board

class PartsBehind : public AIS_InteractiveObject {
    DEFINE_STANDARD_RTTI_INLINE(PartsBehind, AIS_InteractiveObject)
public:
    std::vector<gp_Pnt> triangles, segments; // three and two for each
    Quantity_Color colour;

    void line(gp_Pnt a, gp_Pnt b) { segments.insert(segments.end(), {a, b}); }
    bool AcceptDisplayMode(const int mode) const override { return mode == 0; }

protected:
    void Compute(const Handle(PrsMgr_PresentationManager)&, const Handle(Prs3d_Presentation)& prs, const int mode) override {
        if (mode != 0) {
            return;
        }
        if (!triangles.empty()) {
            Handle(Graphic3d_ArrayOfTriangles) array = new Graphic3d_ArrayOfTriangles(static_cast<int>(triangles.size()));
            for (const gp_Pnt& p : triangles) {
                array->AddVertex(p);
            }
            Handle(Graphic3d_AspectFillArea3d) aspect = new Graphic3d_AspectFillArea3d();
            aspect->SetInteriorStyle(Aspect_IS_SOLID);
            aspect->SetShadingModel(Graphic3d_TypeOfShadingModel_Unlit);
            aspect->SetInteriorColor(Quantity_ColorRGBA(colour, 0.35f));
            aspect->SetAlphaMode(Graphic3d_AlphaMode_Blend);
            Handle(Graphic3d_Group) group = prs->NewGroup();
            group->SetGroupPrimitivesAspect(aspect);
            group->AddPrimitiveArray(array);
        }
        if (!segments.empty()) {
            Handle(Graphic3d_ArrayOfSegments) array = new Graphic3d_ArrayOfSegments(static_cast<int>(segments.size()));
            for (const gp_Pnt& p : segments) {
                array->AddVertex(p);
            }
            Handle(Graphic3d_Group) group = prs->NewGroup();
            group->SetGroupPrimitivesAspect(new Graphic3d_AspectLine3d(colour, Aspect_TOL_SOLID, 1.0f));
            group->AddPrimitiveArray(array);
        }
    }
    void ComputeSelection(const Handle(SelectMgr_Selection)&, const int) override {}
};

Quantity_Color colourOf(const QColor& c) { return Quantity_Color(c.redF(), c.greenF(), c.blueF(), Quantity_TOC_sRGB); }

// A little of the background in it, so that the sketch stands out.
QColor pale() {
    const ThemeColors c = themeColors(currentTheme());
    const auto mix = [](int a, int b) { return (3 * a + 2 * b) / 5; };
    return {mix(c.textMuted.red(), c.viewportBottom.red()), mix(c.textMuted.green(), c.viewportBottom.green()), mix(c.textMuted.blue(), c.viewportBottom.blue())};
}

} // namespace

Handle(AIS_InteractiveObject) partsBehind(const board::LayoutScene& layout, const QColor& colour, bool texts) {
    using planar::Point;
    Handle(PartsBehind) out = new PartsBehind();
    out->colour = colourOf(colour);
    const auto at = [](double x, double y) { return gp_Pnt(x * 1e-6, y * 1e-6, kBehind); };
    const auto place = [&](Point p) { return at(static_cast<double>(p.x), static_cast<double>(p.y)); };
    const auto loop = [&](const std::vector<gp_Pnt>& points, bool filled) {
        for (std::size_t i = 0; i < points.size(); ++i) {
            out->line(points[i], points[(i + 1) % points.size()]);
            if (filled && i > 1) {
                out->triangles.insert(out->triangles.end(), {points[0], points[i - 1], points[i]});
            }
        }
    };
    const auto round = [&](Point centre, double radius) {
        std::vector<gp_Pnt> points;
        for (int i = 0; i < 16; ++i) {
            const double angle = i * std::numbers::pi / 8.0;
            points.push_back(at(static_cast<double>(centre.x) + radius * std::cos(angle), static_cast<double>(centre.y) + radius * std::sin(angle)));
        }
        return points;
    };
    for (const board::Placement& part : layout.design().layout.placements) {
        for (const int number : layout.scene().of(part.id)) {
            const board::Shape& shape = layout.scene().shape(number);
            const auto layer = board::boardLayer(shape.layer);
            const bool copper = layer && layer->kind == board::LayerKind::Copper;
            if (!layer || !(copper || layer->kind == board::LayerKind::Silkscreen || layer->kind == board::LayerKind::Courtyard)) {
                continue;
            }
            if (const auto* s = std::get_if<board::Stroke>(&shape.figure)) {
                if (s->from == s->to) {
                    loop(round(s->from, 0.5 * static_cast<double>(s->width)), copper);
                } else {
                    out->line(place(s->from), place(s->to));
                }
            } else if (const auto* b = std::get_if<board::Bend>(&shape.figure)) {
                const Point way = b->start - b->centre;
                const int steps = std::max(2, static_cast<int>(std::abs(b->sweep) * 4.0));
                gp_Pnt last = place(b->start);
                for (int i = 1; i <= steps; ++i) {
                    const double turn = b->sweep * i / steps, c = std::cos(turn), sine = std::sin(turn), x = static_cast<double>(way.x), y = static_cast<double>(way.y);
                    const gp_Pnt next = at(static_cast<double>(b->centre.x) + x * c - y * sine, static_cast<double>(b->centre.y) + x * sine + y * c);
                    out->line(last, next);
                    last = next;
                }
            } else if (const auto* r = std::get_if<board::Rounded>(&shape.figure)) {
                const double c = std::cos(r->angle), sine = std::sin(r->angle);
                std::vector<gp_Pnt> points;
                for (const auto& [x, y] : {std::pair(-0.5, -0.5), {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}}) {
                    const double px = x * static_cast<double>(r->size.x), py = y * static_cast<double>(r->size.y);
                    points.push_back(at(static_cast<double>(r->centre.x) + px * c - py * sine, static_cast<double>(r->centre.y) + px * sine + py * c));
                }
                loop(points, copper);
            } else if (texts || layer->kind != board::LayerKind::Silkscreen) {
                for (const auto& ring : std::get<board::Filled>(shape.figure).rings) {
                    std::vector<gp_Pnt> points;
                    for (const Point p : ring) {
                        points.push_back(place(p));
                    }
                    loop(points, false);
                }
            }
        }
    }
    if (out->segments.empty()) {
        return {};
    }
    return out;
}

FormHost::FormHost(CommandHost& window, DocumentView* sketches) : m_window(window), m_sketches(sketches) {}
DocumentView* FormHost::activeView() { return static_cast<DocumentView*>(m_sketches.data()); }
doc::Document* FormHost::activeDocument() { return m_sketches ? activeView()->document() : nullptr; }

FormSketch::FormSketch(CommandHost& window, BoardPage* page, doc::SketchFeature sketch, bool isNew, std::optional<board::KeepOut> keepOut)
    : FormHostFirst{FormHost(window, page->sketchView())}, SketchEditor(FormHostFirst::sketches, std::move(sketch), isNew), m_window(window), m_page(page), m_new(isNew),
      m_keepOut(std::move(keepOut)) {}

FormSketch::~FormSketch() = default;

void FormSketch::start() {
    DocumentView* view = m_page ? m_page->sketchView() : nullptr;
    if (!view) {
        return;
    }
    render::OcctViewer* viewer = view->viewer();
    const board::LayoutScene& layout = m_page->layout()->layout().layout();
    const board::Design& design = layout.design();
    const bool named = design.layout.placements.size() <= kMostNames;
    if (const Handle(AIS_InteractiveObject) parts = partsBehind(layout, pale(), !named); !parts.IsNull()) {
        m_behind.push_back(parts);
        if (named) {
            render::Drawing2d names;
            for (const board::Placement& p : design.layout.placements) {
                const board::Component* c = board::component(design.circuit, p.component);
                const QString name = c ? board::referenceOf(design.circuit, *c, p.path) : QString();
                planar::Bounds box;
                box.add(p.place.at);
                for (const planar::Point corner : layout.parts().courtyard(p)) {
                    box.add(corner);
                }
                // In a large part, above a small one: over its pads nobody could read it.
                const bool inside = std::min(box.high.x - box.low.x, box.high.y - box.low.y) >= 5 * planar::kPerMm;
                const double x = 0.5 * planar::toMm(box.low.x + box.high.x), y = inside ? 0.5 * planar::toMm(box.low.y + box.high.y) : planar::toMm(box.high.y) + 1.0;
                names.labels.push_back({.at = gp_Pnt2d(x, y),
                                        .text = TCollection_ExtendedString(reinterpret_cast<const char16_t*>(name.utf16())),
                                        .color = colourOf(themeColors(currentTheme()).textMuted),
                                        .height = 12.0f});
            }
            Handle(render::SketchPresentation) labels = new render::SketchPresentation(gp_Ax3(gp_Pnt(0, 0, kBehind), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0)));
            labels->setDrawing(std::move(names));
            m_behind.push_back(labels);
        }
    }
    for (const auto& object : m_behind) {
        viewer->showOverlay(object, false);
    }
    SketchEditor::start();
    if (!m_behind.empty() || view->document()->model().sketches.size() > (m_new ? 0u : 1u)) { // with a new sketch too: all of it is to be seen
        viewer->normalTo(doc::standardPlane(0), true);
    }
}

void FormSketch::add(board::Design& design) const {
    if (!m_new) {
        return;
    }
    if (!m_keepOut) {
        design.form.outline = sketchId();
        return;
    }
    board::KeepOut k = *m_keepOut;
    k.id = sketchId();
    k.name = sketchName();
    design.layout.keepOuts.put(std::move(k));
}

bool FormSketch::accept() {
    const bool nothing = m_new && sketch().curves().empty();
    board::BoardDocument* document = m_page ? m_page->layout()->document() : nullptr;
    if (nothing || !document) {
        SketchEditor::cancel();
        m_window.showStatus(m_keepOut ? tr("Nothing was drawn, so there is no new keep-out.") : tr("Nothing was drawn, so there is no outline yet."), 6000);
    } else {
        document->form().next([this](board::Design& design) { add(design); });
        SketchEditor::accept();
        document->form().next({});
        // What is wrong with it is said at once, and stays marked in the layout.
        for (const board::Finding& f : board::formFindings(document->design())) {
            if (f.item == sketchId()) {
                m_window.showStatus(f.text, 12000);
                break;
            }
        }
    }
    const QUuid id = nothing || !document ? QUuid() : sketchId();
    leave();
    if (m_page && !id.isNull()) {
        m_page->layout()->setSelection({id}); // so that what it forbids stands beside it
    }
    return true;
}

void FormSketch::cancel() {
    SketchEditor::cancel();
    leave();
}

void FormSketch::leave() {
    if (!m_page) {
        return;
    }
    for (const auto& object : m_behind) {
        m_page->sketchView()->viewer()->remove(object);
    }
    m_behind.clear();
    m_page->sketchView()->viewer()->clearTemporary();
    m_page->sketchView()->viewer()->setSelectionFilter(true, true, true);
    m_page->showSketches(false);
}

void FormSketch::putInto(board::Design& design) const {
    auto now = std::make_shared<doc::PartModel>(design.form.sketches ? *design.form.sketches : doc::PartModel());
    SketchEditor::putInto(*now);
    if (m_new) { // the document does this when it is accepted
        doc::Feature entry;
        entry.id = sketchId();
        entry.type = doc::FeatureType::Sketch;
        now->features.push_back(entry);
    }
    design.form.sketches = std::move(now);
    add(design);
}

} // namespace bl::ui
