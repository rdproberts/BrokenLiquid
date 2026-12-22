#if !defined(_WIN32) && !defined(OCC_CONVERT_SIGNALS)
#define OCC_CONVERT_SIGNALS // as the geometry kernel is built there: faults jump back to OCC_CATCH_SIGNALS
#endif

#include "kernel/Import.h"

#include "kernel/Analytic.h"
#include "kernel/Faults.h"

#include "kernel/MeshImport.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepLib.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <BinTools.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESCAFControl_Reader.hxx>
#include <IGESCAFControl.hxx>
#include <IGESData_IGESEntity.hxx>
#include <IGESGraph_Color.hxx>
#include <Interface_InterfaceModel.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_Sequence.hxx>
#include <OSD.hxx>
#include <OSD_Signal.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <STEPControl_Writer.hxx>
#include <Standard_ErrorHandler.hxx>
#include <Standard_Failure.hxx>
#include <TCollection_AsciiString.hxx>
#include <TDF_Label.hxx>
#include <TDataStd_Name.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_TShape.hxx>
#include <TransferBRep.hxx>
#include <Transfer_Binder.hxx>
#include <Transfer_TransientProcess.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <XCAFPrs.hxx>
#include <XCAFPrs_Style.hxx>
#include <XSControl_TransferReader.hxx>
#include <XSControl_WorkSession.hxx>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>

#ifdef _MSC_VER
#include <eh.h>
#include <windows.h>
#else
#include <csignal>
#include <mutex>
#endif

