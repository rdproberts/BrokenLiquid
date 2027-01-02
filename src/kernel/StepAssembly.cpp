#include "kernel/StepAssembly.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <DESTEP_Parameters.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <NCollection_DataMap.hxx>
#include <NCollection_Sequence.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <ShapeProcess.hxx>
#include <Standard_Failure.hxx>
#include <TCollection_AsciiString.hxx>
#include <TDF_Tool.hxx>
#include <TDataStd_Name.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <set>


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

// Reads the assemblies of a file into groups, each once, and the parts in them.
class Walker {
public:
    explicit Walker(StepAssembly& out) : m_out(out) {}

    // One use of a part or an assembly, which sits at `at` in `group`.
    void walk(const TDF_Label& label, const TopLoc_Location& at, const std::string& name, StepGroup& group) {
        TDF_Label part = label;
        if (XCAFDoc_ShapeTool::IsReference(label)) {
            XCAFDoc_ShapeTool::GetReferredShape(label, part);
        }
        TCollection_AsciiString text;
        TDF_Tool::Entry(part, text);
        const std::string entry = text.ToCString();
        const gp_Trsf placed = at.Transformation();
        const bool rigid = isRigid(placed);
        if (XCAFDoc_ShapeTool::IsAssembly(part)) {
            m_out.structured = true;
            if (const auto known = m_groups.find(entry); rigid && known != m_groups.end()) {
                group.uses.push_back({true, known->second, name, placed});
                return;
            }
            if (!m_open.insert(entry).second) {
                return; // an assembly that contains itself (a damaged file)
            }
            // A mirrored or scaled assembly cannot be placed: its parts, made that way, stand in for it.
            StepGroup inside{nameOf(part), {}};
            NCollection_Sequence<TDF_Label> children;
            XCAFDoc_ShapeTool::GetComponents(part, children, false);
            for (int i = 1; i <= children.Length(); ++i) {
                const TDF_Label& child = children.Value(i);
                const TopLoc_Location there = XCAFDoc_ShapeTool::GetLocation(child);
                walk(child, rigid ? there : at * there, nameOf(child), rigid ? inside : group);
            }
            m_open.erase(entry);
            if (rigid && !inside.uses.empty()) {
                m_groups.emplace(entry, m_out.groups.size());
                group.uses.push_back({true, m_out.groups.size(), name, placed});
                m_out.groups.push_back(std::move(inside));
            }
            return;
        }
        const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(part);
        if (shape.IsNull()) {
            return;
        }
        if (rigid) {
            const auto [known, fresh] = m_parts.try_emplace(entry, m_out.parts.size());
            if (fresh) {
                m_out.parts.push_back({nameOf(part), shape, colorsAt(part)});
            }
            group.uses.push_back({false, known->second, name, placed});
            return;
        }
        // Mirrored or scaled: a part of its own, with that built into its geometry.
        BRepBuilderAPI_Transform moved(shape, placed, true);
        if (!moved.IsDone()) {
            return;
        }
        ShapeColors colors = colorsAt(part);
        for (auto& [face, color] : colors.faces) {
            face = TopoDS::Face(moved.ModifiedShape(face));
        }
        group.uses.push_back({false, m_out.parts.size(), name, gp_Trsf()});
        m_out.parts.push_back({nameOf(part), moved.Shape(), std::move(colors)});
    }

    // Every part of a group and of those in it, placed on its own.
    void place(const StepGroup& group, const gp_Trsf& at) {
        for (const StepGroup::Use& use : group.uses) {
            if (use.group) {
                place(m_out.groups[use.index], at * use.at);
            } else {
                m_out.instances.push_back({use.index, use.name, at * use.at});
            }
        }
    }

private:
    StepAssembly& m_out;
    std::map<std::string, size_t> m_parts, m_groups; // by label entry
    std::set<std::string> m_open;                    // assemblies being read
};

bool sharesCorners(const TopoDS_Shape& shape) {
    for (TopExp_Explorer face(shape, TopAbs_FACE); face.More(); face.Next()) {
        NCollection_DataMap<TopoDS_Shape, int, TopTools_ShapeMapHasher> wireOf;
        int wire = 0;
        for (TopoDS_Iterator it(face.Current()); it.More(); it.Next()) {
            ++wire;
            for (TopExp_Explorer corner(it.Value(), TopAbs_VERTEX); corner.More(); corner.Next()) {
                if (const int* other = wireOf.Seek(corner.Current()); !other) {
                    wireOf.Bind(corner.Current(), wire);
                } else if (*other != wire) {
                    return true;
                }
            }
        }
    }
    return false;
}

