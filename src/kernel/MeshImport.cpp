#include "kernel/MeshImport.h"

#include "core/CheckSum.h"
#include "core/ReadNumber.h"
#include "kernel/MeshSolid.h"

#include <BRepBuilderAPI_MakeShapeOnMesh.hxx>
#include <BRep_Builder.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_List.hxx>
#include <Poly_Triangle.hxx>
#include <Poly_Triangulation.hxx>
#include <RWStl.hxx>
#include <ShapeFix_Shell.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shell.hxx>

#include <QByteArray>
#include <QString>
#include <QXmlStreamReader>
#include <QtCore/private/qzipreader_p.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace bl::kernel {
namespace {

constexpr double kFar = 1e12;              // mm from the origin: further is a damaged file
constexpr qint64 kMaxModelBytes = 1ll << 29; // a 3MF model as XML; one of the largest meshes is far less

std::string tooMany(std::size_t triangles) {
    return "The mesh has " + std::to_string(triangles) + " triangles; at most " + std::to_string(kMaxMeshTriangles) +
           " can become a body. Reduce it in a mesh editor first.";
}

// Joins nodes closer than a millionth of the mesh's size (a mesh that repeats its corners for each
// triangle, as STL does), and drops triangles that have collapsed.
void weld(MeshBody& mesh) {
    if (mesh.nodes.empty()) {
        return;
    }
    double lo[3] = {std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    double hi[3] = {std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest()};
    for (const gp_Pnt& p : mesh.nodes) {
        for (int i = 0; i < 3; ++i) {
            lo[i] = std::min(lo[i], p.Coord(i + 1));
            hi[i] = std::max(hi[i], p.Coord(i + 1));
        }
    }
    const double size = std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) + (hi[2] - lo[2]) * (hi[2] - lo[2]));
    const double tolerance = std::max(size * 1e-6, 1e-9);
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
    std::unordered_map<Key, std::vector<int>, Hash> cells;
    std::vector<gp_Pnt> nodes;
    std::vector<int> map(mesh.nodes.size());
    for (std::size_t i = 0; i < mesh.nodes.size(); ++i) {
        const gp_Pnt& p = mesh.nodes[i];
        const Key key{std::int64_t(std::floor((p.X() - lo[0]) / cell)), std::int64_t(std::floor((p.Y() - lo[1]) / cell)),
                      std::int64_t(std::floor((p.Z() - lo[2]) / cell))};
        int found = -1;
        for (std::int64_t dx = -1; dx <= 1 && found < 0; ++dx) {
            for (std::int64_t dy = -1; dy <= 1 && found < 0; ++dy) {
                for (std::int64_t dz = -1; dz <= 1 && found < 0; ++dz) {
                    const auto it = cells.find(Key{key.x + dx, key.y + dy, key.z + dz});
                    if (it == cells.end()) {
                        continue;
                    }
                    for (const int n : it->second) {
                        if (nodes[n].SquareDistance(p) <= tolerance * tolerance) {
                            found = n;
                            break;
                        }
                    }
                }
            }
        }
        if (found < 0) {
            found = static_cast<int>(nodes.size());
            nodes.push_back(p);
            cells[key].push_back(found);
        }
        map[i] = found;
    }
    std::vector<std::array<int, 3>> triangles;
    triangles.reserve(mesh.triangles.size());
    for (const auto& t : mesh.triangles) {
        const std::array<int, 3> w{map[t[0]], map[t[1]], map[t[2]]};
        if (w[0] == w[1] || w[1] == w[2] || w[0] == w[2]) {
            continue;
        }
        const gp_Vec u(nodes[w[0]], nodes[w[1]]);
        const gp_Vec v(nodes[w[0]], nodes[w[2]]);
        if (u.Crossed(v).Magnitude() <= tolerance * tolerance) {
            continue; // no area: a line
        }
        triangles.push_back(w);
    }
    mesh.nodes = std::move(nodes);
    mesh.triangles = std::move(triangles);
}

