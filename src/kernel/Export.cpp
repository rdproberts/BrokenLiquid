#include "kernel/Export.h"

#include "kernel/StepAssembly.h"

#include "kernel/MeshMender.h"
#include "kernel/Mesher.h"

#include "core/SafeFile.h"
#include "kernel/Import.h"
#include "kernel/Naming.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepLib_ToolTriangulatedShape.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESBasic_Name.hxx>
#include <IGESCAFControl_Writer.hxx>
#include <IGESData_GlobalSection.hxx>
#include <IGESData_IGESModel.hxx>
#include <Message_ProgressRange.hxx>
#include <Poly_Triangulation.hxx>
#include <Quantity_Color.hxx>
#include <RWObj_CafWriter.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <Standard_Failure.hxx>
#include <StlAPI_Writer.hxx>
#include <TransferBRep.hxx>
#include <TransferBRep_ShapeMapper.hxx>
#include <Transfer_FinderProcess.hxx>
#include <TCollection_HAsciiString.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>

#include <QByteArray>
#include <QtCore/private/qzipwriter_p.h>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <tuple>
#include <unordered_map>

namespace bl::kernel {
namespace {

using json = nlohmann::json;

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

Quantity_Color toOcct(const std::array<double, 3>& srgb) {
    return Quantity_Color(srgb[0], srgb[1], srgb[2], Quantity_TOC_sRGB);
}

// An XDE document with one top-level shape per body, named and coloured.
Handle(TDocStd_Document) makeDocument(const std::vector<ExportBody>& bodies) {
    Handle(TDocStd_Document) doc;
    XCAFApp_Application::GetApplication()->NewDocument("MDTV-XCAF", doc);
    Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
    Handle(XCAFDoc_ColorTool) colors = XCAFDoc_DocumentTool::ColorTool(doc->Main());
    for (const ExportBody& body : bodies) {
        const TDF_Label label = shapes->AddShape(body.shape, false);
        TDataStd_Name::Set(label, TCollection_ExtendedString(body.name.c_str(), true));
        colors->SetColor(label, toOcct(body.color), XCAFDoc_ColorSurf);
        for (const auto& [face, color] : body.faces) {
            if (const TDF_Label sub = shapes->AddSubShape(label, face); !sub.IsNull()) {
                colors->SetColor(sub, toOcct(color), XCAFDoc_ColorSurf);
            }
        }
    }
    return doc;
}

void closeDocument(const Handle(TDocStd_Document)& doc) {
    if (!doc.IsNull() && doc->CanClose() == CDM_CCS_OK) {
        XCAFApp_Application::GetApplication()->Close(doc);
    }
}

TopoDS_Compound compoundOf(const std::vector<ExportBody>& bodies) {
    TopoDS_Compound compound;
    BRep_Builder builder;
    builder.MakeCompound(compound);
    for (const ExportBody& body : bodies) {
        builder.Add(compound, body.shape);
    }
    return compound;
}

// Triangulates every body; returns the number of triangles. `openFaces`: how many faces have a mesh with a gap.
std::size_t meshBodies(const std::vector<ExportBody>& bodies, const ExportOptions& options, int& openFaces) {
    std::size_t triangles = 0;
    std::set<const TopoDS_TShape*> meshed; // copies share their triangles
    for (const ExportBody& body : bodies) {
        if (meshed.insert(body.shape.TShape().get()).second) {
            const TopoDS_Shape own = body.shape.Located(TopLoc_Location());
            if (const double finest = options.tolerance > 0.0 ? finestTolerance(own) : 0.0; options.tolerance < finest * (1.0 - 1e-9)) {
                std::ostringstream text;
                text << "A tolerance of " << options.tolerance << " mm is too fine for a body this large: the finest for it is " << finest << " mm.";
                throw std::runtime_error(text.str());
            }
            const MeshTolerance tol = meshTolerance(own, options);
            triangulate(own, tol.linear, tol.angular);
            openFaces += mendMesh(own, tol.linear, tol.angular);
        }
        for (TopExp_Explorer ex(body.shape, TopAbs_FACE); ex.More(); ex.Next()) {
            TopLoc_Location loc;
            const Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(TopoDS::Face(ex.Current()), loc);
            if (!tri.IsNull()) {
                triangles += static_cast<std::size_t>(tri->NbTriangles());
            }
        }
    }
    return triangles;
}

void writeStep(const std::vector<ExportBody>& bodies, const std::filesystem::path& file, ExportResult& result) {
    Handle(TDocStd_Document) doc = makeDocument(bodies);
    STEPCAFControl_Writer writer;
    writer.SetColorMode(true);
    writer.SetNameMode(true);
    std::vector<TopoDS_Shape> shapes;
    for (const ExportBody& body : bodies) {
        shapes.push_back(body.shape);
    }
    splitCornersIfShared(writer, shapes);
    if (!writer.Transfer(doc, STEPControl_AsIs)) {
        result.error = "The bodies could not be converted to STEP.";
    } else if (writer.Write(toUtf8(file).c_str()) != IFSelect_RetDone) {
        result.error = "The STEP file could not be written.";
    } else {
        result.ok = true;
    }
    closeDocument(doc);
}

// The names as UTF-8: the writer puts underscores for what is not Latin, and the first eight letters,
// as bytes, where the format wants plain ones.
void nameEntities(const IGESCAFControl_Writer& writer, const std::vector<ExportBody>& bodies) {
    const Handle(Transfer_FinderProcess) made = writer.TransferProcess();
    for (const ExportBody& body : bodies) {
        Handle(IGESData_IGESEntity) entity;
        if (!made->FindTypedTransient(TransferBRep::ShapeMapper(made, body.shape), STANDARD_TYPE(IGESData_IGESEntity), entity)) {
            continue;
        }
        if (std::all_of(body.name.begin(), body.name.end(), [](unsigned char c) { return c >= 32 && c < 127; })) {
            continue; // written as it is
        }
        std::string label;
        for (const unsigned char c : body.name) {
            if (c >= 32 && c < 127 && label.size() < 8) {
                label += static_cast<char>(c);
            }
        }
        label.insert(0, 8 - label.size(), ' ');
        entity->SetLabel(new TCollection_HAsciiString(label.c_str()));
        for (int i = 1; i <= entity->NbTypedProperties(STANDARD_TYPE(IGESBasic_Name)); ++i) {
            const Handle(IGESBasic_Name) name =
                Handle(IGESBasic_Name)::DownCast(entity->TypedProperty(STANDARD_TYPE(IGESBasic_Name), i));
            if (!name.IsNull()) {
                name->Init(1, new TCollection_HAsciiString(body.name.c_str()));
            }
        }
    }
}

// The same shape in several places gets its colour in one of them only: each a shape of its own.
std::vector<ExportBody> ownShapes(std::vector<ExportBody> bodies) {
    std::set<const TopoDS_TShape*> seen;
    for (ExportBody& body : bodies) {
        if (seen.insert(body.shape.TShape().get()).second && body.shape.Location().IsIdentity()) {
            continue;
        }
        const gp_Trsf at = body.shape.Location().Transformation();
        BRepBuilderAPI_Copy copy(body.shape.Located(TopLoc_Location()), true, false);
        const TopoDS_Shape own = copy.Shape().Moved(TopLoc_Location(at));
        // The coloured faces by their number: the copy has them in the same order, under other locations.
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> before, after;
        TopExp::MapShapes(body.shape, TopAbs_FACE, before);
        TopExp::MapShapes(own, TopAbs_FACE, after);
        std::vector<std::pair<TopoDS_Face, std::array<double, 3>>> faces;
        for (const auto& [face, color] : body.faces) {
            if (const int i = before.FindIndex(face); i > 0 && before.Extent() == after.Extent()) {
                faces.emplace_back(TopoDS::Face(after(i)), color);
            }
        }
        body.faces = std::move(faces);
        body.shape = own;
    }
    return bodies;
}

void writeIges(const std::vector<ExportBody>& given, const std::filesystem::path& file, ExportResult& result) {
    const std::vector<ExportBody> bodies = ownShapes(given);
    Handle(TDocStd_Document) doc = makeDocument(bodies);
    IGESCAFControl_Writer writer;
    // The header would name the Windows user.
    IGESData_GlobalSection header = writer.Model()->GlobalSection();
    const auto text = [](const std::string& s) { return Handle(TCollection_HAsciiString)(new TCollection_HAsciiString(s.c_str())); };
    const std::string name = toUtf8(file.filename());
    const bool plain = std::all_of(name.begin(), name.end(), [](unsigned char c) { return c >= 32 && c < 127; });
    header.SetFileName(text(plain ? name : "model.iges"));
    header.SetSendName(text("BrokenLiquid"));
    header.SetSystemId(text("BrokenLiquid"));
    header.SetAuthorName(text("BrokenLiquid"));
    writer.Model()->SetGlobalSection(header);
    writer.SetColorMode(true);
    writer.SetNameMode(true);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const bool converted = writer.Transfer(doc);
    if (converted) {
        nameEntities(writer, bodies);
    }
    if (!converted) {
        result.error = "The bodies could not be converted to IGES.";
    } else if (!out || !writer.Write(out) || !out.flush()) {
        result.error = "The IGES file could not be written.";
    } else {
        result.ok = true;
    }
    closeDocument(doc);
}

void writeBrep(const std::vector<ExportBody>& bodies, const std::filesystem::path& file, ExportResult& result) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const TopoDS_Shape shape = bodies.size() == 1 ? bodies.front().shape : TopoDS_Shape(compoundOf(bodies));
    if (out) {
        BRepTools::Write(shape, out, false, false, TopTools_FormatVersion_CURRENT);
    }
    if (!out || !out.flush()) {
        result.error = "The BREP file could not be written.";
    } else {
        result.ok = true;
    }
}

void writeStl(const std::vector<ExportBody>& bodies, const std::filesystem::path& file, bool ascii,
              ExportResult& result) {
    StlAPI_Writer writer;
    writer.ASCIIMode() = ascii;
    if (!writer.Write(compoundOf(bodies), toUtf8(file).c_str())) {
        result.error = "The STL file could not be written.";
        return;
    }
    result.ok = true;
}

void writeObj(const std::vector<ExportBody>& bodies, const std::filesystem::path& file, ExportResult& result) {
    Handle(TDocStd_Document) doc = makeDocument(bodies);
    RWObj_CafWriter writer(TCollection_AsciiString(toUtf8(file).c_str()));
    NCollection_IndexedDataMap<TCollection_AsciiString, TCollection_AsciiString> info;
    info.Add("Author", "BrokenLiquid");
    if (!writer.Perform(doc, info, Message_ProgressRange())) {
        result.error = "The OBJ file could not be written.";
    } else {
        result.ok = true;
    }
    closeDocument(doc);
}

// --- Binary glTF ------------------------------------------------------------------------------------
// OCCT's glTF writer needs RapidJSON, so BrokenLiquid writes the (small) format itself.

struct Mesh {
    std::vector<float> positions; // xyz, model units
    std::vector<float> normals;   // xyz
    std::vector<std::uint32_t> indices;
};

Mesh collectMesh(const TopoDS_Shape& shape) {
    Mesh mesh;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face& face = TopoDS::Face(ex.Current());
        TopLoc_Location loc;
        const Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(face, loc);
        if (tri.IsNull() || tri->NbTriangles() == 0) {
            continue;
        }
        if (!tri->HasNormals()) {
            BRepLib_ToolTriangulatedShape::ComputeNormals(face, tri);
        }
        const gp_Trsf trsf = loc.Transformation();
        const bool reversed = face.Orientation() == TopAbs_REVERSED;
        const auto base = static_cast<std::uint32_t>(mesh.positions.size() / 3);
        for (int i = 1; i <= tri->NbNodes(); ++i) {
            const gp_Pnt p = tri->Node(i).Transformed(trsf);
            gp_Dir n = tri->HasNormals() ? tri->Normal(i) : gp_Dir(0, 0, 1);
            n.Transform(trsf);
            if (reversed) {
                n.Reverse();
            }
            mesh.positions.insert(mesh.positions.end(), {float(p.X()), float(p.Y()), float(p.Z())});
            mesh.normals.insert(mesh.normals.end(), {float(n.X()), float(n.Y()), float(n.Z())});
        }
        for (int t = 1; t <= tri->NbTriangles(); ++t) {
            int a = 0, b = 0, c = 0;
            tri->Triangle(t).Get(a, b, c);
            if (reversed) {
                std::swap(b, c);
            }
            mesh.indices.insert(mesh.indices.end(), {base + std::uint32_t(a - 1), base + std::uint32_t(b - 1),
                                                     base + std::uint32_t(c - 1)});
        }
    }
    return mesh;
}

double srgbToLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }

template <class T>
void append(std::vector<char>& bin, const std::vector<T>& data) {
    const auto* bytes = reinterpret_cast<const char*>(data.data());
    bin.insert(bin.end(), bytes, bytes + data.size() * sizeof(T));
}

// The bodies that are one shape in one colour, in several places: written once.
struct Copies {
    TopoDS_Shape shape;            // in its own place
    std::vector<std::size_t> uses; // the bodies
};

std::vector<Copies> copiesOf(const std::vector<ExportBody>& bodies) {
    std::vector<Copies> all;
    std::map<std::tuple<const TopoDS_TShape*, TopAbs_Orientation, std::array<double, 3>>, std::size_t> known;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const TopoDS_Shape& shape = bodies[i].shape;
        const gp_Trsf at = shape.Location().Transformation();
        if (at.IsNegative() || std::abs(at.ScaleFactor() - 1.0) > 1e-12) { // a place turns and moves, nothing else
            all.push_back({shape, {i}});
            continue;
        }
        const auto [it, fresh] = known.try_emplace({shape.TShape().get(), shape.Orientation(), bodies[i].color}, all.size());
        if (fresh) {
            all.push_back({shape, {i}});
        } else if (Copies& same = all[it->second]; same.uses.size() == 1) {
            same.shape = shape.Located(TopLoc_Location());
            same.uses.push_back(i);
        } else {
            same.uses.push_back(i);
        }
    }
    return all;
}

