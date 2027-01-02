#include "Model.h"

#include "kernel/Naming.h"
#include <BRepAlgoAPI_Section.hxx>
#include <BRep_Builder.hxx>
#include <Poly_Triangulation.hxx>
#include <TopoDS_Face.hxx>
#include <nlohmann/json.hpp>
#include <BinTools.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>

#include <algorithm>
#include <bit>
#include <cmath>
#include <sstream>
#include <stdexcept>

namespace bl::web {
namespace {

constexpr std::string_view signature = "BLVIEW";
constexpr uint32_t version = 1;
constexpr uint32_t maxItems = 100000;

void check(bool ok) {
    if (!ok) {
        throw std::runtime_error("Incomplete or damaged BrokenLiquid view.");
    }
}

struct Writer {
    std::string bytes{signature};
    void number(uint32_t n) {
        for (int i = 0; i < 4; ++i) {
            bytes.push_back(static_cast<char>(n >> (8 * i)));
        }
    }
    void block(std::string_view data) {
        check(data.size() + bytes.size() + 4 <= maxBytes);
        number(static_cast<uint32_t>(data.size()));
        bytes.append(data);
    }
    void finish(const Finish& f) {
        for (float v : {f.rgb[0], f.rgb[1], f.rgb[2], f.metalness, f.roughness, f.transparency}) {
            number(std::bit_cast<uint32_t>(v));
        }
    }
};

struct Reader {
    std::string_view data;
    std::string_view take(size_t n) {
        check(n <= data.size());
        const auto result = data.substr(0, n);
        data.remove_prefix(n);
        return result;
    }
    uint32_t number() {
        uint32_t value = 0;
        int shift = 0;
        for (unsigned char b : take(4)) {
            value |= uint32_t(b) << shift;
            shift += 8;
        }
        return value;
    }
    int count(uint32_t limit = maxItems) {
        const auto n = number();
        check(n <= limit);
        return static_cast<int>(n);
    }
    Finish finish() {
        Finish f;
        for (float* v : {&f.rgb[0], &f.rgb[1], &f.rgb[2], &f.metalness, &f.roughness, &f.transparency}) {
            *v = std::bit_cast<float>(number());
            check(*v >= 0 && *v <= 1);
        }
        return f;
    }
};

// The single-buffer, millimetre scene written by writeGlb. glTF 2.0, sections 2.6 and 2.10.
// Use the existing triangles. A mesh gives the viewer no analytic surfaces to measure.
Model glb(Reader in) {
    using Json = nlohmann::json;
    const auto size = in.data.size();
    check(in.number() == 0x46546c67 && in.number() == 2 && in.number() == size);
    const auto length = in.number();
    check(in.number() == 0x4e4f534a);
    const auto doc = Json::parse(in.take(length), [](int depth, auto, auto&) {
        check(depth < 32);
        return true;
    });
    const auto n = in.number();
    check(in.number() == 0x004e4942 && in.data.size() == n);
    check(doc.at("asset").at("generator") == "BrokenLiquid" && doc.at("asset").at("version") == "2.0");
    const auto& nodes = doc.at("nodes");
    const auto& meshes = doc.at("meshes");
    check(nodes.is_array() && nodes.size() > 1 && nodes.size() <= maxItems);
    check(meshes.is_array() && !meshes.empty() && meshes.size() <= maxItems);
    check(nodes.at(0).at("scale") == Json::array({0.001, 0.001, 0.001}));
    const auto index = [](const Json& item) {
        check(item.is_number_unsigned() && item < maxBytes);
        return item.get<size_t>();
    };
    size_t remaining = n;
    const auto stream = [&](const Json& id, bool points) {
        const auto& accessor = doc.at("accessors").at(index(id));
        const auto& view = doc.at("bufferViews").at(index(accessor.at("bufferView")));
        check(accessor.at("componentType") == (points ? 5126 : 5125));
        check(accessor.at("type") == (points ? "VEC3" : "SCALAR"));
        check(view.at("buffer") == 0 && !view.contains("byteStride") && !accessor.contains("byteOffset"));
        const size_t offset = index(view.at("byteOffset")), bytes = index(view.at("byteLength"));
        check(offset <= n && bytes <= n - offset && bytes > 0 && bytes <= remaining && bytes % 12 == 0);
        check(bytes / (points ? 12 : 4) == index(accessor.at("count")));
        remaining -= bytes;
        return Reader{in.data.substr(offset, bytes)};
    };
    Model model;
    for (const auto& mesh : meshes) {
        const auto& primitive = mesh.at("primitives").at(0);
        auto points = stream(primitive.at("attributes").at("POSITION"), true);
        auto indices = stream(primitive.at("indices"), false);
        const int vertices = static_cast<int>(points.data.size() / 12);
        const int triangles = static_cast<int>(indices.data.size() / 12);
        auto& body = model.bodies.emplace_back();
        const auto& rgb = doc.at("materials").at(index(primitive.at("material"))).at("pbrMetallicRoughness").at("baseColorFactor");
        for (int i = 0; i < 3; ++i) {
            const float x = rgb.at(i).get<float>();
            check(x >= 0 && x <= 1);
            body.material.rgb[i] = x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.f / 2.4f) - 0.055f;
        }
        Handle(Poly_Triangulation) data = new Poly_Triangulation(vertices, triangles, false);
        const auto coordinate = [&] {
            const float x = std::bit_cast<float>(points.number());
            check(std::isfinite(x) && std::abs(x) < 1.e12f);
            return x;
        };
        for (int i = 1; i <= vertices; ++i) {
            const gp_Pnt point{coordinate(), coordinate(), coordinate()};
            data->SetNode(i, point);
        }
        const auto vertex = [&] { return indices.count(vertices - 1) + 1; };
        for (int i = 1; i <= triangles; ++i) {
            const Poly_Triangle triangle{vertex(), vertex(), vertex()};
            data->SetTriangle(i, triangle);
        }
        TopoDS_Face face;
        data->ComputeNormals();
        BRep_Builder().MakeFace(face, data);
        body.shape = face;
    }
    for (size_t i = 1; i < nodes.size(); ++i) {
        const auto& source = nodes.at(i);
        auto& node = model.nodes.emplace_back();
        node.name = source.at("name").get<std::string>();
        const auto body = index(source.at("mesh"));
        check(body < model.bodies.size());
        node.body = static_cast<int>(body);
        if (source.contains("matrix")) {
            const auto m = source.at("matrix").get<std::array<double, 16>>();
            for (const double x : m) check(std::isfinite(x) && std::abs(x) < 1.e12);
            node.local.SetValues(m[0],m[4],m[8],m[12], m[1],m[5],m[9],m[13], m[2],m[6],m[10],m[14]);
            check(std::abs(node.local.ScaleFactor() - 1) < 1.e-7);
        }
    }
    return model;
}

} // namespace