// What a binary STL says it holds and does not: its reader takes what there is.
std::string stlProblem(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string start(1024, '\0');
    in.read(start.data(), static_cast<std::streamsize>(start.size()));
    start.resize(static_cast<std::size_t>(in.gcount()));
    if (start.size() < 84 || (start.starts_with("solid") && start.find("facet") != std::string::npos)) {
        return {}; // text
    }
    std::uint32_t count = 0;
    for (int i = 3; i >= 0; --i) {
        count = count << 8 | static_cast<unsigned char>(start[80 + static_cast<std::size_t>(i)]);
    }
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    const std::uintmax_t held = ec ? count : (size - 84) / 50;
    if (held >= count) {
        return {};
    }
    return "The file is not complete: it says it has " + std::to_string(count) + " triangles, but there are only " +
           std::to_string(held) + " in it.";
}

std::vector<MeshBody> readStl(const std::filesystem::path& file, std::string& error) {
    if (error = stlProblem(file); !error.empty()) {
        return {};
    }
    const Handle(Poly_Triangulation) tri = RWStl::ReadFile(toUtf8(file).c_str());
    if (tri.IsNull() || tri->NbTriangles() == 0) {
        error = "The file could not be read as STL.";
        return {};
    }
    if (static_cast<std::size_t>(tri->NbTriangles()) > kMaxMeshTriangles) {
        error = tooMany(static_cast<std::size_t>(tri->NbTriangles()));
        return {};
    }
    MeshBody mesh;
    mesh.name = toUtf8(file.stem());
    mesh.nodes.reserve(static_cast<std::size_t>(tri->NbNodes()));
    for (int i = 1; i <= tri->NbNodes(); ++i) {
        mesh.nodes.push_back(tri->Node(i));
    }
    for (int i = 1; i <= tri->NbTriangles(); ++i) {
        int a = 0, b = 0, c = 0;
        tri->Triangle(i).Get(a, b, c);
        mesh.triangles.push_back({a - 1, b - 1, c - 1});
    }
    return {std::move(mesh)};
}

bool parseDouble(std::string_view text, double& value) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    if (!text.empty() && text.front() == '+') {
        text.remove_prefix(1);
    }
    const auto [end, ec] = readNumber(text.data(), text.data() + text.size(), value);
    return ec == std::errc() && end != text.data();
}

// The diffuse colours in the material files an OBJ names, beside it. What cannot be read has none.
void readMaterials(const std::filesystem::path& file, std::map<std::string, Rgb>& colors) {
    std::error_code none;
    const auto size = std::filesystem::file_size(file, none);
    std::ifstream in(file, std::ios::binary);
    if (none || size > (16u << 20) || !in) {
        return;
    }
    std::string line, current;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::istringstream words(line);
        std::string word;
        words >> word;
        if (word == "newmtl") {
            std::getline(words >> std::ws, current);
        } else if (word == "Kd" && !current.empty()) {
            std::string part[3];
            Rgb c{};
            words >> part[0];
            const bool one = !(words >> part[1] >> part[2]); // "Kd 0.5" is a grey
            bool ok = true;
            for (int i = 0; i < 3; ++i) {
                ok = ok && parseDouble(part[one ? 0 : i], c[i]) && c[i] >= 0.0 && c[i] <= 1.0;
            }
            if (ok) {
                colors[current] = c;
            }
        }
    }
}