namespace bl::kernel {

std::string toUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

namespace {

// A damaged file can make a reader fault (read through a reference that is not there)
// instead of reporting an error. While one is read, such a fault on this thread becomes a C++
// exception, so the import fails with a message instead of the program ending. Windows: needs /EHa
// for this file (CMakeLists.txt); the reader itself is built with it. Elsewhere the geometry
// kernel's signal handlers jump back to the OCC_CATCH_SIGNALS of guarded(), which throws an
// OSD_Signal.
//
// The STEP and IGES readers, which are one underneath, may be left in a bad state by the fault (a
// later import was seen to hang), so after one they are not used until the program is restarted. The
// others keep nothing from one file to the next.
std::atomic<bool> g_exchangeFaulted{false};

std::string labelName(const TDF_Label& label) {
    Handle(TDataStd_Name) attr;
    if (!label.FindAttribute(TDataStd_Name::GetID(), attr)) {
        return {};
    }
    // Replacement char 0 => convert to UTF-8.
    const TCollection_AsciiString utf8(attr->Get(), 0);
    return utf8.ToCString();
}

// The free shapes of the document, as bodies.
void collectRoots(ImportResult& result) {
    Handle(XCAFDoc_ShapeTool) shapeTool = XCAFDoc_DocumentTool::ShapeTool(result.doc->Main());
    NCollection_Sequence<TDF_Label> freeShapes;
    shapeTool->GetFreeShapes(freeShapes);
    for (int i = 1; i <= freeShapes.Length(); ++i) {
        const TDF_Label& label = freeShapes.Value(i);
        ImportedRoot root;
        root.label = label;
        root.name = labelName(label);
        root.shape = XCAFDoc_ShapeTool::GetShape(label);
        if (root.shape.IsNull()) {
            continue;
        }
        root.colors = colorsAt(label);
        result.roots.push_back(std::move(root));
    }
}

// Runs a reader with the faults and exceptions it may end in turned into an error message.
// `read` fills the document of the result (or its error).
template <class Read>
ImportResult guarded(const std::filesystem::path& file, const char* format, Read&& read) {
    ImportResult result;
    const auto t0 = std::chrono::steady_clock::now();
    const std::string path = toUtf8(file);
    const bool exchange = std::string_view(format) == "STEP" || std::string_view(format) == "IGES";
    if (exchange && g_exchangeFaulted) {
        result.error = "A damaged file upset the reader earlier. Save your work and restart BrokenLiquid "
                       "to import STEP or IGES files again.";
        return result;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        result.error = "The file could not be found.";
        return result;
    }
    const auto faulted = [&](const char* what) {
        if (!exchange) {
            result.error = std::string("The file is damaged: the ") + format + " reader failed on it (" + what + ").";
            return;
        }
        g_exchangeFaulted = true;
        result.error = std::string("The file is damaged, and reading it upset the ") + format + " reader (" + what +
                       "). Save your work and restart BrokenLiquid before importing STEP or IGES files again.";
    };
    try {
        const FaultsAsExceptions guard;
        [&] {
            OCC_CATCH_SIGNALS // (not on Windows: nothing)
            XCAFApp_Application::GetApplication()->NewDocument("MDTV-XCAF", result.doc);
            read(path, result);
            if (result.error.empty()) {
                collectRoots(result);
                if (result.roots.empty()) {
                    result.error = std::string("The ") + format + " file contains no shapes.";
                }
            }
        }();
        result.ok = result.error.empty();
    } catch (const GeometryFault& e) {
        faulted(e.what());
    } catch (const OSD_Signal& s) {
        faulted(s.what());
    } catch (const Standard_Failure& f) {
        result.error = std::string("Geometry kernel error: ") + f.what();
    } catch (const std::exception& e) {
        result.error = e.what();
    }
    if (!result.ok) {
        result.roots.clear();
        result.doc.Nullify();
    }
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (result.ok) {
        spdlog::info("imported {} {} ({} roots) in {:.2f}s", format, path, result.roots.size(), result.seconds);
    } else {
        spdlog::warn("{} import failed for {}: {}", format, path, result.error);
    }
    return result;
}

Quantity_Color toOcct(const Rgb& c) { return Quantity_Color(c[0], c[1], c[2], Quantity_TOC_sRGB); }

// Solids out of a sewn shape: closed shells become solids, and those inside another one its
// cavities. The rest stays as it is.
std::vector<TopoDS_Shape> solidsOf(const TopoDS_Shape& sewn) {
    std::vector<TopoDS_Shape> out;
    struct Closed {
        TopoDS_Solid solid;
        double volume = 0.0;
        int inside = -1; // the smallest one around it
        int depth = 0;
    };
    std::vector<Closed> closed;
    for (TopExp_Explorer ex(sewn, TopAbs_SHELL); ex.More(); ex.Next()) {
        const TopoDS_Shell shell = TopoDS::Shell(ex.Current());
        if (BRep_Tool::IsClosed(shell)) {
            BRepBuilderAPI_MakeSolid make(shell);
            if (make.IsDone()) {
                Closed c;
                c.solid = make.Solid();
                BRepLib::OrientClosedSolid(c.solid); // the material inside
                GProp_GProps props;
                BRepGProp::VolumeProperties(c.solid, props);
                c.volume = props.Mass();
                closed.push_back(std::move(c));
                continue;
            }
        }
        out.push_back(shell);
    }
    std::stable_sort(closed.begin(), closed.end(), [](const Closed& a, const Closed& b) { return a.volume > b.volume; });
    for (size_t i = 1; i < closed.size(); ++i) {
        const gp_Pnt corner = BRep_Tool::Pnt(TopoDS::Vertex(TopExp_Explorer(closed[i].solid, TopAbs_VERTEX).Current()));
        for (size_t k = i; k-- > 0;) { // from the smallest up
            Bnd_Box around;
            BRepBndLib::Add(closed[k].solid, around);
            if (around.IsOut(corner)) {
                continue;
            }
            // All of it has to be inside: one that pokes out is a solid of its own that overlaps.
            BRepClass3d_SolidClassifier where(closed[k].solid, corner, 1e-6);
            bool within = where.State() == TopAbs_IN;
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> corners;
            TopExp::MapShapes(closed[i].solid, TopAbs_VERTEX, corners);
            const int step = std::max(1, corners.Extent() / 500);
            for (int c = 1; within && c <= corners.Extent(); c += step) {
                where.Perform(BRep_Tool::Pnt(TopoDS::Vertex(corners(c))), 1e-6);
                within = where.State() != TopAbs_OUT;
            }
            if (within) {
                closed[i].inside = static_cast<int>(k);
                closed[i].depth = closed[k].depth + 1;
                break;
            }
        }
    }
    for (size_t i = 0; i < closed.size(); ++i) {
        if (closed[i].depth % 2 != 0) {
            continue; // a cavity
        }
        BRep_Builder builder;
        for (size_t k = i + 1; k < closed.size(); ++k) {
            if (closed[k].inside == static_cast<int>(i)) {
                builder.Add(closed[i].solid, TopExp_Explorer(closed[k].solid, TopAbs_SHELL).Current().Reversed());
            }
        }
        out.push_back(closed[i].solid);
    }
    for (TopExp_Explorer ex(sewn, TopAbs_FACE, TopAbs_SHELL); ex.More(); ex.Next()) {
        out.push_back(ex.Current()); // on its own
    }
    return out;
}

// What is wrong with a STEP file: entities that others refer to and it does not have, as when a byte is
// changed or lines are lost. The reader follows such a reference to nowhere, which ends in a fault, and
// after one of those it cannot be used again. Empty when all are there.
std::string stepProblem(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return "The file could not be opened.";
    }
    std::vector<bool> has, wanted; // by number
    std::set<unsigned long long> hasFar, wantedFar; // the numbers too large for a table
    constexpr unsigned long long kTable = 1ull << 28;
    const auto note = [](std::vector<bool>& table, std::set<unsigned long long>& distant, unsigned long long id) {
        if (id >= kTable) {
            distant.insert(id);
            return;
        }
        if (id >= table.size()) {
            table.resize(std::max<size_t>(static_cast<size_t>(id) + 1, table.size() * 2));
        }
        table[static_cast<size_t>(id)] = true;
    };
    enum class In { Text, String, Comment, Number, After } state = In::Text;
    bool starts = true;       // at the start of a statement
    bool numberStarts = false; // the number being read stood there
    unsigned long long id = 0;
    char before = 0;
    std::vector<char> buffer(1 << 20);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<size_t>(in.gcount());
        for (size_t i = 0; i < got; ++i) {
            const char c = buffer[i];
            if (state == In::String) {
                state = c == '\'' ? In::Text : In::String;
                continue;
            }
            if (state == In::Comment) {
                state = before == '*' && c == '/' ? In::Text : In::Comment;
                before = c;
                continue;
            }
            if (state == In::Number) {
                if (c >= '0' && c <= '9') {
                    id = id > (~0ull - 9) / 10 ? ~0ull : id * 10 + static_cast<unsigned long long>(c - '0');
                    continue;
                }
                state = In::After;
            }
            if (state == In::After) {
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                    continue;
                }
                const bool defines = numberStarts && c == '=';
                note(defines ? has : wanted, defines ? hasFar : wantedFar, id);
                state = In::Text;
            }
            if (c == '\'') {
                state = In::String;
                starts = false;
            } else if (before == '/' && c == '*') {
                state = In::Comment;
                before = 0;
                continue;
            } else if (c == '#') {
                state = In::Number;
                numberStarts = starts;
                starts = false;
                id = 0;
            } else if (c == ';') {
                starts = true;
            } else if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '/') {
                starts = false;
            }
            before = c;
        }
    }
    unsigned long long missing = 0;
    bool any = false;
    for (size_t i = 0; i < wanted.size() && !any; ++i) {
        if (wanted[i] && (i >= has.size() || !has[i])) {
            missing = i;
            any = true;
        }
    }
    for (const unsigned long long distant : wantedFar) {
        if (!any && !hasFar.contains(distant)) {
            missing = distant;
            any = true;
        }
    }
    return any ? "The file is damaged: it refers to #" + std::to_string(missing) + ", which it does not contain." : std::string();
}