const std::string& nameOf(const std::vector<ExportBody>& bodies, const Copies& copies) {
    const ExportBody& first = bodies[copies.uses.front()];
    return copies.uses.size() > 1 && !first.part.empty() ? first.part : first.name;
}

void writeGlb(const std::vector<ExportBody>& bodies, const std::filesystem::path& file, ExportResult& result) {
    constexpr int kFloat = 5126, kUint = 5125, kArrayBuffer = 34962, kElementBuffer = 34963, kTriangles = 4;
    std::vector<char> bin;
    json accessors = json::array(), views = json::array(), meshes = json::array(), materials = json::array();
    json children = json::array(), nodes = json::array();

    // Node 0 turns the model's millimetres into glTF's metres. Up is Y in both.
    nodes.push_back({{"name", "BrokenLiquid"}, {"scale", {0.001, 0.001, 0.001}}});

    auto addView = [&](const auto& data, int target) {
        const std::size_t offset = bin.size();
        append(bin, data);
        views.push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", bin.size() - offset}, {"target", target}});
        return views.size() - 1;
    };

    for (const Copies& copies : copiesOf(bodies)) {
        const Mesh mesh = collectMesh(copies.shape);
        if (mesh.indices.empty()) {
            continue;
        }
        const std::string& name = nameOf(bodies, copies);
        std::array<float, 3> lo{}, hi{};
        lo.fill(std::numeric_limits<float>::max());
        hi.fill(std::numeric_limits<float>::lowest());
        for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
            lo[i % 3] = std::min(lo[i % 3], mesh.positions[i]);
            hi[i % 3] = std::max(hi[i % 3], mesh.positions[i]);
        }
        const std::size_t vertices = mesh.positions.size() / 3;
        const std::size_t position = accessors.size();
        accessors.push_back({{"bufferView", addView(mesh.positions, kArrayBuffer)}, {"componentType", kFloat},
                             {"count", vertices}, {"type", "VEC3"}, {"min", lo}, {"max", hi}});
        accessors.push_back({{"bufferView", addView(mesh.normals, kArrayBuffer)}, {"componentType", kFloat},
                             {"count", vertices}, {"type", "VEC3"}});
        accessors.push_back({{"bufferView", addView(mesh.indices, kElementBuffer)}, {"componentType", kUint},
                             {"count", mesh.indices.size()}, {"type", "SCALAR"}});

        const auto& c = bodies[copies.uses.front()].color;
        materials.push_back({{"name", name},
                             {"pbrMetallicRoughness",
                              {{"baseColorFactor", {srgbToLinear(c[0]), srgbToLinear(c[1]), srgbToLinear(c[2]), 1.0}},
                               {"metallicFactor", 0.0},
                               {"roughnessFactor", 0.6}}}});
        meshes.push_back({{"name", name},
                          {"primitives",
                           {{{"attributes", {{"POSITION", position}, {"NORMAL", position + 1}}},
                             {"indices", position + 2},
                             {"material", materials.size() - 1},
                             {"mode", kTriangles}}}}});
        for (const std::size_t use : copies.uses) {
            json node{{"name", bodies[use].name}, {"mesh", meshes.size() - 1}};
            if (copies.uses.size() > 1) {
                const gp_Trsf at = bodies[use].shape.Location().Transformation();
                json matrix = json::array(); // by columns
                for (int column = 1; column <= 4; ++column) {
                    for (int row = 1; row <= 3; ++row) {
                        matrix.push_back(at.Value(row, column));
                    }
                    matrix.push_back(column == 4 ? 1.0 : 0.0);
                }
                node["matrix"] = std::move(matrix);
            }
            children.push_back(nodes.size());
            nodes.push_back(std::move(node));
        }
    }
    if (meshes.empty()) {
        result.error = "The bodies have no triangles to export.";
        return;
    }
    nodes[0]["children"] = children;

    const json gltf{{"asset", {{"version", "2.0"}, {"generator", "BrokenLiquid"}}},
                    {"scene", 0},
                    {"scenes", {{{"nodes", {0}}}}},
                    {"nodes", nodes},
                    {"meshes", meshes},
                    {"materials", materials},
                    {"accessors", accessors},
                    {"bufferViews", views},
                    {"buffers", {{{"byteLength", bin.size()}}}}};

    std::string text = gltf.dump();
    text.resize((text.size() + 3) / 4 * 4, ' '); // chunks are 4-byte aligned
    bin.resize((bin.size() + 3) / 4 * 4, '\0');

    auto u32 = [](std::ofstream& out, std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        result.error = "The file could not be created.";
        return;
    }
    u32(out, 0x46546C67); // "glTF"
    u32(out, 2);
    u32(out, static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + bin.size()));
    u32(out, static_cast<std::uint32_t>(text.size()));
    u32(out, 0x4E4F534A); // "JSON"
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    u32(out, static_cast<std::uint32_t>(bin.size()));
    u32(out, 0x004E4942); // "BIN"
    out.write(bin.data(), static_cast<std::streamsize>(bin.size()));
    out.close();
    if (!out) {
        result.error = "The glTF file could not be written.";
        return;
    }
    result.ok = true;
}