// Thousands of flat faces, as the copper of a board has. Their edges are written in space only: a second
// description of each in the plane of its faces says nothing new, and takes three quarters of the file.
bool mostlyFlat(const std::vector<TopoDS_Shape>& shapes) {
    size_t flat = 0, all = 0;
    for (const TopoDS_Shape& shape : shapes) {
        for (TopExp_Explorer face(shape, TopAbs_FACE); face.More(); face.Next()) {
            ++all;
            flat += BRepAdaptor_Surface(TopoDS::Face(face.Current()), false).GetType() == GeomAbs_Plane;
        }
    }
    return flat > 2'000 && 10 * flat > 9 * all;
}

void writeStep(const std::string& name, const std::vector<ExportPart>& parts, const std::vector<StepGroup>& groups,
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
    std::vector<TDF_Label> assemblies;
    for (const StepGroup& group : groups) { // those inside another come before it
        TDF_Label root;
        for (const StepGroup::Use& use : group.uses) {
            const TDF_Label& what = use.group ? assemblies[use.index] : labels[use.index];
            if (what.IsNull()) {
                continue;
            }
            if (root.IsNull()) {
                root = shapes->NewShape();
                setName(root, assemblies.size() + 1 == groups.size() ? name : group.name);
            }
            const TDF_Label component = shapes->AddComponent(root, what, TopLoc_Location(use.at));
            if (!component.IsNull()) {
                setName(component, use.name);
            }
        }
        assemblies.push_back(root);
    }
    shapes->UpdateAssemblies();

    STEPCAFControl_Writer writer;
    writer.SetColorMode(true);
    writer.SetNameMode(true);
    std::vector<TopoDS_Shape> all;
    for (const ExportPart& part : parts) {
        for (const ExportBody& body : part.bodies) {
            all.push_back(body.shape);
        }
    }
    splitCornersIfShared(writer, all);
    DESTEP_Parameters how;
    how.InitFromStatic();
    how.WriteSurfaceCurMode = !mostlyFlat(all);
    if (!writer.Transfer(doc, how, STEPControl_AsIs)) {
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

void splitCornersIfShared(STEPCAFControl_Writer& writer, const std::vector<TopoDS_Shape>& shapes) {
    ShapeProcess::OperationsFlags steps;
    steps.set(ShapeProcess::Operation::DirectFaces);
    steps.set(ShapeProcess::Operation::SplitCommonVertex, std::ranges::any_of(shapes, sharesCorners));
    writer.SetShapeProcessFlags(steps);
}

StepAssembly assemblyOf(const ImportResult& imported) {
    StepAssembly out;
    Walker walker(out);
    StepGroup whole;
    for (const ImportedRoot& root : imported.roots) {
        if (!root.label.IsNull()) {
            walker.walk(root.label, XCAFDoc_ShapeTool::GetLocation(root.label), root.name, whole);
        }
    }
    if (whole.uses.size() == 1 && whole.uses.front().group) { // the file is one assembly: that is the whole
        const gp_Trsf at = whole.uses.front().at;
        whole = std::move(out.groups.back());
        out.groups.pop_back();
        for (StepGroup::Use& use : whole.uses) {
            use.at = at * use.at;
        }
    }
    walker.place(whole, gp_Trsf());
    out.groups.push_back(std::move(whole));
    return out;
}

ExportResult exportAssembly(const std::string& name, const std::vector<ExportPart>& parts,
                            const std::vector<StepInstance>& instances, const std::filesystem::path& file,
                            ExportFormat format, const ExportOptions& options, const std::vector<StepGroup>& groups) {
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
    Bnd_Box box;
    std::set<const TopoDS_TShape*> shapes;
    for (const StepInstance& i : instances) {
        any = any || !parts[i.part].bodies.empty();
        for (const ExportBody& body : parts[i.part].bodies) {
            ++result.bodies;
            shapes.insert(body.shape.TShape().get());
            if (options.atOrigin) {
                BRepBndLib::Add(body.shape.Moved(TopLoc_Location(i.at)), box);
            }
        }
    }
    result.shapes = shapes.size();
    if (!any) {
        result.error = "There is nothing to export.";
        return result;
    }
    try {
        std::vector<StepGroup> tree = groups;
        if (tree.empty()) {
            tree.emplace_back();
            for (const StepInstance& i : instances) {
                tree.back().uses.push_back({false, i.part, i.name, i.at});
            }
        }
        if (options.atOrigin) {
            result.moved = toOrigin(box);
            gp_Trsf move;
            move.SetTranslation(gp_Vec(result.moved[0], result.moved[1], result.moved[2]));
            for (auto& use : tree.back().uses) {
                use.at.PreMultiply(move);
            }
        }
        writeExport(file, result, [&](const std::filesystem::path& to) { writeStep(name, parts, tree, to, result); });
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