// What is wrong with the frame of an IGES file: 80-column lines that say which section they are in and
// count themselves, directory entries that point to their parameters, and an end that repeats the
// totals. Empty when it holds. The reader is not told about a file that was cut off or lost lines:
// it would not notice, and write where it must not.
std::string igesProblem(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return "The file could not be opened.";
    }
    const std::string sections = "SGDPT";
    std::array<long, 5> counts{};
    struct Entry {
        long first = 0, lines = 0, type = 0;
    };
    std::vector<Entry> entries;
    const auto number = [](const std::string& line, size_t at, size_t length) -> long {
        const std::string field = line.substr(at, length);
        const size_t first = field.find_first_not_of(' ');
        if (first == std::string::npos) {
            return 0;
        }
        char* end = nullptr;
        const long value = std::strtol(field.c_str() + first, &end, 10);
        return std::string(end).find_first_not_of(' ') == std::string::npos ? value : -1;
    };
    const auto ascii = [](const std::string& line) {
        return std::all_of(line.begin(), line.end(), [](unsigned char c) { return c < 127; });
    };
    size_t section = 0;
    long at = 0;
    bool ended = false;
    std::string last;
    for (std::string line; !ended && std::getline(in, line);) {
        ++at;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        const auto bad = [&at](const char* why) { return "The file is damaged: line " + std::to_string(at) + " " + why + "."; };
        if (line.size() < 80) {
            return at == 1 ? "The file is not an IGES file of 80-column lines." : bad("is too short");
        }
        if (std::any_of(line.begin(), line.end(), [](unsigned char c) { return c < 32 && c != '\t'; })) {
            return bad("is not text");
        }
        const size_t here = sections.find(line[72]);
        if (here == std::string::npos || here < section) {
            return at == 1 ? "The file is not an IGES file of 80-column lines." : bad("belongs to no section");
        }
        section = here;
        if (number(line, 73, 7) != ++counts[section]) {
            return bad("is not the one that should follow");
        }
        if (section == 2 && !ascii(line)) {
            return bad("is not text");
        }
        if (section == 2) {
            if (counts[2] % 2 == 1) {
                entries.push_back({number(line, 8, 8), 0, number(line, 0, 8)});
            } else {
                entries.back().lines = std::max(1L, number(line, 24, 8));
            }
        }
        if (section == 3) {
            const long owner = number(line, 64, 8);
            if (owner < 1 || owner % 2 == 0 || owner > counts[2]) {
                return bad("has no directory entry");
            }
            const Entry& e = entries[static_cast<size_t>((owner - 1) / 2)];
            if (counts[3] < e.first || counts[3] >= e.first + e.lines) {
                return bad("belongs to another entry");
            }
            if (e.type < 200 && !ascii(line)) { // geometry has no text: names and notes may be in any script
                return bad("is not text");
            }
        }
        ended = section == 4;
        last = line;
    }
    if (!ended) {
        return "The file is not complete: its end is missing.";
    }
    for (size_t i = 0; i < 4; ++i) {
        if (number(last, i * 8 + 1, 7) != counts[i]) {
            return "The file is damaged: it does not have as many lines as it says.";
        }
    }
    for (const Entry& e : entries) {
        if (e.first < 1 || e.first + e.lines - 1 > counts[3]) {
            return "The file is damaged: an entry has no parameters.";
        }
    }
    return {};
}