// --- 3MF -------------------------------------------------------------------------------------------
// A zip of XML (3MF core specification 1.3): one object per body. Slicers want closed meshes whose
// triangles share vertices, so the faces' own vertices along their common edges are welded.

struct WeldedMesh {
    std::vector<std::array<float, 3>> vertices;
    std::vector<std::array<std::uint32_t, 3>> triangles;
};

WeldedMesh weld(const Mesh& mesh, double tolerance) {
    WeldedMesh welded;
    const double cell = tolerance * 2.0;
    struct Key {
        std::int64_t x, y, z;
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        std::size_t operator()(const Key& k) const {
            return std::hash<std::int64_t>()(k.x * 73856093 ^ k.y * 19349663 ^ k.z * 83492791);
        }
    };
    std::unordered_map<Key, std::vector<std::uint32_t>, Hash> cells;
    const auto keyOf = [cell](double x, double y, double z) {
        return Key{std::int64_t(std::floor(x / cell)), std::int64_t(std::floor(y / cell)), std::int64_t(std::floor(z / cell))};
    };
    std::vector<std::uint32_t> map(mesh.positions.size() / 3);
    for (std::size_t i = 0; i < map.size(); ++i) {
        const float* p = &mesh.positions[i * 3];
        const Key key = keyOf(p[0], p[1], p[2]);
        std::uint32_t found = std::numeric_limits<std::uint32_t>::max();
        for (std::int64_t dx = -1; dx <= 1 && found == std::numeric_limits<std::uint32_t>::max(); ++dx) {
            for (std::int64_t dy = -1; dy <= 1 && found == std::numeric_limits<std::uint32_t>::max(); ++dy) {
                for (std::int64_t dz = -1; dz <= 1; ++dz) {
                    const auto it = cells.find(Key{key.x + dx, key.y + dy, key.z + dz});
                    if (it == cells.end()) {
                        continue;
                    }
                    for (std::uint32_t v : it->second) {
                        const auto& q = welded.vertices[v];
                        const double d2 = (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]);
                        if (d2 <= tolerance * tolerance) {
                            found = v;
                            break;
                        }
                    }
                    if (found != std::numeric_limits<std::uint32_t>::max()) {
                        break;
                    }
                }
            }
        }
        if (found == std::numeric_limits<std::uint32_t>::max()) {
            found = static_cast<std::uint32_t>(welded.vertices.size());
            welded.vertices.push_back({p[0], p[1], p[2]});
            cells[key].push_back(found);
        }
        map[i] = found;
    }
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t a = map[mesh.indices[t]], b = map[mesh.indices[t + 1]], c = map[mesh.indices[t + 2]];
        if (a != b && b != c && a != c) { // welding can close up a sliver
            welded.triangles.push_back({a, b, c});
        }
    }
    return welded;
}