gp_Trsf Model::world(int index) const {
    gp_Trsf t;
    while (index >= 0) {
        const auto& node = nodes.at(index);
        t.PreMultiply(node.local);
        index = node.parent;
    }
    return t;
}

TopoDS_Shape Model::placed(int index) const {
    return bodies.at(nodes.at(index).body).shape.Moved(TopLoc_Location(world(index)));
}

std::string encode(const Model& m) {
    if (m.bodies.empty()) {
        throw std::runtime_error("Show a body before sharing the model.");
    }
    check(m.bodies.size() <= maxItems && m.nodes.size() <= maxItems);
    Writer out;
    out.number(version);
    out.number(static_cast<uint32_t>(m.units.system));
    out.number(m.units.decimals);
    out.number(m.units.angleDecimals);
    out.number(static_cast<uint32_t>(m.bodies.size()));
    for (const auto& body : m.bodies) {
        std::ostringstream bin(std::ios::binary);
        BinTools::Write(body.shape, bin, false, false, BinTools_FormatVersion_CURRENT);
        check(bin.good() && !body.shape.IsNull() && body.faces.size() <= maxItems);
        out.block(bin.str());
        out.finish(body.material);
        out.number(static_cast<uint32_t>(body.faces.size()));
        for (const auto& [index, material] : body.faces) {
            out.number(index);
            out.finish(material);
        }
    }
    out.number(static_cast<uint32_t>(m.nodes.size()));
    for (const auto& node : m.nodes) {
        out.block(node.name);
        out.number(node.parent + 1);
        out.number(node.body + 1);
        out.number(node.transparent);
        for (int row = 1; row <= 3; ++row) {
            for (int col = 1; col <= 4; ++col) {
                const auto bits = std::bit_cast<uint64_t>(node.local.Value(row, col));
                out.number(static_cast<uint32_t>(bits));
                out.number(static_cast<uint32_t>(bits >> 32));
            }
        }
    }
    check(out.bytes.size() <= maxBytes);
    return std::move(out.bytes);
}