using FaceColors = std::map<const TopoDS_TShape*, Rgb>;

// The colours the surfaces of an IGES file have. The reader does not find all of them again in the
// document it makes (a face with a placement of its own), so they are taken from the entities.
FaceColors entityColors(const IGESCAFControl_Reader& reader) {
    FaceColors out;
    const Handle(Transfer_TransientProcess) results = reader.WS()->TransferReader()->TransientProcess();
    const Handle(Interface_InterfaceModel) model = reader.WS()->Model();
    for (int i = 1; i <= model->NbEntities(); ++i) {
        const Handle(IGESData_IGESEntity) entity = Handle(IGESData_IGESEntity)::DownCast(model->Value(i));
        const Handle(Transfer_Binder) binder = entity.IsNull() ? Handle(Transfer_Binder)() : results->Find(entity);
        if (binder.IsNull()) {
            continue;
        }
        const TopoDS_Shape shape = TransferBRep::ShapeResult(binder);
        if (shape.IsNull()) {
            continue;
        }
        Rgb rgb{};
        if (entity->DefColor() == IGESData_DefValue) {
            IGESCAFControl::DecodeColor(entity->RankColor()).Values(rgb[0], rgb[1], rgb[2], Quantity_TOC_sRGB);
        } else if (const Handle(IGESGraph_Color) color = Handle(IGESGraph_Color)::DownCast(entity->Color());
                   entity->DefColor() == IGESData_DefReference && !color.IsNull()) {
            color->RGBIntensity(rgb[0], rgb[1], rgb[2]); // percent
            for (double& c : rgb) {
                c = std::clamp(c * 0.01, 0.0, 1.0);
            }
        } else {
            continue;
        }
        for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
            if (shape.ShapeType() == TopAbs_FACE) {
                out[ex.Current().TShape().get()] = rgb;
            } else {
                out.try_emplace(ex.Current().TShape().get(), rgb);
            }
        }
    }
    return out;
}