// OBJ: "v x y z" and "f a b c ..." (polygons, as fans; "a/t/n" and negative indices too). Each "o"
// starts a body; in a file without them, each "g". A body has the colour of the material most of it is made of.
std::vector<MeshBody> readObj(const std::filesystem::path& file, std::string& error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = "The file could not be opened.";
        return {};
    }
    std::vector<gp_Pnt> vertices;
    struct Body {
        std::string name;
        std::vector<std::array<int, 3>> triangles; // into vertices
        std::map<int, std::size_t> materials{};    // how many triangles are of each
    };
    std::map<std::string, Rgb> colors;
    std::vector<std::string> materials{std::string()}; // the names seen; the first: none
    int material = 0;
    std::vector<Body> objects(1), groups(1);
    bool sawObject = false;
    std::size_t triangleCount = 0;
    std::string line;
    std::vector<int> polygon;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::istringstream words(line);
        std::string word;
        words >> word;
        if (word == "v") {
            std::string x, y, z;
            words >> x >> y >> z;
            double c[3] = {};
            if (!parseDouble(x, c[0]) || !parseDouble(y, c[1]) || !parseDouble(z, c[2])) {
                error = "The file could not be read as OBJ: a vertex is not three numbers.";
                return {};
            }
            vertices.emplace_back(c[0], c[1], c[2]);
        } else if (word == "f") {
            polygon.clear();
            for (std::string corner; words >> corner;) {
                int index = 0;
                const std::string_view number = std::string_view(corner).substr(0, corner.find('/'));
                const auto [end, ec] = std::from_chars(number.data(), number.data() + number.size(), index);
                if (ec != std::errc() || index == 0) {
                    error = "The file could not be read as OBJ: a face has a corner that is not a number.";
                    return {};
                }
                index = index > 0 ? index - 1 : static_cast<int>(vertices.size()) + index;
                if (index < 0 || index >= static_cast<int>(vertices.size())) {
                    error = "The file could not be read as OBJ: a face has a corner that is not a vertex.";
                    return {};
                }
                polygon.push_back(index);
            }
            for (std::size_t i = 2; i < polygon.size(); ++i) {
                if (++triangleCount > kMaxMeshTriangles) {
                    error = tooMany(triangleCount);
                    return {};
                }
                objects.back().triangles.push_back({polygon[0], polygon[i - 1], polygon[i]});
                groups.back().triangles.push_back({polygon[0], polygon[i - 1], polygon[i]});
                ++objects.back().materials[material];
                ++groups.back().materials[material];
            }
        } else if (word == "mtllib") {
            std::string name;
            std::getline(words >> std::ws, name);
            const std::filesystem::path beside = std::filesystem::path(QString::fromUtf8(name.c_str()).toStdU16String()).filename();
            if (!beside.empty()) {
                readMaterials(file.parent_path() / beside, colors);
            }
        } else if (word == "usemtl") {
            std::string name;
            std::getline(words >> std::ws, name);
            const auto at = std::ranges::find(materials, name);
            material = static_cast<int>(at - materials.begin());
            if (at == materials.end()) {
                materials.push_back(name);
            }
        } else if (word == "o" || word == "g") {
            std::string name;
            std::getline(words >> std::ws, name);
            std::vector<Body>& bodies = word == "o" ? objects : groups;
            sawObject = sawObject || word == "o";
            if (!bodies.back().triangles.empty()) {
                bodies.emplace_back();
            }
            bodies.back().name = name;
        }
    }
    std::vector<MeshBody> out;
    for (Body& body : sawObject ? objects : groups) {
        if (body.triangles.empty()) {
            continue;
        }
        MeshBody mesh;
        mesh.name = body.name.empty() ? toUtf8(file.stem()) : body.name;
        std::unordered_map<int, int> local;
        for (const auto& t : body.triangles) {
            std::array<int, 3> l{};
            for (int i = 0; i < 3; ++i) {
                const auto [it, added] = local.try_emplace(t[i], static_cast<int>(mesh.nodes.size()));
                if (added) {
                    mesh.nodes.push_back(vertices[t[i]]);
                }
                l[i] = it->second;
            }
            mesh.triangles.push_back(l);
        }
        const auto most = std::ranges::max_element(body.materials, {}, [](const auto& m) { return m.second; });
        if (most != body.materials.end()) {
            if (const auto c = colors.find(materials[static_cast<std::size_t>(most->first)]); c != colors.end()) {
                mesh.color = c->second;
            }
        }
        out.push_back(std::move(mesh));
    }
    if (out.empty()) {
        error = "The OBJ file has no faces.";
    }
    return out;
}

// --- 3MF (core specification 1.3) ---------------------------------------------------------------------

