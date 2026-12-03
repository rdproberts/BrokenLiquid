#include "doc/PartExchange.h"

#include <Quantity_Color.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>

#include <QFileInfo>

namespace bl::doc {

std::vector<Body> bodiesFrom(const kernel::ImportResult& result, const QString& path) {
    std::vector<Body> bodies;
    const QString stem = QFileInfo(path).completeBaseName();
    int index = 0;
    for (const kernel::ImportedRoot& root : result.roots) {
        ++index;
        Body body;
        // Exporters often write their own name as the product name; the file name is more useful then.
        body.name = QString::fromStdString(root.name).trimmed();
        if (body.name.isEmpty() || body.name.startsWith(QLatin1String("Open CASCADE STEP translator"))) {
            body.name = result.roots.size() == 1 ? stem : QStringLiteral("%1-%2").arg(stem).arg(index);
        }
        body.shape = root.shape;
        body.xcaf = result.doc;
        body.label = root.label;
        body.sourceFile = path;
        bodies.push_back(std::move(body));
    }
    return bodies;
}

std::array<double, 3> exportColor(const Body& body) {
    if (body.color) {
        return {body.color->redF(), body.color->greenF(), body.color->blueF()};
    }
    if (!body.xcaf.IsNull() && !body.label.IsNull()) {
        TDF_Label label = body.label;
        Quantity_Color color;
        bool found = XCAFDoc_ColorTool::GetColor(label, XCAFDoc_ColorSurf, color) ||
                     XCAFDoc_ColorTool::GetColor(label, XCAFDoc_ColorGen, color);
        if (!found && XCAFDoc_ShapeTool::GetReferredShape(body.label, label)) {
            found = XCAFDoc_ColorTool::GetColor(label, XCAFDoc_ColorSurf, color) ||
                    XCAFDoc_ColorTool::GetColor(label, XCAFDoc_ColorGen, color);
        }
        if (found) {
            std::array<double, 3> rgb{};
            color.Values(rgb[0], rgb[1], rgb[2], Quantity_TOC_sRGB);
            return rgb;
        }
    }
    const QColor fallback(0xB8, 0xC2, 0xCE); // OcctViewer's default shading colour
    return {fallback.redF(), fallback.greenF(), fallback.blueF()};
}

std::vector<kernel::ExportBody> exportBodiesOf(const PartModel& model, bool mesh) {
    std::vector<kernel::ExportBody> bodies;
    for (const Body& body : model.bodies) {
        if (!body.visible || body.shape.IsNull()) {
            continue;
        }
        kernel::ExportBody out;
        out.name = body.name.toStdString();
        // Meshing writes triangles into the shape; a copy keeps the one on screen untouched.
        out.shape = mesh ? kernel::detachedCopy(body.shape) : body.shape;
        out.color = exportColor(body);
        bodies.push_back(std::move(out));
    }
    return bodies;
}

} // namespace bl::doc