struct LooseFace {
    TopoDS_Face face;
    std::optional<Rgb> color;
};
// Faces sewn together, and what became of each.
struct Sewn {
    std::vector<LooseFace> from;
    std::string name;
    std::vector<TopoDS_Shape> bodies;
    BRepBuilderAPI_Sewing sewing;

    bool closed() const { // solids, and nothing but
        return !bodies.empty() &&
               std::all_of(bodies.begin(), bodies.end(), [](const TopoDS_Shape& s) { return s.ShapeType() == TopAbs_SOLID; });
    }
};

std::unique_ptr<Sewn> sew(std::vector<LooseFace> faces, const std::string& name) {
    auto out = std::make_unique<Sewn>();
    out->from = std::move(faces);
    out->name = name;
    Bnd_Box box;
    for (const LooseFace& l : out->from) {
        BRepBndLib::Add(l.face, box);
    }
    const double size = box.IsVoid() ? 1.0 : std::sqrt(box.SquareExtent());
    out->sewing.Init(std::clamp(size * 1e-5, 1e-4, 0.05));
    for (const LooseFace& l : out->from) {
        out->sewing.Add(l.face);
    }
    out->sewing.Perform();
    if (const TopoDS_Shape shape = out->sewing.SewedShape(); !shape.IsNull()) {
        out->bodies = solidsOf(shape);
    }
    return out;
}