// An affine map, as 3MF writes it: p' = (x, y, z, 1) * m, m being 4 rows of 3.
struct Affine {
    double m[4][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};

    gp_Pnt operator()(const gp_Pnt& p) const {
        return {p.X() * m[0][0] + p.Y() * m[1][0] + p.Z() * m[2][0] + m[3][0],
                p.X() * m[0][1] + p.Y() * m[1][1] + p.Z() * m[2][1] + m[3][1],
                p.X() * m[0][2] + p.Y() * m[1][2] + p.Z() * m[2][2] + m[3][2]};
    }
    // This one first, then `outer`.
    Affine then(const Affine& outer) const {
        Affine r;
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 3; ++j) {
                r.m[i][j] = m[i][0] * outer.m[0][j] + m[i][1] * outer.m[1][j] + m[i][2] * outer.m[2][j] + (i == 3 ? outer.m[3][j] : 0.0);
            }
        }
        return r;
    }
    bool mirrors() const {
        const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        return det < 0;
    }
};

Affine affineOf(const QString& text, bool& ok) {
    Affine a;
    ok = true;
    if (text.isEmpty()) {
        return a;
    }
    const QStringList numbers = text.simplified().split(QLatin1Char(' '));
    if (numbers.size() != 12) {
        ok = false;
        return a;
    }
    for (int i = 0; i < 12; ++i) {
        a.m[i / 3][i % 3] = numbers[i].toDouble(&ok);
        if (!ok) {
            return a;
        }
    }
    return a;
}

std::optional<Rgb> colorOf(const QString& text) {
    if (!text.startsWith(QLatin1Char('#')) || (text.size() != 7 && text.size() != 9)) {
        return std::nullopt;
    }
    Rgb rgb{};
    for (int i = 0; i < 3; ++i) {
        bool ok = false;
        rgb[i] = text.mid(1 + 2 * i, 2).toInt(&ok, 16) / 255.0;
        if (!ok) {
            return std::nullopt;
        }
    }
    return rgb;
}

double unitScale(const QString& unit) {
    if (unit == QLatin1String("micron")) {
        return 0.001;
    }
    if (unit == QLatin1String("centimeter")) {
        return 10.0;
    }
    if (unit == QLatin1String("inch")) {
        return 25.4;
    }
    if (unit == QLatin1String("foot")) {
        return 304.8;
    }
    if (unit == QLatin1String("meter")) {
        return 1000.0;
    }
    return 1.0; // millimeter
}

// What `path` in `zip` unpacks to, when that is not unreasonably large and is what was packed.
QByteArray unpacked(const QZipReader& zip, const QString& path, qint64 most, bool* damaged = nullptr) {
    const QList<QZipReader::FileInfo> files = zip.fileInfoList();
    const auto it = std::find_if(files.begin(), files.end(), [&](const QZipReader::FileInfo& f) { return f.filePath == path; });
    if (it == files.end() || it->size > most) {
        return {};
    }
    const QByteArray bytes = zip.fileData(path);
    const bool changed = it->crc != 0 && crc32(bytes.constData(), static_cast<size_t>(bytes.size())) != it->crc; // 0: not given
    if (damaged) {
        *damaged = changed;
    }
    return changed ? QByteArray() : bytes;
}