void appendNumber(std::string& out, double value) {
    char buffer[32];
    const auto [end, ec] = std::to_chars(buffer, buffer + sizeof buffer, static_cast<float>(value)); // shortest, no locale
    out.append(buffer, ec == std::errc() ? end : buffer);
}

std::string xmlEscaped(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }
    }
    return out;
}

std::string hexColor(const std::array<double, 3>& srgb) {
    static const char* const digits = "0123456789ABCDEF";
    std::string out = "#";
    for (const double c : srgb) {
        const int v = std::clamp(static_cast<int>(std::lround(c * 255.0)), 0, 255);
        out += digits[v / 16];
        out += digits[v % 16];
    }
    return out;
}

void writeThreeMf(const std::vector<ExportBody>& bodies, const std::filesystem::path& file, ExportResult& result) {
    std::string model;
    model.reserve(1 << 20);
    model += R"(<?xml version="1.0" encoding="UTF-8"?>)" "\n"
             R"(<model unit="millimeter" xml:lang="en-US" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">)" "\n"
             R"( <metadata name="Application">BrokenLiquid</metadata>)" "\n"
             " <resources>\n  <basematerials id=\"1\">\n";
    for (const ExportBody& body : bodies) {
        model += "   <base name=\"" + xmlEscaped(body.name) + "\" displaycolor=\"" + hexColor(body.color) + "\"/>\n";
    }
    model += "  </basematerials>\n";
    std::string build = " <build>\n";
    int id = 2;
    for (const Copies& copies : copiesOf(bodies)) {
        const WeldedMesh mesh = weld(collectMesh(copies.shape), meshTolerance(copies.shape, MeshQuality::Fine).linear * 0.05);
        if (mesh.triangles.empty()) {
            continue;
        }
        model += "  <object id=\"" + std::to_string(id) + "\" type=\"model\" name=\"" + xmlEscaped(nameOf(bodies, copies)) +
                 "\" pid=\"1\" pindex=\"" + std::to_string(copies.uses.front()) + "\">\n   <mesh>\n    <vertices>\n";
        for (const auto& v : mesh.vertices) {
            model += "     <vertex x=\"";
            appendNumber(model, v[0]);
            model += "\" y=\"";
            appendNumber(model, v[1]);
            model += "\" z=\"";
            appendNumber(model, v[2]);
            model += "\"/>\n";
        }
        model += "    </vertices>\n    <triangles>\n";
        for (const auto& t : mesh.triangles) {
            model += "     <triangle v1=\"" + std::to_string(t[0]) + "\" v2=\"" + std::to_string(t[1]) + "\" v3=\"" +
                     std::to_string(t[2]) + "\"/>\n";
        }
        model += "    </triangles>\n   </mesh>\n  </object>\n";
        for (const std::size_t use : copies.uses) {
            build += "  <item objectid=\"" + std::to_string(id) + "\"";
            if (copies.uses.size() > 1) {
                const gp_Trsf at = bodies[use].shape.Location().Transformation();
                build += " transform=\"";
                for (int column = 1; column <= 4; ++column) {
                    for (int row = 1; row <= 3; ++row) {
                        build += column + row > 2 ? " " : "";
                        appendNumber(build, at.Value(row, column));
                    }
                }
                build += "\" partnumber=\"" + xmlEscaped(bodies[use].name) + "\"";
            }
            build += "/>\n";
        }
        ++id;
    }
    if (id == 2) {
        result.error = "The bodies have no triangles to export.";
        return;
    }
    model += " </resources>\n" + build + " </build>\n</model>\n";

    const QByteArray types = R"(<?xml version="1.0" encoding="UTF-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
 <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
 <Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/>