// What the document has in loose faces and shells, sewn together; in a document of its own. Solids
// and assemblies stay as they are. The faces of one entity of the file that close by themselves are a
// body: only the rest is tried with the faces of others, which might be parts of the same skin.
void sewLoose(ImportResult& result, const FaceColors& known) {
    Handle(XCAFDoc_ShapeTool) from = XCAFDoc_DocumentTool::ShapeTool(result.doc->Main());
    NCollection_Sequence<TDF_Label> roots;
    from->GetFreeShapes(roots);
    std::vector<LooseFace> loose;
    std::vector<std::unique_ptr<Sewn>> sewn;
    std::vector<ImportedRoot> whole;
    std::string looseName;
    for (int i = 1; i <= roots.Length(); ++i) {
        const TDF_Label& label = roots.Value(i);
        const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(label);
        if (shape.IsNull()) {
            continue;
        }
        const ShapeColors colors = colorsAt(label);
        const std::string name = labelName(label);
        std::vector<LooseFace> here;
        for (TopExp_Explorer ex(shape, TopAbs_FACE, TopAbs_SOLID); ex.More(); ex.Next()) {
            const TopoDS_Face face = TopoDS::Face(ex.Current());
            std::optional<Rgb> color = colors.all;
            if (const auto it = known.find(face.TShape().get()); it != known.end()) {
                color = it->second;
            }
            for (const auto& [f, c] : colors.faces) {
                if (f.IsSame(face)) {
                    color = c;
                }
            }
            here.push_back({analytic(face), color});
        }
        if (here.size() > 1 && roots.Length() > 1) {
            if (std::unique_ptr<Sewn> own = sew(here, name); own->closed()) {
                sewn.push_back(std::move(own));
                here.clear();
            }
        }
        if (!here.empty() && looseName.empty()) {
            looseName = name;
        }
        loose.insert(loose.end(), here.begin(), here.end());
        for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) {
            whole.push_back({{}, name, ex.Current(), colors});
        }
    }
    if (loose.empty() && sewn.empty()) {
        return; // nothing to sew; keeps the structure the file has
    }
    if (!loose.empty()) {
        sewn.push_back(sew(std::move(loose), looseName));
    }
    Handle(TDocStd_Document) doc;
    XCAFApp_Application::GetApplication()->NewDocument("MDTV-XCAF", doc);
    Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
    Handle(XCAFDoc_ColorTool) colors = XCAFDoc_DocumentTool::ColorTool(doc->Main());
    const auto add = [&](const TopoDS_Shape& shape, const std::string& name) {
        const TDF_Label label = shapes->AddShape(shape, false);
        if (!name.empty()) {
            TDataStd_Name::Set(label, TCollection_ExtendedString(name.c_str(), true));
        }
        return label;
    };
    const auto paint = [&](const TDF_Label& label, const TopoDS_Shape& face, const Rgb& color) {
        if (const TDF_Label sub = shapes->AddSubShape(label, face); !sub.IsNull()) {
            colors->SetColor(sub, toOcct(color), XCAFDoc_ColorSurf);
        }
    };
    for (const ImportedRoot& root : whole) {
        const TDF_Label label = add(root.shape, root.name);
        if (root.colors.all) {
            colors->SetColor(label, toOcct(*root.colors.all), XCAFDoc_ColorSurf);
        }
        for (const auto& [face, color] : root.colors.faces) {
            paint(label, face, color);
        }
    }
    for (const std::unique_ptr<Sewn>& group : sewn) {
        for (const TopoDS_Shape& body : group->bodies) {
            const TDF_Label label = add(body, group->bodies.size() == 1 ? group->name : std::string());
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
            TopExp::MapShapes(body, TopAbs_FACE, faces);
            for (const LooseFace& l : group->from) {
                if (!l.color) {
                    continue;
                }
                const TopoDS_Shape now = group->sewing.IsModified(l.face) ? group->sewing.Modified(l.face) : TopoDS_Shape(l.face);
                for (TopExp_Explorer ex(now, TopAbs_FACE); ex.More(); ex.Next()) {
                    if (faces.Contains(ex.Current())) {
                        paint(label, ex.Current(), *l.color);
                    }
                }
            }
        }
    }
    result.doc = doc;
}

// Solids, shells and faces that stand side by side in a compound, each on its own.
void splitInto(const TopoDS_Shape& shape, std::vector<TopoDS_Shape>& out) {
    if (shape.IsNull()) {
        return;
    }
    if (shape.ShapeType() != TopAbs_COMPOUND) {
        out.push_back(shape);
        return;
    }
    for (TopoDS_Iterator it(shape); it.More(); it.Next()) {
        splitInto(it.Value(), out);
    }
}

} // namespace