Model decode(std::string_view bytes) {
    check(bytes.size() <= maxBytes);
    Reader in{bytes};
    if (bytes.starts_with("glTF")) {
        try {
            return glb(in);
        } catch (...) {
            throw std::runtime_error("Choose a complete GLB file exported by BrokenLiquid.");
        }
    }
    if (in.take(signature.size()) != signature || in.number() != version) {
        throw std::runtime_error("Choose a .blview or BrokenLiquid .glb file.");
    }
    Model m;
    m.units = {static_cast<UnitSystem>(in.count(3)), in.count(12), in.count(12)};
    const int bodies = in.count();
    check(bodies > 0);
    for (int i = 0; i < bodies; ++i) {
        auto& body = m.bodies.emplace_back();
        std::istringstream bin(std::string(in.take(in.number())), std::ios::binary);
        BinTools::Read(body.shape, bin);
        check(!body.shape.IsNull() && !bin.fail());
        body.material = in.finish();
        const int overrides = in.count();
        if (overrides) {
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
            TopExp::MapShapes(body.shape, TopAbs_FACE, faces);
            for (int f = 0; f < overrides; ++f) {
                const int index = in.count(faces.Extent());
                check(index > 0);
                body.faces.emplace_back(index, in.finish());
            }
        }
    }
    const int nodes = in.count();
    int visible = 0;
    std::vector<int> depths;
    for (int i = 0; i < nodes; ++i) {
        Node& node = m.nodes.emplace_back();
        node.name = in.take(in.number());
        node.parent = in.count(i) - 1; // parents precede their children
        node.body = in.count(bodies) - 1;
        node.transparent = in.count(1) != 0;
        depths.push_back(node.parent < 0 ? 0 : depths[node.parent] + 1);
        check(depths.back() <= 128);
        visible += node.body >= 0;
        double v[12];
        for (double& item : v) {
            const uint64_t low = in.number();
            item = std::bit_cast<double>(low | (uint64_t(in.number()) << 32));
            check(std::isfinite(item));
        }
        node.local.SetValues(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11]);
        check(std::abs(node.local.ScaleFactor() - 1.) < 1e-7);
    }
    check(visible && in.data.empty());
    return m;
}

std::string measure(const TopoDS_Shape& first, const TopoDS_Shape& second, const Units& u) {
    if (!second.IsNull()) {
        const auto pair = kernel::measurePair(first, second);
        if (!pair.valid) {
            throw std::runtime_error("Pick two measurable entities.");
        }
        std::string result = "Distance  " + units::formatLength(pair.distance, u);
        if (pair.angle) {
            result += "\nAngle  " + units::formatAngle(*pair.angle, u);
        }
        return result;
    }
    const auto info = kernel::describe(first);
    std::string result = info.geometry;
    if (info.radius) {
        result += "\nRadius  " + units::formatLength(*info.radius, u);
    }
    if (info.kind == kernel::EntityKind::Edge) {
        result += "\nLength  " + units::formatLength(info.length, u);
    } else if (info.kind == kernel::EntityKind::Face) {
        result += "\nArea  " + units::formatArea(info.area, u);
    } else if (info.point) {
        result = "Point";
        for (double value : {info.point->X(), info.point->Y(), info.point->Z()}) {
            result += "  " + units::formatLength(value, u);
        }
    }
    return result;
}

gp_Pln sectionPlane(int axis, const TopoDS_Shape& face, double offset) {
    gp_Pln plane;
    if (axis >= 0 && axis < 3) {
        plane = gp_Pln(gp::Origin(), std::array{gp::DX(), gp::DY(), gp::DZ()}[axis]);
    } else {
        const auto flat = kernel::planeOfFace(face);
        if (!flat) {
            throw std::runtime_error("Pick a flat face for the section.");
        }
        plane = *flat;
    }
    plane.Translate(gp_Vec(plane.Axis().Direction()) * offset);
    return plane;
}

TopoDS_Shape section(const TopoDS_Shape& shape, const gp_Pln& plane) {
    BRepAlgoAPI_Section cut(shape, plane);
    check(cut.IsDone());
    return cut.Shape();
}

} // namespace bl::web