</Types>
)";
    const QByteArray relations = R"(<?xml version="1.0" encoding="UTF-8"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
 <Relationship Target="/3D/3dmodel.model" Id="rel0" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/>
</Relationships>
)";
    {
        QZipWriter zip(QString::fromStdU16String(file.u16string()));
        if (zip.status() != QZipWriter::NoError) {
            result.error = "The file could not be created.";
            return;
        }
        zip.setCompressionPolicy(QZipWriter::AlwaysCompress);
        zip.addFile(QStringLiteral("[Content_Types].xml"), types);
        zip.addFile(QStringLiteral("_rels/.rels"), relations);
        zip.addFile(QStringLiteral("3D/3dmodel.model"), QByteArray::fromStdString(model));
        zip.close();
        if (zip.status() != QZipWriter::NoError) {
            result.error = "The 3MF file could not be written.";
            return;
        }
    }
    result.ok = true;
}

} // namespace

std::optional<ExportFormat> exportFormatFor(const std::filesystem::path& file) {
    const std::string ext = lower(toUtf8(file.extension()));
    if (ext == ".step" || ext == ".stp") {
        return ExportFormat::Step;
    }
    if (ext == ".iges" || ext == ".igs") {
        return ExportFormat::Iges;
    }
    if (ext == ".brep" || ext == ".brp") {
        return ExportFormat::Brep;
    }
    if (ext == ".stl") {
        return ExportFormat::Stl;
    }
    if (ext == ".obj") {
        return ExportFormat::Obj;
    }
    if (ext == ".glb") {
        return ExportFormat::Glb;
    }
    if (ext == ".3mf") {
        return ExportFormat::ThreeMf;
    }
    return std::nullopt;
}