std::vector<MeshBody> readThreeMf(const std::filesystem::path& file, std::string& error) {
    QZipReader zip(QString::fromStdU16String(file.u16string()));
    if (!zip.isReadable() || zip.status() != QZipReader::NoError) {
        error = "The file could not be read as 3MF (it is not a zip archive).";
        return {};
    }
    QString modelPath = QStringLiteral("3D/3dmodel.model");
    {
        QXmlStreamReader rels(unpacked(zip, QStringLiteral("_rels/.rels"), 1 << 20));
        while (!rels.atEnd()) {
            if (rels.readNext() == QXmlStreamReader::StartElement && rels.name() == QLatin1String("Relationship") &&
                rels.attributes().value("Type").endsWith(QLatin1String("/3dmodel"))) {
                modelPath = rels.attributes().value("Target").toString();
                while (modelPath.startsWith(QLatin1Char('/'))) {
                    modelPath.remove(0, 1);
                }
            }
        }
    }
    bool damaged = false;
    const QByteArray data = unpacked(zip, modelPath, kMaxModelBytes, &damaged);
    if (data.isEmpty()) {
        error = damaged ? "The 3MF file is damaged: its model does not match its check sum." : "The 3MF file has no model, or one too large to read.";
        return {};
    }

    struct Component {
        int object = 0;
        Affine transform;
        QString name{}; // of an item: its own, where the object is there several times
    };
    struct Object {
        QString name;
        int pid = 0;
        int pindex = 0;
        std::vector<gp_Pnt> vertices;
        std::vector<std::array<int, 3>> triangles;
        std::vector<Component> components;
    };
    std::map<int, Object> objects;
    std::map<int, std::vector<std::optional<Rgb>>> materials; // basematerials by id
    std::vector<Component> items;
    double scale = 1.0;
    std::size_t triangleCount = 0;
    Object* object = nullptr;
    int materialGroup = 0;

    QXmlStreamReader xml(data);
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement) {
            continue;
        }
        const QXmlStreamAttributes a = xml.attributes();
        const auto name = xml.name();
        bool ok = true;
        if (name == QLatin1String("model")) {
            scale = unitScale(a.value("unit").toString());
        } else if (name == QLatin1String("basematerials")) {
            materialGroup = a.value("id").toInt();
        } else if (name == QLatin1String("base")) {
            materials[materialGroup].push_back(colorOf(a.value("displaycolor").toString()));
        } else if (name == QLatin1String("object")) {
            object = &objects[a.value("id").toInt()];
            object->name = a.value("name").toString();
            object->pid = a.value("pid").toInt();
            object->pindex = a.value("pindex").toInt();
        } else if (name == QLatin1String("vertex") && object) {
            object->vertices.emplace_back(a.value("x").toDouble(&ok) * scale, a.value("y").toDouble() * scale,
                                          a.value("z").toDouble() * scale);
        } else if (name == QLatin1String("triangle") && object) {
            const int n = static_cast<int>(object->vertices.size());
            const std::array<int, 3> t{a.value("v1").toInt(&ok), a.value("v2").toInt(), a.value("v3").toInt()};
            if (std::any_of(t.begin(), t.end(), [n](int v) { return v < 0 || v >= n; })) {
                error = "The 3MF file is damaged: a triangle has a corner that is not a vertex.";
                return {};
            }
            object->triangles.push_back(t);
            if (++triangleCount > kMaxMeshTriangles) {
                error = tooMany(triangleCount);
                return {};
            }
        } else if (name == QLatin1String("component") && object) {
            object->components.push_back({a.value("objectid").toInt(), affineOf(a.value("transform").toString(), ok)});
        } else if (name == QLatin1String("item")) {
            items.push_back({a.value("objectid").toInt(), affineOf(a.value("transform").toString(), ok),
                             a.value("partnumber").toString()});
        }
        if (!ok) {
            error = "The 3MF file is damaged: a number cannot be read.";
            return {};
        }
    }
    if (xml.hasError()) {
        error = "The 3MF file is damaged: " + xml.errorString().toStdString();
        return {};
    }
    if (items.empty()) {
        for (const auto& [id, o] : objects) {
            items.push_back({id, {}});
        }
    }

    std::vector<MeshBody> out;
    std::size_t placed = 0; // triangles, with each copy of an object counted
    for (const Component& item : items) {
        MeshBody mesh;
        const std::function<bool(int, const Affine&, int)> add = [&](int id, const Affine& transform, int depth) {
            const auto it = objects.find(id);
            if (it == objects.end() || depth > 16) {
                return false;
            }
            const Object& o = it->second;
            placed += o.triangles.size();
            if (placed > kMaxMeshTriangles) {
                return false; // components that place components: they multiply
            }
            const int base = static_cast<int>(mesh.nodes.size());
            for (const gp_Pnt& p : o.vertices) {
                mesh.nodes.push_back(transform(p));
            }
            const bool mirrored = transform.mirrors();
            for (const auto& t : o.triangles) {
                mesh.triangles.push_back(mirrored ? std::array<int, 3>{base + t[0], base + t[2], base + t[1]}
                                                  : std::array<int, 3>{base + t[0], base + t[1], base + t[2]});
            }
            for (const Component& c : o.components) {
                if (!add(c.object, c.transform.then(transform), depth + 1)) {
                    return false;
                }
            }
            return true;
        };
        if (!add(item.object, item.transform, 0)) {
            error = placed > kMaxMeshTriangles ? tooMany(placed)
                                               : "The 3MF file is damaged: it builds an object that is not there.";
            return {};
        }
        if (mesh.triangles.empty()) {
            continue;
        }
        const Object& o = objects[item.object];
        const bool copied = std::ranges::count(items, item.object, &Component::object) > 1;
        mesh.name = (copied && !item.name.isEmpty() ? item.name : o.name).toStdString();
        if (const auto group = materials.find(o.pid); group != materials.end() && o.pindex >= 0 &&
                                                       o.pindex < static_cast<int>(group->second.size())) {
            mesh.color = group->second[static_cast<std::size_t>(o.pindex)];
        }
        out.push_back(std::move(mesh));
    }
    if (out.empty()) {
        error = "The 3MF file has no triangles.";
    }
    return out;
}

} // namespace