ShapeColors colorsAt(const TDF_Label& label) {
    ShapeColors out;
    const TopoDS_Shape whole = XCAFDoc_ShapeTool::GetShape(label);
    if (whole.IsNull()) {
        return out;
    }
    NCollection_IndexedDataMap<TopoDS_Shape, XCAFPrs_Style, TopTools_ShapeMapHasher> styles;
    XCAFPrs::CollectStyleSettings(label, TopLoc_Location(), styles);
    // From the whole down to the faces: what is set closer to a face counts for it.
    std::vector<std::pair<TopoDS_Shape, Rgb>> set;
    for (int i = 1; i <= styles.Extent(); ++i) {
        const TopoDS_Shape& shape = styles.FindKey(i);
        const XCAFPrs_Style& style = styles.FindFromIndex(i);
        if (style.IsSetColorSurf() && shape.ShapeType() <= TopAbs_FACE) {
            Rgb rgb{};
            style.GetColorSurf().Values(rgb[0], rgb[1], rgb[2], Quantity_TOC_sRGB);
            set.emplace_back(shape, rgb);
        }
    }
    if (set.empty()) {
        return out;
    }
    std::stable_sort(set.begin(), set.end(),
                     [](const auto& a, const auto& b) { return a.first.ShapeType() < b.first.ShapeType(); });
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(whole, TopAbs_FACE, faces);
    std::vector<std::optional<Rgb>> colors(static_cast<size_t>(faces.Extent()) + 1);
    for (const auto& [shape, rgb] : set) {
        for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
            if (const int i = faces.FindIndex(ex.Current()); i > 0) {
                colors[static_cast<size_t>(i)] = rgb;
            }
        }
    }
    std::map<Rgb, int> counts;
    int plain = 0;
    for (size_t i = 1; i < colors.size(); ++i) {
        colors[i] ? ++counts[*colors[i]] : ++plain;
    }
    if (plain == 0 && !counts.empty()) { // without a colour of its own a face would take this one
        out.all = std::max_element(counts.begin(), counts.end(),
                                   [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    }
    for (size_t i = 1; i < colors.size(); ++i) {
        if (colors[i] && colors[i] != out.all) {
            out.faces.emplace_back(TopoDS::Face(faces(static_cast<int>(i))), *colors[i]);
        }
    }
    return out;
}

std::optional<ImportFormat> importFormatFor(const std::filesystem::path& file) {
    std::u8string ext = file.extension().u8string();
    for (char8_t& c : ext) {
        c = c >= u8'A' && c <= u8'Z' ? static_cast<char8_t>(c + 32) : c;
    }
    if (ext == u8".step" || ext == u8".stp") {
        return ImportFormat::Step;
    }
    if (ext == u8".iges" || ext == u8".igs") {
        return ImportFormat::Iges;
    }
    if (ext == u8".brep" || ext == u8".brp") {
        return ImportFormat::Brep;
    }
    if (ext == u8".stl") {
        return ImportFormat::Stl;
    }
    if (ext == u8".obj") {
        return ImportFormat::Obj;
    }
    if (ext == u8".3mf") {
        return ImportFormat::ThreeMf;
    }
    return std::nullopt;
}

ImportResult importFile(const std::filesystem::path& file) {
    switch (importFormatFor(file).value_or(ImportFormat::Step)) {
    case ImportFormat::Iges: return importIges(file);
    case ImportFormat::Brep: return importBrep(file);
    case ImportFormat::Stl:
    case ImportFormat::Obj:
    case ImportFormat::ThreeMf: return importMesh(file, *importFormatFor(file));
    case ImportFormat::Step: break;
    }
    return importStep(file);
}

ImportResult importMesh(const std::filesystem::path& file, ImportFormat format) {
    const char* name = format == ImportFormat::Stl ? "STL" : format == ImportFormat::Obj ? "OBJ" : "3MF";
    return guarded(file, name, [&](const std::string&, ImportResult& result) {
        const std::vector<MeshBody> meshes = readMeshes(file, format, result.error);
        if (!result.error.empty()) {
            return;
        }
        Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(result.doc->Main());
        Handle(XCAFDoc_ColorTool) colors = XCAFDoc_DocumentTool::ColorTool(result.doc->Main());
        for (const MeshBody& mesh : meshes) {
            const TopoDS_Shape shape = shapeOfMesh(mesh);
            if (shape.IsNull()) {
                continue;
            }
            const std::vector<TopoDS_Shape> bodies = solidsOf(shape);
            for (std::size_t i = 0; i < bodies.size(); ++i) {
                const TDF_Label label = shapes->AddShape(bodies[i], false);
                std::string bodyName = mesh.name;
                if (bodies.size() > 1 && !bodyName.empty()) {
                    bodyName += " " + std::to_string(i + 1);
                }
                if (!bodyName.empty()) {
                    TDataStd_Name::Set(label, TCollection_ExtendedString(bodyName.c_str(), true));
                }
                if (mesh.color) {
                    colors->SetColor(label, toOcct(*mesh.color), XCAFDoc_ColorSurf);
                }
            }
        }
    });
}

ImportResult importStep(const std::filesystem::path& file) {
    return guarded(file, "STEP", [&file](const std::string& path, ImportResult& result) {
        result.error = stepProblem(file);
        if (!result.error.empty()) {
            return;
        }
        STEPCAFControl_Reader reader;
        reader.SetColorMode(true);
        reader.SetNameMode(true);
        reader.SetLayerMode(true);
        if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) {
            result.error = "The file could not be read as STEP.";
        } else if (!reader.Transfer(result.doc)) {
            result.error = "The STEP file was read but no geometry could be transferred.";
        }
    });
}

