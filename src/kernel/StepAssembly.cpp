#include "kernel/StepAssembly.h"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRep_Builder.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <NCollection_Sequence.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <Standard_Failure.hxx>
#include <TCollection_AsciiString.hxx>
#include <TDF_Tool.hxx>
#include <TDataStd_Name.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>

#include <spdlog/spdlog.h>

#include <chrono>
#include <cmath>
#include <map>

namespace bl::kernel {
namespace {

std::string nameOf(const TDF_Label& label) {
    Handle(TDataStd_Name) attr;
    if (!label.FindAttribute(TDataStd_Name::GetID(), attr)) {
        return {};
    }
    const TCollection_AsciiString utf8(attr->Get(), 0); // 0: converts to UTF-8
    return utf8.ToCString();
}

bool isRigid(const gp_Trsf& t) { return !t.IsNegative() && std::abs(t.ScaleFactor() - 1.0) < 1e-9; }

class Walker {
public:
    explicit Walker(StepAssembly& out) : m_out(out) {}

    void walk(const TDF_Label& label, const TopLoc_Location& at, const std::string& name, int depth) {
        if (depth > 64) {
            return; // an assembly that contains itself (a damaged file)
        }
        TDF_Label part = label;
        if (XCAFDoc_ShapeTool::IsReference(label)) {
            XCAFDoc_ShapeTool::GetReferredShape(label, part);
        }
        if (XCAFDoc_ShapeTool::IsAssembly(part)) {
            m_out.structured = true;
            NCollection_Sequence<TDF_Label> children;
            XCAFDoc_ShapeTool::GetComponents(part, children, false);
            for (int i = 1; i <= children.Length(); ++i) {
                const TDF_Label& child = children.Value(i);
                walk(child, at * XCAFDoc_ShapeTool::GetLocation(child), nameOf(child), depth + 1);
            }
            return;
        }
        const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(part);
        if (shape.IsNull()) {
            return;
        }
        const gp_Trsf placed = at.Transformation();
        StepInstance instance;
        instance.name = name;
        if (isRigid(placed)) {
            TCollection_AsciiString entry;
            TDF_Tool::Entry(part, entry);
            const auto [known, fresh] = m_parts.try_emplace(entry.ToCString(), m_out.parts.size());
            if (fresh) {
                m_out.parts.push_back({nameOf(part), shape, colorsAt(part)});
            }
            instance.part = known->second;
            instance.at = placed;
        } else {
            // Mirrored or scaled: a part of its own, with that built into its geometry.
            BRepBuilderAPI_Transform moved(shape, placed, true);
            if (!moved.IsDone()) {
                return;
            }
            instance.part = m_out.parts.size();
            ShapeColors colors = colorsAt(part);
            for (auto& [face, color] : colors.faces) {
                face = TopoDS::Face(moved.ModifiedShape(face));
            }
            m_out.parts.push_back({nameOf(part), moved.Shape(), std::move(colors)});
        }
        m_out.instances.push_back(std::move(instance));
    }

private:
    StepAssembly& m_out;
    std::map<std::string, size_t> m_parts; // by label entry
};

void writeStep(const std::string& name, const std::vector<ExportPart>& parts, const std::vector<StepInstance>& instances,
               const std::filesystem::path& file, ExportResult& result) {
    Handle(TDocStd_Document) doc;
    XCAFApp_Application::GetApplication()->NewDocument("MDTV-XCAF", doc);
    Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
    Handle(XCAFDoc_ColorTool) colors = XCAFDoc_DocumentTool::ColorTool(doc->Main());
    const auto setName = [](const TDF_Label& label, const std::string& text) {
        TDataStd_Name::Set(label, TCollection_ExtendedString(text.c_str(), true));
    };
    const auto setColor = [&colors, &shapes](const TDF_Label& label, const ExportBody& b, const TDF_Label& part) {
        const auto set = [&colors](const TDF_Label& at, const Rgb& c) {
            colors->SetColor(at, Quantity_Color(c[0], c[1], c[2], Quantity_TOC_sRGB), XCAFDoc_ColorSurf);
        };
        set(label, b.color);
        for (const auto& [face, color] : b.faces) {
            if (const TDF_Label sub = shapes->AddSubShape(part, face); !sub.IsNull()) {
                set(sub, color);
            }
        }
    };

    std::vector<TDF_Label> labels;
    for (const ExportPart& part : parts) {
        TDF_Label label;
        if (part.bodies.size() == 1) {
            label = shapes->AddShape(part.bodies.front().shape, false);
            setColor(label, part.bodies.front(), label);
        } else if (!part.bodies.empty()) {
            // A part of several bodies: one compound, each body named and coloured inside it.
            BRep_Builder builder;
            TopoDS_Compound all;
            builder.MakeCompound(all);
            for (const ExportBody& b : part.bodies) {
                builder.Add(all, b.shape);
            }
            label = shapes->AddShape(all, false);
            for (const ExportBody& b : part.bodies) {
                const TDF_Label sub = shapes->AddSubShape(label, b.shape);
                if (!sub.IsNull()) {
                    setName(sub, b.name);
                    setColor(sub, b, label);
                }
            }
        }
        if (!label.IsNull()) {
            setName(label, part.name);
        }
        labels.push_back(label);
    }
    const TDF_Label root = shapes->NewShape();
    setName(root, name);
    for (const StepInstance& i : instances) {
        if (labels[i.part].IsNull()) {
            continue;
        }
        const TDF_Label component = shapes->AddComponent(root, labels[i.part], TopLoc_Location(i.at));
        if (!component.IsNull()) {
            setName(component, i.name);
        }
    }
    shapes->UpdateAssemblies();

    STEPCAFControl_Writer writer;
    writer.SetColorMode(true);
    writer.SetNameMode(true);
    if (!writer.Transfer(doc, STEPControl_AsIs)) {
        result.error = "The assembly could not be converted to STEP.";
    } else if (writer.Write(toUtf8(file).c_str()) != IFSelect_RetDone) {
        result.error = "The STEP file could not be written.";
    } else {
        result.ok = true;
    }
    if (doc->CanClose() == CDM_CCS_OK) {
        XCAFApp_Application::GetApplication()->Close(doc);
    }
}

} // namespace

StepAssembly assemblyOf(const ImportResult& imported) {
    StepAssembly out;
    Walker walker(out);
    for (const ImportedRoot& root : imported.roots) {
        if (!root.label.IsNull()) {
            walker.walk(root.label, XCAFDoc_ShapeTool::GetLocation(root.label), root.name, 0);
        }
    }
    return out;
}

ExportResult exportAssembly(const std::string& name, const std::vector<ExportPart>& parts,
                            const std::vector<StepInstance>& instances, const std::filesystem::path& file,
                            ExportFormat format, const ExportOptions& options) {
    if (format != ExportFormat::Step) {
        std::vector<ExportBody> bodies;
        for (const StepInstance& i : instances) {
            for (const ExportBody& b : parts[i.part].bodies) {
                ExportBody placed = b;
                const bool alone = parts[i.part].bodies.size() == 1;
                placed.name = alone ? i.name : i.name + " " + b.name;
                placed.part = alone ? parts[i.part].name : parts[i.part].name + " " + b.name;
                placed.shape = b.shape.Moved(TopLoc_Location(i.at));
                for (auto& [face, color] : placed.faces) {
                    face.Move(TopLoc_Location(i.at));
                }
                bodies.push_back(std::move(placed));
            }
        }
        return exportBodies(bodies, file, format, options);
    }
    ExportResult result;
    const auto t0 = std::chrono::steady_clock::now();
    bool any = false;
    for (const StepInstance& i : instances) {
        any = any || !parts[i.part].bodies.empty();
    }
    if (!any) {
        result.error = "There is nothing to export.";
        return result;
    }
    try {
        writeExport(file, result, [&](const std::filesystem::path& to) { writeStep(name, parts, instances, to, result); });
    } catch (const Standard_Failure& f) {
        result.ok = false;
        result.error = std::string("Geometry kernel error: ") + f.what();
    } catch (const std::exception& e) {
        result.ok = false;
        result.error = e.what();
    }
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (result.ok) {
        spdlog::info("exported an assembly of {} part(s), {} component(s) to {} in {:.2f}s", parts.size(),
                     instances.size(), toUtf8(file), result.seconds);
    } else {
        spdlog::warn("export to {} failed: {}", toUtf8(file), result.error);
    }
    return result;
}

} // namespace bl::kernel