std::vector<MeshBody> readMeshes(const std::filesystem::path& file, ImportFormat format, std::string& error) {
    std::vector<MeshBody> meshes;
    switch (format) {
    case ImportFormat::Stl: meshes = readStl(file, error); break;
    case ImportFormat::Obj: meshes = readObj(file, error); break;
    case ImportFormat::ThreeMf: meshes = readThreeMf(file, error); break;
    default: error = "Not a mesh format."; break;
    }
    for (const MeshBody& mesh : meshes) {
        for (const gp_Pnt& p : mesh.nodes) {
            for (int i = 1; i <= 3; ++i) {
                if (!std::isfinite(p.Coord(i)) || std::abs(p.Coord(i)) > kFar) {
                    error = "The mesh is damaged: it has corners that are not numbers, or are too far away.";
                    return {};
                }
            }
        }
    }
    for (MeshBody& mesh : meshes) {
        weld(mesh);
    }
    std::erase_if(meshes, [](const MeshBody& mesh) { return mesh.triangles.empty(); });
    if (meshes.empty() && error.empty()) {
        error = "The mesh has no triangles.";
    }
    return meshes;
}

namespace {

// The faces of the triangles, in shells of those that hang together, coplanar neighbours merged.
TopoDS_Shape facetShells(const MeshBody& mesh) {
    Handle(Poly_Triangulation) tri =
        new Poly_Triangulation(static_cast<int>(mesh.nodes.size()), static_cast<int>(mesh.triangles.size()), false);
    for (std::size_t i = 0; i < mesh.nodes.size(); ++i) {
        tri->SetNode(static_cast<int>(i) + 1, mesh.nodes[i]);
    }
    for (std::size_t i = 0; i < mesh.triangles.size(); ++i) {
        const auto& t = mesh.triangles[i];
        tri->SetTriangle(static_cast<int>(i) + 1, Poly_Triangle(t[0] + 1, t[1] + 1, t[2] + 1));
    }
    BRepBuilderAPI_MakeShapeOnMesh make(tri);
    make.Build();
    if (!make.IsDone()) {
        return {};
    }
    const TopoDS_Shape faces = make.Shape();

    // Shells of the faces that hang together by their edges.
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> all;
    TopExp::MapShapes(faces, TopAbs_FACE, all);
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> edgeFaces;
    TopExp::MapShapesAndAncestors(faces, TopAbs_EDGE, TopAbs_FACE, edgeFaces);
    std::vector<bool> taken(static_cast<std::size_t>(all.Extent()) + 1, false);
    BRep_Builder builder;
    TopoDS_Compound shells;
    builder.MakeCompound(shells);
    std::vector<int> stack;
    for (int start = 1; start <= all.Extent(); ++start) {
        if (taken[start]) {
            continue;
        }
        TopoDS_Shell shell;
        builder.MakeShell(shell);
        taken[start] = true;
        stack.assign(1, start);
        while (!stack.empty()) {
            const int f = stack.back();
            stack.pop_back();
            builder.Add(shell, all(f));
            for (TopExp_Explorer e(all(f), TopAbs_EDGE); e.More(); e.Next()) {
                for (const TopoDS_Shape& next : edgeFaces.FindFromKey(e.Current())) {
                    const int n = all.FindIndex(next);
                    if (n > 0 && !taken[n]) {
                        taken[n] = true;
                        stack.push_back(n);
                    }
                }
            }
        }
        ShapeFix_Shell fix(shell); // triangles that face the wrong way
        fix.Perform();
        builder.Add(shells, fix.Shape());
    }

    ShapeUpgrade_UnifySameDomain unify(shells, true, true, false);
    unify.Build();
    return unify.Shape();
}

// Which of the triangles round one edge (nodes a and b) belong to one skin: each goes on in the one that is
// reached first through the material behind it. Empty if they are not turned consistently.
std::vector<std::pair<int, int>> sameSkin(const MeshBody& mesh, int a, int b, const std::vector<int>& around) {
    const gp_Pnt& from = mesh.nodes[static_cast<size_t>(a)];
    const gp_Vec line(from, mesh.nodes[static_cast<size_t>(b)]);
    if (line.SquareMagnitude() <= 0.0) {
        return {};
    }
    const gp_Dir axis(line);
    struct Leaf {
        int triangle;
        bool along;   // it runs from a to b
        double angle; // about the axis
    };
    std::vector<Leaf> leaves;
    std::optional<gp_Dir> zero;
    for (const int t : around) {
        const auto& corners = mesh.triangles[static_cast<size_t>(t)];
        const int at = static_cast<int>(std::find(corners.begin(), corners.end(), a) - corners.begin());
        const bool along = corners[static_cast<size_t>((at + 1) % 3)] == b;
        const int third = corners[static_cast<size_t>((at + (along ? 2 : 1)) % 3)];
        gp_Vec out(from, mesh.nodes[static_cast<size_t>(third)]);
        out -= gp_Vec(axis) * out.Dot(axis);
        if (out.Magnitude() <= 0.0) {
            return {};
        }
        const gp_Dir d(out);
        zero = zero ? zero : d;
        leaves.push_back({t, along, zero->AngleWithRef(d, axis)});
    }
    std::vector<std::pair<int, int>> pairs;
    for (const Leaf& l : leaves) {
        const Leaf* next = nullptr;
        double least = std::numeric_limits<double>::max();
        for (const Leaf& o : leaves) {
            if (o.along == l.along) {
                continue; // the wrong way round for it
            }
            // Its outward side is a quarter turn about its own direction: the material is the other way.
            double turn = std::remainder((l.along ? l.angle - o.angle : o.angle - l.angle), 2.0 * std::numbers::pi);
            turn += turn <= 1e-6 ? 2.0 * std::numbers::pi : 0.0;
            if (turn < least) {
                least = turn;
                next = &o;
            }
        }
        if (!next) {
            return {};
        }
        pairs.emplace_back(l.triangle, next->triangle);
    }
    return pairs;
}

} // namespace