const char* exportExtension(ExportFormat format) {
    switch (format) {
    case ExportFormat::Step: return "step";
    case ExportFormat::Iges: return "iges";
    case ExportFormat::Brep: return "brep";
    case ExportFormat::Stl: return "stl";
    case ExportFormat::Obj: return "obj";
    case ExportFormat::Glb: return "glb";
    case ExportFormat::ThreeMf: return "3mf";
    }
    return "";
}

bool isMeshFormat(ExportFormat format) {
    return format == ExportFormat::Stl || format == ExportFormat::Obj || format == ExportFormat::Glb ||
           format == ExportFormat::ThreeMf;
}

TopoDS_Shape detachedCopy(const TopoDS_Shape& shape) {
    if (shape.IsNull()) {
        return shape;
    }
    BRepBuilderAPI_Copy copy(shape, true, false);
    return copy.Shape();
}

MeshTolerance meshTolerance(const TopoDS_Shape& shape, MeshQuality quality) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    const double size = box.IsVoid() ? 1.0 : std::sqrt(box.SquareExtent());
    constexpr double deg = std::numbers::pi / 180.0;
    switch (quality) {
    case MeshQuality::Coarse: return {std::max(size * 0.003, 1e-3), 30.0 * deg};
    case MeshQuality::Fine: return {std::max(size * 0.0002, 1e-4), 8.0 * deg};
    case MeshQuality::Normal: break;
    }
    return {std::max(size * 0.001, 5e-4), 15.0 * deg};
}

MeshTolerance meshTolerance(const TopoDS_Shape& shape, const ExportOptions& options) {
    MeshTolerance t = meshTolerance(shape, options.quality);
    if (options.tolerance > 0.0) {
        t.linear = std::max(options.tolerance, 1e-4);
    }
    return t;
}

double finestTolerance(const TopoDS_Shape& shape) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    const double finest = box.IsVoid() ? 1e-4 : std::max(1e-4, 2e-6 * std::sqrt(box.SquareExtent()));
    const double digit = std::pow(10.0, std::floor(std::log10(finest) + 1e-9));
    return std::ceil(finest / digit - 1e-9) * digit; // a round number, to be said
}

std::array<double, 3> toOrigin(const Bnd_Box& box) {
    if (box.IsVoid()) {
        return {0.0, 0.0, 0.0};
    }
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return {-std::round((x0 + x1) / 2.0), -std::round((y0 + y1) / 2.0), -std::round((z0 + z1) / 2.0)};
}

namespace {

// What a format that keeps seven digits of a coordinate does to a model far from the origin: how many triangles
// have two corners in one place then, and how far (mm) corners can move. `placed`: the file has the copies of a body
// where they are, not its own coordinates and their places.
struct Rounding {
    std::size_t lost = 0;
    double step = 0.0;
};

Rounding roundingOf(const std::vector<ExportBody>& bodies, bool placed) {
    Rounding out;
    double farthest = 0.0;
    std::set<const TopoDS_TShape*> seen;
    for (const ExportBody& body : bodies) {
        if (!placed && !seen.insert(body.shape.TShape().get()).second) {
            continue;
        }
        const TopoDS_Shape shape = placed ? body.shape : body.shape.Located(TopLoc_Location());
        for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
            TopLoc_Location loc;
            const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(TopoDS::Face(ex.Current()), loc);
            if (mesh.IsNull()) {
                continue;
            }
            const gp_Trsf at = loc.Transformation();
            std::vector<gp_Pnt> nodes(static_cast<size_t>(mesh->NbNodes()) + 1);
            for (int i = 1; i <= mesh->NbNodes(); ++i) {
                const gp_Pnt p = nodes[static_cast<size_t>(i)] = mesh->Node(i).Transformed(at);
                farthest = std::max({farthest, std::abs(p.X()), std::abs(p.Y()), std::abs(p.Z())});
            }
            const auto meet = [&](int i, int j) {
                const gp_Pnt &p = nodes[static_cast<size_t>(i)], &q = nodes[static_cast<size_t>(j)];
                return float(p.X()) == float(q.X()) && float(p.Y()) == float(q.Y()) && float(p.Z()) == float(q.Z()) && p.Distance(q) > 1e-3;
            };
            for (int i = 1; i <= mesh->NbTriangles(); ++i) {
                int n[3];
                mesh->Triangle(i).Get(n[0], n[1], n[2]);
                out.lost += meet(n[0], n[1]) || meet(n[1], n[2]) || meet(n[2], n[0]);
            }
        }
    }
    const float edge = static_cast<float>(farthest);
    out.step = double(std::nextafter(edge, std::numeric_limits<float>::infinity())) - double(edge);
    return out;
}

} // namespace