ImportResult importIges(const std::filesystem::path& file) {
    return guarded(file, "IGES", [&file](const std::string& path, ImportResult& result) {
        result.error = igesProblem(file);
        if (!result.error.empty()) {
            return;
        }
        IGESCAFControl_Reader reader;
        reader.SetReadVisible(true); // not what the sender had hidden
        if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) {
            result.error = "The file could not be read as IGES.";
        } else if (!reader.Transfer(result.doc)) {
            result.error = "The IGES file was read but no geometry could be transferred.";
        } else {
            sewLoose(result, entityColors(reader));
        }
    });
}

ImportResult importBrep(const std::filesystem::path& file) {
    return guarded(file, "BREP", [&file](const std::string&, ImportResult& result) {
        TopoDS_Shape shape;
        std::ifstream in(file, std::ios::binary);
        std::string start(64, '\0');
        in.read(start.data(), static_cast<std::streamsize>(start.size()));
        start.resize(static_cast<size_t>(in.gcount()));
        in.clear();
        in.seekg(0);
        if (start.find("Open CASCADE Topology") != std::string::npos) {
            BinTools::Read(shape, in);
        } else {
            // The reader looks for words without noticing that a cut off file has ended.
            in.exceptions(std::ios::failbit | std::ios::badbit);
            try {
                BRepTools::Read(shape, in, BRep_Builder());
            } catch (const std::ios_base::failure&) {
                result.error = "The file is damaged or not complete.";
                return;
            }
        }
        std::vector<TopoDS_Shape> bodies;
        splitInto(shape, bodies);
        if (bodies.empty()) {
            result.error = "The file could not be read as BREP.";
            return;
        }
        Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(result.doc->Main());
        for (const TopoDS_Shape& body : bodies) {
            shapes->AddShape(body, false);
        }
    });
}

bool exportStep(const TopoDS_Shape& shape, const std::filesystem::path& file, std::string* error) {
    try {
        STEPControl_Writer writer;
        if (writer.Transfer(shape, STEPControl_AsIs) != IFSelect_RetDone) {
            if (error) {
                *error = "Shape could not be converted to STEP.";
            }
            return false;
        }
        if (writer.Write(toUtf8(file).c_str()) != IFSelect_RetDone) {
            if (error) {
                *error = "STEP file could not be written.";
            }
            return false;
        }
        return true;
    } catch (const Standard_Failure& f) {
        if (error) {
            *error = std::string("Geometry kernel error: ") + f.what();
        }
        return false;
    }
}

} // namespace bl::kernel