TopoDS_Shape shapeOfMesh(const MeshBody& mesh) {
    if (mesh.triangles.empty()) {
        return {};
    }
    // The pieces that hang together by their edges: each closed one gets its planes, cylinders, cones
    // and spheres back (MeshSolid.cpp); the rest keep their facets.
    std::vector<int> parent(mesh.triangles.size());
    for (size_t i = 0; i < parent.size(); ++i) {
        parent[i] = static_cast<int>(i);
    }
    const std::function<int(int)> root = [&](int i) {
        while (parent[static_cast<size_t>(i)] != i) {
            parent[static_cast<size_t>(i)] = parent[static_cast<size_t>(parent[static_cast<size_t>(i)])];
            i = parent[static_cast<size_t>(i)];
        }
        return i;
    };
    struct Edge {
        int first = -1, second = -1;
        int count = 0;
    };
    const auto keyOf = [&mesh](size_t t, int k) {
        const int a = mesh.triangles[t][static_cast<size_t>(k)], b = mesh.triangles[t][static_cast<size_t>((k + 1) % 3)];
        return (static_cast<std::uint64_t>(std::min(a, b)) << 32) | static_cast<std::uint32_t>(std::max(a, b));
    };
    std::unordered_map<std::uint64_t, Edge> edges;
    edges.reserve(mesh.triangles.size() * 3 / 2);
    for (size_t t = 0; t < mesh.triangles.size(); ++t) {
        for (int k = 0; k < 3; ++k) {
            Edge& e = edges[keyOf(t, k)];
            (e.count == 0 ? e.first : e.second) = static_cast<int>(t);
            ++e.count;
        }
    }
    std::map<std::uint64_t, std::vector<int>> crowded; // where solids touch: more than two at one edge
    for (const auto& [key, e] : edges) {
        if (e.count == 2) {
            parent[static_cast<size_t>(root(e.first))] = root(e.second);
        } else if (e.count > 2) {
            crowded[key];
        }
    }
    if (!crowded.empty()) {
        for (size_t t = 0; t < mesh.triangles.size(); ++t) {
            for (int k = 0; k < 3; ++k) {
                if (const auto it = crowded.find(keyOf(t, k)); it != crowded.end()) {
                    it->second.push_back(static_cast<int>(t));
                }
            }
        }
    }
    bool split = false;
    for (const auto& [key, around] : crowded) {
        const std::vector<std::pair<int, int>> pairs =
            sameSkin(mesh, static_cast<int>(key >> 32), static_cast<int>(key & 0xffffffffu), around);
        split = split || !pairs.empty();
        for (const auto& [x, y] : pairs) {
            parent[static_cast<size_t>(root(x))] = root(y);
        }
        for (size_t i = 1; pairs.empty() && i < around.size(); ++i) {
            parent[static_cast<size_t>(root(around[i]))] = root(around[0]);
        }
    }
    std::map<int, std::vector<std::array<int, 3>>> pieces;
    for (size_t t = 0; t < mesh.triangles.size(); ++t) {
        pieces[root(static_cast<int>(t))].push_back(mesh.triangles[t]);
    }
    BRep_Builder builder;
    TopoDS_Compound result;
    builder.MakeCompound(result);
    MeshBody rest;
    const auto addFacets = [&] {
        if (rest.triangles.empty()) {
            return;
        }
        std::unordered_map<int, int> local;
        rest.nodes.clear();
        for (auto& t : rest.triangles) {
            for (int& corner : t) {
                const auto [it, added] = local.try_emplace(corner, static_cast<int>(rest.nodes.size()));
                if (added) {
                    rest.nodes.push_back(mesh.nodes[static_cast<size_t>(corner)]);
                }
                corner = it->second;
            }
        }
        const TopoDS_Shape facets = facetShells(rest);
        for (TopExp_Explorer it(facets, TopAbs_SHELL); it.More(); it.Next()) {
            builder.Add(result, it.Current());
        }
        rest.triangles.clear();
    };
    for (auto& [id, triangles] : pieces) {
        const TopoDS_Shape shell = recognisedShell(mesh.nodes, triangles);
        if (!shell.IsNull()) {
            builder.Add(result, shell);
        } else {
            rest.triangles.insert(rest.triangles.end(), triangles.begin(), triangles.end());
            if (split) { // on its own, or it would hang together with the solid beside it again
                addFacets();
            }
        }
    }
    addFacets();
    return result;
}

} // namespace bl::kernel
