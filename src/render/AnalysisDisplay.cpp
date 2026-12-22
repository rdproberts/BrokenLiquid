#include "render/AnalysisDisplay.h"

#include <AIS_ColoredShape.hxx>
#include <AIS_Triangulation.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRep_Builder.hxx>
#include <Graphic3d_Texture2D.hxx>
#include <Graphic3d_TextureParams.hxx>
#include <Image_PixMap.hxx>
#include <Poly_Triangulation.hxx>
#include <Prs3d_PointAspect.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::render {
namespace {

Quantity_Color rgb(const QColor& c) {
    return {c.redF(), c.greenF(), c.blueF(), Quantity_TOC_sRGB};
}

Handle(AIS_Shape) lines(const TopoDS_Compound& shape) {
    Handle(AIS_Shape) display = new AIS_Shape(shape);
    display->SetColor(Quantity_NOC_ORANGERED);
    display->SetWidth(2);
    display->SetDisplayMode(AIS_WireFrame);
    return display;
}

} // namespace

QColor scaleColor(double fraction) {
    const auto hue = static_cast<float>((1 - std::clamp(fraction, 0.0, 1.0)) * 2 / 3);
    return QColor::fromHsvF(hue, 0.9f, 0.95f);
}

QColor draftColor(size_t group) {
    static const QColor colors[] = {QColor(33, 179, 97), QColor(223, 63, 65),
                                    QColor(242, 178, 32), QColor(99, 73, 211)};
    return colors[group];
}

Handle(AIS_InteractiveObject) zebra(const TopoDS_Shape& shape, int width, double degrees) {
    // Spherical texture coordinates follow the reflection as the part turns.
    // Keep the environment local to the preview so the viewer's lighting stays intact.
    constexpr int size = 512;
    const double radians = degrees * std::numbers::pi / 180;
    const double dx = std::cos(radians), dy = std::sin(radians);
    Handle(Image_PixMap) image = new Image_PixMap;
    image->InitTrash(Image_Format_RGB, size, size);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const double t = ((x - size / 2) * dx + (y - size / 2) * dy) / width;
            image->SetPixelColor(x, y, Quantity_Color((static_cast<int>(std::floor(t)) % 2) != 0
                                                          ? Quantity_NOC_WHITE : Quantity_NOC_BLACK));
        }
    }
    Handle(Graphic3d_Texture2D) texture = new Graphic3d_Texture2D(image);
    texture->GetParams()->SetGenMode(Graphic3d_TOTM_SPHERE, {}, {});
    texture->GetParams()->SetModulate(false);
    Handle(AIS_Shape) display = new AIS_Shape(shape);
    display->SetDisplayMode(AIS_Shaded);
    display->Attributes()->SetupOwnShadingAspect();
    auto aspect = display->Attributes()->ShadingAspect()->Aspect();
    aspect->SetTextureMap(texture);
    aspect->SetTextureMapOn();
    return display;
}

Handle(AIS_InteractiveObject) colorMap(const kernel::Field& field) {
    const int nodes = static_cast<int>(field.points.size());
    const int count = static_cast<int>(field.triangles.size());
    Handle(Poly_Triangulation) mesh = new Poly_Triangulation(nodes, count, false);
    Handle(NCollection_HArray1<int>) colors = new NCollection_HArray1<int>(1, nodes);
    const double span = field.maximum - field.minimum;
    for (int i = 0; i < nodes; ++i) {
        mesh->SetNode(i + 1, field.points[i]);
        const double t = span > 1e-12 ? (field.values[i] - field.minimum) / span : 0.5;
        const auto c = rgb(scaleColor(t));
        colors->SetValue(i + 1, static_cast<int>(0xff000000u | (int(c.Blue() * 255) << 16)
                                                | (int(c.Green() * 255) << 8) | int(c.Red() * 255)));
    }
    for (int i = 0; i < count; ++i) {
        const auto& t = field.triangles[i];
        mesh->SetTriangle(i + 1, Poly_Triangle(t[0] + 1, t[1] + 1, t[2] + 1));
    }
    Handle(AIS_Triangulation) display = new AIS_Triangulation(mesh);
    display->SetColors(colors);
    return display;
}

Handle(AIS_InteractiveObject) draftMap(const TopoDS_Shape& shape, const kernel::DraftFaces& groups) {
    Handle(AIS_ColoredShape) display = new AIS_ColoredShape(shape);
    display->SetDisplayMode(AIS_Shaded);
    for (size_t i = 0; i < groups.size(); ++i) {
        for (const auto& face : groups[i]) {
            display->SetCustomColor(face, rgb(draftColor(i)));
        }
    }
    return display;
}

Handle(AIS_InteractiveObject) combLines(const std::vector<kernel::CombTooth>& teeth, double scale) {
    BRep_Builder builder;
    TopoDS_Compound comb;
    builder.MakeCompound(comb);
    const auto line = [&](const gp_Pnt& a, const gp_Pnt& b) {
        if (a.Distance(b) > Precision::Confusion()) {
            builder.Add(comb, BRepBuilderAPI_MakeEdge(a, b).Edge());
        }
    };
    std::optional<gp_Pnt> previous;
    for (const auto& tooth : teeth) {
        const gp_Pnt tip = tooth.point.Translated(-scale * tooth.curvature);
        line(tooth.point, tip);
        if (previous) {
            line(*previous, tip);
        }
        previous = tip;
    }
    return lines(comb);
}

Handle(AIS_InteractiveObject) closestPoints(const kernel::PairMeasure& pair) {
    BRep_Builder builder;
    TopoDS_Compound shape;
    builder.MakeCompound(shape);
    builder.Add(shape, BRepBuilderAPI_MakeVertex(pair.p1).Vertex());
    builder.Add(shape, BRepBuilderAPI_MakeVertex(pair.p2).Vertex());
    if (pair.distance > Precision::Confusion()) {
        builder.Add(shape, BRepBuilderAPI_MakeEdge(pair.p1, pair.p2).Edge());
    }
    auto display = lines(shape);
    display->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_PLUS, Quantity_NOC_ORANGERED, 4));
    return display;
}

} // namespace bl::render