void writeExport(const std::filesystem::path& file, ExportResult& result,
                 const std::function<void(const std::filesystem::path&)>& write) {
    std::string error;
    const auto writes = [&](const std::filesystem::path& to) {
        write(to);
        return result.ok;
    };
    if (!safefile::writeBeside(file, writes, error)) {
        result.ok = false;
        if (!error.empty()) {
            result.error = toUtf8(file.filename()) + " could not be written: " + error;
        }
    }
}

ExportResult exportBodies(const std::vector<ExportBody>& bodies, const std::filesystem::path& file,
                          ExportFormat format, const ExportOptions& options) {
    ExportResult result;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<ExportBody> valid;
    for (const ExportBody& body : bodies) {
        if (!body.shape.IsNull() && (!isMeshFormat(format) || !isSurface(body.shape))) {
            valid.push_back(body);
        }
    }
    if (valid.empty()) {
        result.error = "There is nothing to export.";
        return result;
    }
    std::set<const TopoDS_TShape*> shapes;
    for (const ExportBody& body : valid) {
        shapes.insert(body.shape.TShape().get());
    }
    result.bodies = valid.size();
    result.shapes = shapes.size();
    try {
        if (options.atOrigin) {
            Bnd_Box box;
            for (const ExportBody& body : valid) {
                BRepBndLib::Add(body.shape, box);
            }
            result.moved = toOrigin(box);
            gp_Trsf move;
            move.SetTranslation(gp_Vec(result.moved[0], result.moved[1], result.moved[2]));
            for (ExportBody& body : valid) {
                body.shape.Move(TopLoc_Location(move));
                for (auto& [face, color] : body.faces) {
                    face.Move(TopLoc_Location(move));
                }
            }
        }
        if (isMeshFormat(format)) {
            int openFaces = 0;
            result.triangles = meshBodies(valid, options, openFaces);
            if (openFaces > 0) {
                result.warning = "The mesh has gaps: " + std::to_string(openFaces) + (openFaces == 1 ? " face" : " faces") +
                                 " could not be given triangles as far as the outline. Try another quality, or change the features there.";
            }
            if (format == ExportFormat::Stl || format == ExportFormat::Glb) {
                const Rounding rounding = roundingOf(valid, format == ExportFormat::Stl);
                if (rounding.lost > 0 || rounding.step > 0.01) {
                    std::ostringstream text;
                    text.precision(2);
                    text << (result.warning.empty() ? "" : " ") << "This format keeps seven digits of a coordinate. So far from the origin that is steps of "
                         << rounding.step << " mm";
                    if (rounding.lost > 0) {
                        text << ", and " << rounding.lost << (rounding.lost == 1 ? " triangle" : " triangles") << " shrank to nothing";
                    }
                    text << ". Put the model at the origin, or use 3MF or STEP, which keep more digits.";
                    result.warning += text.str();
                }
            }
        }
        writeExport(file, result, [&](const std::filesystem::path& to) {
            switch (format) {
            case ExportFormat::Step: writeStep(valid, to, result); break;
            case ExportFormat::Iges: writeIges(valid, to, result); break;
            case ExportFormat::Brep: writeBrep(valid, to, result); break;
            case ExportFormat::Stl: writeStl(valid, to, options.stlAscii, result); break;
            case ExportFormat::Obj: writeObj(valid, to, result); break;
            case ExportFormat::Glb: writeGlb(valid, to, result); break;
            case ExportFormat::ThreeMf: writeThreeMf(valid, to, result); break;
            }
        });
    } catch (const Standard_Failure& f) {
        result.ok = false;
        result.error = std::string("Geometry kernel error: ") + f.what();
    } catch (const std::exception& e) {
        result.ok = false;
        result.error = e.what();
    }
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!result.warning.empty()) {
        spdlog::warn("export to {}: {}", toUtf8(file), result.warning);
    }
    if (result.ok) {
        spdlog::info("exported {} body(s) to {} ({} triangles) in {:.2f}s", valid.size(), toUtf8(file),
                     result.triangles, result.seconds);
    } else {
        spdlog::warn("export to {} failed: {}", toUtf8(file), result.error);
    }
    return result;
}

} // namespace bl::kernel
