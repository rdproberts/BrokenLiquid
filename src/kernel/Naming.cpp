#include "kernel/Naming.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GProp_GProps.hxx>
#include <GeomLib_IsPlanarSurface.hxx>
#include <NCollection_DataMap.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <BRepTools.hxx>
#include <TopExp_Explorer.hxx>
#include <NCollection_List.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <BRep_Tool.hxx>
#include <TopoDS.hxx>
#include <gp_Quaternion.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <tuple>

namespace bl::kernel {

bool isSurface(const TopoDS_Shape& shape) {
    return !shape.IsNull() && !TopExp_Explorer(shape, TopAbs_SOLID).More() &&
           TopExp_Explorer(shape, TopAbs_FACE).More();
}
namespace {

using FaceMap = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;
using ShapeList = NCollection_List<TopoDS_Shape>;
using AncestorMap = NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher>;

// Largest mismatch still accepted as "the same face" when its name is gone.
constexpr double kRepairLimit = 0.02;
// Edges: tighter (half a percent of the model size). A chamfer or fillet next to an edge moves its
// neighbours by about its size, and those must not pass for the edge that went away.
constexpr double kEdgeRepairLimit = 0.005;
// It has not changed at all.
constexpr double kSameScore = 1e-6;

FaceMap facesOf(const TopoDS_Shape& shape) {
    FaceMap map;
    if (!shape.IsNull()) {
        TopExp::MapShapes(shape, TopAbs_FACE, map);
    }
    return map;
}

FaceMap edgesOf(const TopoDS_Shape& shape) {
    FaceMap map;
    if (!shape.IsNull()) {
        TopExp::MapShapes(shape, TopAbs_EDGE, map);
    }
    return map;
}

std::vector<TopoDS_Face> distinctFaces(const ShapeList& list) {
    std::vector<TopoDS_Face> out;
    for (auto it = list.cbegin(); it != list.cend(); ++it) {
        if (it->ShapeType() == TopAbs_FACE &&
            std::none_of(out.begin(), out.end(), [&](const TopoDS_Face& f) { return f.IsSame(*it); })) {
            out.push_back(TopoDS::Face(*it));
        }
    }
    return out;
}

// The two names an edge between `a` and `b` is known by (first name of each face, sorted).
std::pair<std::string, std::string> pairName(const NamedShape& shape, const TopoDS_Face& a, const TopoDS_Face& b) {
    const std::vector<std::string> na = shape.namesOf(a);
    const std::vector<std::string> nb = shape.namesOf(b);
    if (na.empty() || nb.empty()) {
        return {};
    }
    std::string x = na.front(), y = nb.front();
    if (y < x) {
        std::swap(x, y);
    }
    return {x, y};
}

bool hasName(const std::vector<std::string>& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

double sizeOf(const std::vector<const NamedShape*>& shapes) {
    Bnd_Box box;
    for (const NamedShape* s : shapes) {
        if (s && !s->shape.IsNull()) {
            BRepBndLib::Add(s->shape, box);
        }
    }
    if (box.IsVoid()) {
        return 1.0;
    }
    return std::max(1e-3, std::sqrt(box.SquareExtent()));
}

// What borders what in a shape, and the names of its faces. Kept for the last few shapes asked about:
// picking all the faces of a body asks once for each.
struct Topology {
    TopoDS_Shape shape;
    const void* names = nullptr; // the list the names were read from
    std::size_t count = 0;
    AncestorMap edgeFaces, vertexFaces;
    NCollection_DataMap<TopoDS_Shape, std::vector<std::string>, TopTools_ShapeMapHasher> faceNames;
    FaceMap faces, edges; // as they lie in the shape
    std::unordered_map<std::string, std::vector<TopoDS_Face>> byName;

    const std::vector<std::string>& namesOf(const TopoDS_Shape& face) const {
        static const std::vector<std::string> none;
        const auto* found = faceNames.Seek(face);
        return found ? *found : none;
    }
    // As NamedShape::find().
    const std::vector<TopoDS_Face>& find(const std::string& name) const {
        static const std::vector<TopoDS_Face> none;
        const auto found = byName.find(name);
        return found == byName.end() ? none : found->second;
    }
};

std::shared_ptr<const Topology> topologyOf(const NamedShape& shape) {
    thread_local std::array<std::shared_ptr<const Topology>, 3> kept;
    for (std::size_t i = 0; i < kept.size(); ++i) {
        const auto& t = kept[i];
        if (t && t->shape.IsSame(shape.shape) && t->names == shape.faces.data() && t->count == shape.faces.size()) {
            const auto found = t;
            std::rotate(kept.begin(), kept.begin() + static_cast<std::ptrdiff_t>(i), kept.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            return found;
        }
    }
    auto made = std::make_shared<Topology>();
    made->shape = shape.shape;
    made->names = shape.faces.data();
    made->count = shape.faces.size();
    TopExp::MapShapesAndAncestors(shape.shape, TopAbs_EDGE, TopAbs_FACE, made->edgeFaces);
    TopExp::MapShapesAndAncestors(shape.shape, TopAbs_VERTEX, TopAbs_FACE, made->vertexFaces);
    TopExp::MapShapes(shape.shape, TopAbs_FACE, made->faces);
    TopExp::MapShapes(shape.shape, TopAbs_EDGE, made->edges);
    for (const auto& [face, name] : shape.faces) {
        std::vector<std::string>* names = made->faceNames.ChangeSeek(face);
        if (!names) {
            names = made->faceNames.Bound(face, {});
        }
        if (!hasName(*names, name)) {
            names->push_back(name);
            made->byName[name].push_back(face);
        }
    }
    std::rotate(kept.begin(), kept.end() - 1, kept.end());
    kept.front() = made;
    return made;
}

std::uint32_t hashOf(std::string_view name) {
    std::uint32_t h = 2166136261u; // FNV-1a: the same everywhere, as it is saved
    for (const char c : name) {
        h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    }
    return h;
}

// The hash of a face's name and of the names inside it: a fillet between two faces, "Blend(A^B)", stands
// where A and B met, so what bordered A still does.
void addHashes(std::string_view name, std::vector<std::uint32_t>& out) {
    out.push_back(hashOf(name));
    const std::size_t open = name.find('(');
    if (open == std::string_view::npos || name.back() != ')') {
        return;
    }
    const std::string_view inside = name.substr(open + 1, name.size() - open - 2);
    int depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= inside.size(); ++i) {
        if (i == inside.size() || (inside[i] == '^' && depth == 0)) {
            if (const std::string_view part = inside.substr(start, i - start); part.find('/') != std::string_view::npos) {
                addHashes(part, out);
            }
            start = i + 1;
        } else {
            depth += inside[i] == '(' ? 1 : inside[i] == ')' ? -1 : 0;
        }
    }
}

std::vector<TopoDS_Face> bordering(const Topology& t, const TopoDS_Face& face) {
    std::vector<TopoDS_Face> out;
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        if (const ShapeList* faces = t.edgeFaces.Seek(it.Current())) {
            for (const TopoDS_Face& f : distinctFaces(*faces)) {
                if (!f.IsSame(face) && std::none_of(out.begin(), out.end(), [&](const TopoDS_Face& o) { return o.IsSame(f); })) {
                    out.push_back(f);
                }
            }
        }
    }
    return out;
}

// The faces at the ends of an edge, without the two it joins.
std::vector<TopoDS_Face> atEnds(const Topology& t, const TopoDS_Edge& edge) {
    std::vector<TopoDS_Face> own, out;
    if (const ShapeList* faces = t.edgeFaces.Seek(edge)) {
        own = distinctFaces(*faces);
    }
    const auto isIn = [](const std::vector<TopoDS_Face>& list, const TopoDS_Face& f) {
        return std::any_of(list.begin(), list.end(), [&](const TopoDS_Face& o) { return o.IsSame(f); });
    };
    for (TopExp_Explorer it(edge, TopAbs_VERTEX); it.More(); it.Next()) {
        if (const ShapeList* faces = t.vertexFaces.Seek(it.Current())) {
            for (const TopoDS_Face& f : distinctFaces(*faces)) {
                if (!isIn(own, f) && !isIn(out, f)) {
                    out.push_back(f);
                }
            }
        }
    }
    return out;
}

// What a reference keeps of the faces round it: a hash for each, by its first name.
std::vector<std::uint32_t> nearOf(const Topology& t, const std::vector<TopoDS_Face>& faces) {
    std::vector<std::uint32_t> out;
    for (const TopoDS_Face& f : faces) {
        if (const auto& names = t.namesOf(f); !names.empty()) {
            out.push_back(hashOf(names.front()));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    if (out.size() > kMostNear) {
        out.resize(kMostNear);
    }
    return out;
}

// How much of `beside` is round there still, 0 to 1.
double sharedNear(const Topology& t, const std::vector<TopoDS_Face>& faces, const std::vector<std::uint32_t>& beside) {
    if (beside.empty()) {
        return 0.0;
    }
    std::vector<std::uint32_t> now;
    for (const TopoDS_Face& f : faces) {
        for (const std::string& name : t.namesOf(f)) {
            addHashes(name, now);
        }
    }
    const auto there = std::count_if(beside.begin(), beside.end(), [&](std::uint32_t h) { return std::find(now.begin(), now.end(), h) != now.end(); });
    return static_cast<double>(there) / static_cast<double>(beside.size());
}

// Whether what is round the best of several shows that it is the picked one. When there are more than there
// were, it could be a part of what was picked, unless everything that was round that is round it.
bool standsOut(double best, double next, bool divided) {
    return best > next && best >= (divided ? 1.0 : 0.5);
}

gp_Pnt middleOf(const TopoDS_Face& face) {
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return props.CentreOfMass();
}

thread_local RefLog* t_log = nullptr;

} // namespace

std::uint32_t nameHash(const std::string& name) { return hashOf(name); }

std::vector<std::string> namesRound(const NamedShape& shape, const TopoDS_Face& face) {
    const auto t = topologyOf(shape);
    std::vector<std::string> out;
    for (const TopoDS_Face& f : bordering(*t, face)) {
        const auto& names = t->namesOf(f);
        out.insert(out.end(), names.begin(), names.end());
    }
    return out;
}

RefLog::RefLog() : m_outer(t_log) { t_log = this; }
RefLog::~RefLog() { t_log = m_outer; }

RefStatus RefLog::worst() const {
    RefStatus worst = RefStatus::Exact;
    for (const auto& [key, status] : m_found) {
        if (status != RefStatus::Missing && status > worst) {
            worst = status;
        }
    }
    return worst;
}

void RefLog::note(const std::string& key, RefStatus status) {
    if (t_log) {
        const auto [it, fresh] = t_log->m_found.emplace(key, status);
        it->second = std::min(it->second, status);
    }
}

std::vector<TopoDS_Face> NamedShape::find(const std::string& name) const {
    std::vector<TopoDS_Face> out;
    for (const auto& [face, n] : faces) {
        if (n == name && std::none_of(out.begin(), out.end(), [&](const TopoDS_Face& f) { return f.IsSame(face); })) {
            out.push_back(face);
        }
    }
    return out;
}

std::vector<std::string> NamedShape::namesOf(const TopoDS_Shape& face) const {
    std::vector<std::string> out;
    for (const auto& [f, n] : faces) {
        if (f.IsSame(face) && std::find(out.begin(), out.end(), n) == out.end()) {
            out.push_back(n);
        }
    }
    return out;
}

NamedShape namedImport(const TopoDS_Shape& shape, const std::string& prefix) {
    NamedShape named;
    named.shape = shape;
    const FaceMap map = facesOf(shape);
    for (int i = 1; i <= map.Extent(); ++i) {
        named.add(TopoDS::Face(map(i)), prefix + "/Face" + std::to_string(i));
    }
    return named;
}

void orientAsInShape(NamedShape& named) {
    const FaceMap inShape = facesOf(named.shape);
    for (auto& [face, name] : named.faces) {
        if (const int i = inShape.FindIndex(face); i > 0) {
            face = TopoDS::Face(inShape(i));
        }
    }
}

void carryNames(BRepBuilderAPI_MakeShape& op, const NamedShape& input, NamedShape& result) {
    const FaceMap inResult = facesOf(result.shape);
    for (const auto& [face, name] : input.faces) {
        if (op.IsDeleted(face)) {
            continue;
        }
        const auto& modified = op.Modified(face);
        if (modified.IsEmpty()) {
            if (const int i = inResult.FindIndex(face); i > 0) {
                result.add(TopoDS::Face(inResult(i)), name);
            }
            continue;
        }
        for (auto it = modified.cbegin(); it != modified.cend(); ++it) {
            if (it->ShapeType() == TopAbs_FACE) {
                if (const int i = inResult.FindIndex(*it); i > 0) {
                    result.add(TopoDS::Face(inResult(i)), name);
                }
            }
        }
    }
}

void nameGenerated(BRepBuilderAPI_MakeShape& op, const NamedShape& input, NamedShape& result,
                   const std::string& feature, const std::string& role) {
    const FaceMap inResult = facesOf(result.shape);
    auto nameAll = [&](const ShapeList& generated, const std::string& name) {
        for (auto it = generated.cbegin(); it != generated.cend(); ++it) {
            if (it->ShapeType() == TopAbs_FACE) {
                if (const int i = inResult.FindIndex(*it); i > 0) {
                    result.add(TopoDS::Face(inResult(i)), name);
                }
            }
        }
    };
    const FaceMap edges = edgesOf(input.shape);
    for (int i = 1; i <= edges.Extent(); ++i) {
        const TopoDS_Edge edge = TopoDS::Edge(edges(i));
        const ShapeList& generated = op.Generated(edge);
        if (!generated.IsEmpty()) {
            nameAll(generated, feature + "/" + role + "(" + edgeName(input, edge) + ")");
        }
    }
    AncestorMap vertexFaces;
    TopExp::MapShapesAndAncestors(input.shape, TopAbs_VERTEX, TopAbs_FACE, vertexFaces);
    for (int i = 1; i <= vertexFaces.Extent(); ++i) {
        const ShapeList& generated = op.Generated(vertexFaces.FindKey(i));
        if (generated.IsEmpty()) {
            continue;
        }
        std::vector<std::string> names;
        for (const TopoDS_Face& f : distinctFaces(vertexFaces(i))) {
            const std::vector<std::string> n = input.namesOf(f);
            names.push_back(n.empty() ? std::string("?") : n.front());
        }
        std::sort(names.begin(), names.end());
        std::string joined;
        for (const std::string& n : names) {
            joined += (joined.empty() ? "" : "^") + n;
        }
        nameAll(generated, feature + "/Corner(" + joined + ")");
    }
}

std::vector<TopoDS_Face> adjacentFaces(const TopoDS_Shape& shape, const TopoDS_Edge& edge) {
    AncestorMap map;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, map);
    const int i = map.FindIndex(edge);
    return i > 0 ? distinctFaces(map(i)) : std::vector<TopoDS_Face>{};
}

// A free edge has no second face. Use the side of the face's parameter
// domain where possible. Several rims with the same role still need a
// signature and the usual ambiguity warning.
static std::string rimRole(const TopoDS_Face& face, const TopoDS_Edge& edge) {
    double u0, u1, v0, v1, a, b, c, d;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    BRepTools::UVBounds(face, edge, a, b, c, d);
    if (std::abs(a - b) < 1e-7) {
        if (std::abs(a - u0) < 1e-7) return "RimUMin";
        if (std::abs(b - u1) < 1e-7) return "RimUMax";
    }
    if (std::abs(c - d) < 1e-7) {
        if (std::abs(c - v0) < 1e-7) return "RimVMin";
        if (std::abs(d - v1) < 1e-7) return "RimVMax";
    }
    return "Rim";
}

std::string edgeName(const NamedShape& shape, const TopoDS_Edge& edge) {
    const std::vector<TopoDS_Face> faces = adjacentFaces(shape.shape, edge);
    if (faces.size() == 1 && isSurface(shape.shape)) {
        return edgeReferenceTo(shape, edge).name();
    }
    if (faces.size() != 2) {
        return {};
    }
    const auto [a, b] = pairName(shape, faces[0], faces[1]);
    return a.empty() ? std::string() : a + "^" + b;
}

// --- Signatures and references -----------------------------------------------------------------------

bool FaceSignature::operator==(const FaceSignature& o) const {
    return surface == o.surface && planar == o.planar && centroid.IsEqual(o.centroid, 0.0) &&
           normal.IsEqual(o.normal, 0.0) && area == o.area;
}

FaceSignature signatureOf(const TopoDS_Face& face) {
    FaceSignature s;
    if (face.IsNull()) {
        return s;
    }
    BRepAdaptor_Surface surface(face);
    s.surface = static_cast<int>(surface.GetType());
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    s.area = props.Mass();
    s.centroid = props.CentreOfMass();
    if (const auto plane = planeOfFace(face)) {
        s.planar = true;
        s.normal = plane->Axis().Direction();
    }
    return s;
}

double mismatch(const FaceSignature& a, const FaceSignature& b, double size) {
    if (a.surface != b.surface || a.planar != b.planar) {
        return std::numeric_limits<double>::infinity();
    }
    double m = a.centroid.Distance(b.centroid) / std::max(size, 1e-9);
    m += std::abs(a.area - b.area) / std::max({a.area, b.area, 1e-12});
    if (a.planar) {
        m += 1.0 - a.normal.Dot(b.normal); // 0 when parallel, 2 when opposite
    }
    return m;
}

const char* refStatusName(RefStatus status) {
    switch (status) {
    case RefStatus::Exact: return "found";
    case RefStatus::Ambiguous: return "ambiguous";
    case RefStatus::Repaired: return "repaired";
    case RefStatus::Missing: return "missing";
    }
    return "";
}

FaceRef referenceTo(const NamedShape& shape, const TopoDS_Face& face) {
    FaceRef ref;
    const auto t = topologyOf(shape);
    if (const std::vector<std::string>& names = t->namesOf(face); !names.empty()) {
        ref.name = names.front();
        ref.also.assign(names.begin() + 1, names.end());
        ref.beside = nearOf(*t, bordering(*t, face));
        ref.twins = static_cast<int>(t->find(ref.name).size());
    }
    // The signature of the face as it sits in the shape (orientation decides the plane normal).
    const int i = t->faces.FindIndex(face);
    ref.signature = signatureOf(i > 0 ? TopoDS::Face(t->faces(i)) : face);
    ref.outward = true;
    return ref;
}

// Whether an old reference took the normal of a flat face the other way (FaceRef::outward).
static bool tookItTurned(const FaceRef& ref, const TopoDS_Face& face, const FaceSignature& now) {
    if (ref.outward || !ref.signature.planar || !now.planar || ref.signature.normal.Dot(now.normal) >= 0.0) {
        return false;
    }
    const BRepAdaptor_Surface surface(face, false);
    return surface.GetType() == GeomAbs_Plane && !surface.Plane().Position().Direct();
}

double mismatch(const FaceRef& ref, const TopoDS_Face& face, double size) {
    FaceSignature now = signatureOf(face);
    if (tookItTurned(ref, face, now)) {
        now.normal.Reverse();
    }
    return mismatch(ref.signature, now, size);
}

static Resolved findFace(const std::vector<const NamedShape*>& shapes, const FaceRef& ref) {
    Resolved r;
    struct Candidate {
        TopoDS_Face face;
        const NamedShape* shape;
        double names, beside, score;
    };
    std::vector<Candidate> named;
    if (!ref.name.empty()) {
        for (const NamedShape* s : shapes) {
            const auto take = [&](const std::string& name) {
                for (const TopoDS_Face& f : s->find(name)) {
                    if (std::none_of(named.begin(), named.end(), [&](const Candidate& c) { return c.face.IsSame(f); })) {
                        named.push_back({f, s, 1.0, 0.0, 0.0});
                    }
                }
            };
            take(ref.name);
            for (const std::string& name : ref.also) {
                take(name);
            }
        }
    }
    if (named.size() == 1 && ref.twins < 2) {
        r.face = named.front().face;
        r.status = RefStatus::Exact;
        return r;
    }
    const double size = sizeOf(shapes);
    if (!named.empty()) {
        // The names of a merged face are on several faces now: they have parted.
        std::vector<std::string> wanted{ref.name}, there;
        wanted.insert(wanted.end(), ref.also.begin(), ref.also.end());
        std::vector<std::vector<std::string>> has;
        for (const Candidate& c : named) {
            has.push_back(c.shape->namesOf(c.face));
            for (const std::string& n : wanted) {
                if (hasName(has.back(), n) && !hasName(there, n)) {
                    there.push_back(n);
                }
            }
        }
        for (size_t i = 0; i < named.size(); ++i) {
            Candidate& c = named[i];
            const auto n = std::count_if(there.begin(), there.end(), [&](const std::string& w) { return hasName(has[i], w); });
            c.names = static_cast<double>(n) / static_cast<double>(there.size());
            const auto t = ref.beside.empty() ? nullptr : topologyOf(*c.shape);
            c.beside = t ? sharedNear(*t, bordering(*t, c.face), ref.beside) : 0.0;
            c.score = mismatch(ref, c.face, size);
        }
        const bool parted = std::none_of(named.begin(), named.end(), [](const Candidate& c) { return c.names >= 1.0; });
        if (parted) {
            std::stable_sort(named.begin(), named.end(), [](const Candidate& a, const Candidate& b) { return a.score < b.score; });
        } else {
            std::erase_if(named, [](const Candidate& c) { return c.names < 1.0; });
            std::stable_sort(named.begin(), named.end(), [](const Candidate& a, const Candidate& b) {
                return a.beside != b.beside ? a.beside > b.beside : a.score < b.score;
            });
        }
        const Candidate& best = named.front();
        const bool lost = !parted && ref.twins > 1 && !ref.beside.empty() && best.beside == 0.0 && best.score >= kRepairLimit;
        if (!lost) {
            const bool alone = named.size() == 1 ||
                               standsOut(best.beside, named[1].beside, static_cast<int>(named.size()) > ref.twins);
            r.face = best.face;
            r.status = !parted && (alone || best.score < kSameScore) ? RefStatus::Exact : RefStatus::Ambiguous;
            return r;
        }
        // Another face with its name is still there, but not where it stood: it is not taken for it.
    }
    if (ref.signature.surface < 0) {
        return r; // nothing is known of its looks
    }
    // A different board part can sit exactly where a deleted one was (ADR 0020).
    if (!boardRole(ref.name).empty()) return r;
    // The name is gone: accept only a face that looks the same.
    TopoDS_Face face;
    double score = std::numeric_limits<double>::infinity();
    for (const NamedShape* s : shapes) {
        const FaceMap map = facesOf(s->shape);
        for (int i = 1; i <= map.Extent(); ++i) {
            const TopoDS_Face& f = TopoDS::Face(map(i));
            if (const double m = mismatch(ref, f, size); m < score) {
                score = m;
                face = f;
            }
        }
    }
    if (!face.IsNull() && score < kRepairLimit) {
        r.face = face;
        r.status = RefStatus::Repaired;
    }
    return r;
}

// Which reference an answer is for (RefLog).
static std::string keyOf(const std::string& name, const gp_Pnt& at) {
    return name + "@" + std::to_string(at.X()) + "," + std::to_string(at.Y()) + "," + std::to_string(at.Z());
}

Resolved resolve(const std::vector<const NamedShape*>& shapes, const FaceRef& ref) {
    Resolved r = findFace(shapes, ref);
    if (!ref.outward && ref.signature.planar && !r.face.IsNull()) {
        r.turned = tookItTurned(ref, r.face, signatureOf(r.face));
    }
    RefLog::note(keyOf(ref.name, ref.signature.centroid), r.status);
    return r;
}

bool EdgeSignature::operator==(const EdgeSignature& o) const {
    return curve == o.curve && straight == o.straight && middle.IsEqual(o.middle, 0.0) &&
           direction.IsEqual(o.direction, 0.0) && length == o.length;
}

EdgeSignature edgeSignatureOf(const TopoDS_Edge& edge) {
    EdgeSignature s;
    if (edge.IsNull()) {
        return s;
    }
    BRepAdaptor_Curve curve(edge);
    s.curve = static_cast<int>(curve.GetType());
    const double t0 = curve.FirstParameter(), t1 = curve.LastParameter();
    s.middle = curve.Value(0.5 * (t0 + t1));
    s.length = GCPnts_AbscissaPoint::Length(curve);
    if (curve.GetType() == GeomAbs_Line) {
        s.straight = true;
        s.direction = curve.Line().Direction();
    }
    return s;
}

double mismatch(const EdgeSignature& a, const EdgeSignature& b, double size) {
    if (a.curve != b.curve || a.straight != b.straight) {
        return std::numeric_limits<double>::infinity();
    }
    double m = a.middle.Distance(b.middle) / std::max(size, 1e-9);
    m += std::abs(a.length - b.length) / std::max({a.length, b.length, 1e-12});
    if (a.straight) {
        m += 1.0 - std::abs(a.direction.Dot(b.direction));
    }
    return m;
}

EdgeRef edgeReferenceTo(const NamedShape& shape, const TopoDS_Edge& edge) {
    EdgeRef ref;
    const auto t = topologyOf(shape);
    const int i = t->edges.FindIndex(edge);
    const TopoDS_Edge own = i > 0 ? TopoDS::Edge(t->edges(i)) : edge;
    const ShapeList* list = t->edgeFaces.Seek(own);
    const std::vector<TopoDS_Face> faces = list ? distinctFaces(*list) : std::vector<TopoDS_Face>{};
    if (faces.size() == 2) {
        std::vector<std::string> a = t->namesOf(faces[0]), b = t->namesOf(faces[1]);
        if (!a.empty() && !b.empty()) {
            const bool turned = b.front() < a.front();
            if (turned) {
                std::swap(a, b);
            }
            ref.face1 = a.front();
            ref.face2 = b.front();
            ref.also1.assign(a.begin() + 1, a.end());
            ref.also2.assign(b.begin() + 1, b.end());
            ref.beside = nearOf(*t, atEnds(*t, own));
            ref.offset = edgeSignatureOf(own).middle.XYZ() - middleOf(faces[turned ? 1 : 0]).XYZ();
            // How many edges have the name now: those of the first face that also border the second.
            for (const TopoDS_Face& f : t->find(ref.face1)) {
                FaceMap edges;
                TopExp::MapShapes(f, TopAbs_EDGE, edges);
                for (int e = 1; e <= edges.Extent(); ++e) {
                    const ShapeList* beside = t->edgeFaces.Seek(edges(e));
                    for (const TopoDS_Face& o : beside ? distinctFaces(*beside) : std::vector<TopoDS_Face>{}) {
                        ref.twins += !o.IsSame(f) && hasName(t->namesOf(o), ref.face2) ? 1 : 0;
                    }
                }
            }
        }
    } else if (faces.size() == 1 && isSurface(shape.shape) && !BRep_Tool::IsClosed(own, faces.front())) {
        const auto names = shape.namesOf(faces.front());
        if (!names.empty()) {
            ref.face1 = names.front();
            ref.face2 = rimRole(faces.front(), own);
        }
    }
    ref.signature = edgeSignatureOf(own);
    return ref;
}

static ResolvedEdge findEdge(const std::vector<const NamedShape*>& shapes, const EdgeRef& ref) {
    ResolvedEdge r;
    const double size = sizeOf(shapes);
    struct Candidate {
        TopoDS_Edge edge;
        int shape;
        TopoDS_Face first; // the face it was named by first
        double names, beside, away, score;
    };
    std::vector<Candidate> named, all;
    const auto namesOn = [](const std::vector<std::string>& on, const std::string& name, const std::vector<std::string>& also) {
        const auto n = std::count_if(also.begin(), also.end(), [&](const std::string& x) { return hasName(on, x); });
        return n + (hasName(on, name) ? 1 : 0);
    };
    for (size_t s = 0; s < shapes.size(); ++s) {
        const NamedShape* shape = shapes[s];
        if (!shape || shape->isNull()) {
            continue;
        }
        const auto t = topologyOf(*shape);
        const AncestorMap& map = t->edgeFaces;
        for (int i = 1; i <= map.Extent(); ++i) {
            const TopoDS_Edge edge = TopoDS::Edge(map.FindKey(i));
            if (BRep_Tool::Degenerated(edge)) {
                continue;
            }
            const int at = static_cast<int>(s);
            all.push_back({edge, at, {}, 0, 0, 0, 0});
            if (ref.face1.empty()) {
                continue;
            }
            const std::vector<TopoDS_Face> faces = distinctFaces(map(i));
            if (faces.size() == 1 && ref.face2.starts_with("Rim") && isSurface(shape->shape) &&
                hasName(t->namesOf(faces.front()), ref.face1) && !BRep_Tool::IsClosed(edge, faces.front()) &&
                rimRole(faces.front(), edge) == ref.face2) {
                named.push_back({edge, at, faces.front(), 1.0, 0, 0, 0});
            }
            if (faces.size() != 2) {
                continue;
            }
            for (const int first : {0, 1}) {
                const auto n1 = namesOn(t->namesOf(faces[static_cast<size_t>(first)]), ref.face1, ref.also1);
                const auto n2 = namesOn(t->namesOf(faces[static_cast<size_t>(1 - first)]), ref.face2, ref.also2);
                if (n1 > 0 && n2 > 0) {
                    named.push_back({edge, at, faces[static_cast<size_t>(first)], static_cast<double>(n1 + n2), 0, 0, 0});
                    break;
                }
            }
        }
    }
    const auto take = [&r](const Candidate& c, RefStatus status) {
        r.edge = c.edge;
        r.shape = c.shape;
        r.status = status;
    };
    if (named.size() == 1 && ref.twins < 2) {
        take(named.front(), RefStatus::Exact);
        return r;
    }
    if (!named.empty()) {
        for (Candidate& c : named) {
            const auto t = topologyOf(*shapes[static_cast<size_t>(c.shape)]);
            const EdgeSignature now = edgeSignatureOf(c.edge);
            c.beside = sharedNear(*t, atEnds(*t, c.edge), ref.beside);
            c.away = (now.middle.XYZ() - middleOf(c.first).XYZ() - ref.offset).Modulus() / std::max(size, 1e-9);
            c.score = mismatch(ref.signature, now, size);
        }
        // Merged faces have parted when their names are on different edges now.
        const double most = std::max_element(named.begin(), named.end(), [](const Candidate& a, const Candidate& b) { return a.names < b.names; })->names;
        const bool merged = !ref.also1.empty() || !ref.also2.empty();
        const bool parted = merged && named.size() > 1 && most < static_cast<double>(2 + ref.also1.size() + ref.also2.size());
        if (parted) {
            std::stable_sort(named.begin(), named.end(), [](const Candidate& a, const Candidate& b) { return a.score < b.score; });
            take(named.front(), RefStatus::Ambiguous);
            return r;
        }
        std::erase_if(named, [most](const Candidate& c) { return c.names < most; });
        const bool known = ref.twins > 0; // made by a version that kept what is round it
        std::stable_sort(named.begin(), named.end(), [known](const Candidate& a, const Candidate& b) {
            return a.beside != b.beside ? a.beside > b.beside : known && a.away != b.away ? a.away < b.away : a.score < b.score;
        });
        const Candidate& best = named.front();
        const bool lost = ref.twins > 1 && !ref.beside.empty() && best.beside == 0.0 && best.score >= kRepairLimit;
        if (!lost) {
            bool alone = named.size() == 1 || best.score < kSameScore;
            if (!alone && known) {
                const Candidate& next = named[1];
                const bool divided = static_cast<int>(named.size()) > ref.twins;
                alone = best.beside > next.beside ? standsOut(best.beside, next.beside, divided) : !divided && best.away < 0.25 * next.away;
            }
            take(best, alone ? RefStatus::Exact : RefStatus::Ambiguous);
            return r;
        }
    }
    if (!boardRole(ref.face1).empty() || !boardRole(ref.face2).empty()) return r;
    const Candidate* closest = nullptr;
    for (Candidate& c : all) {
        c.score = mismatch(ref.signature, edgeSignatureOf(c.edge), size);
        if (!closest || c.score < closest->score) {
            closest = &c;
        }
    }
    if (closest && closest->score < kEdgeRepairLimit) {
        take(*closest, RefStatus::Repaired);
    }
    return r;
}

ResolvedEdge resolveEdge(const std::vector<const NamedShape*>& shapes, const EdgeRef& ref) {
    const ResolvedEdge r = findEdge(shapes, ref);
    RefLog::note(keyOf(ref.name(), ref.signature.middle), r.status);
    return r;
}

// --- Planes -------------------------------------------------------------------------------------------

std::optional<gp_Pln> planeOfFace(const TopoDS_Shape& shape) {
    if (shape.IsNull() || shape.ShapeType() != TopAbs_FACE) {
        return std::nullopt;
    }
    const TopoDS_Face face = TopoDS::Face(shape);
    BRepAdaptor_Surface surface(face);
    gp_Pln plane;
    if (surface.GetType() == GeomAbs_Plane) {
        plane = surface.Plane();
    } else if (surface.GetType() == GeomAbs_BSplineSurface &&
               GeomLib_IsPlanarSurface(BRep_Tool::Surface(face)).IsPlanar()) {
        // A non-uniform scale turns even a plane into a spline. Its parameter
        // directions give the normal with the same sense as the original face.
        gp_Pnt point;
        gp_Vec du, dv;
        surface.D1((surface.FirstUParameter() + surface.LastUParameter()) / 2,
                   (surface.FirstVParameter() + surface.LastVParameter()) / 2, point, du, dv);
        if (du.Crossed(dv).SquareMagnitude() < 1e-24) {
            return std::nullopt;
        }
        plane = gp_Pln(point, gp_Dir(du.Crossed(dv)));
    } else {
        return std::nullopt;
    }
    gp_Ax3 pos = plane.Position();
    if (!pos.Direct()) {
        pos.ZReverse(); // a mirrored plane: its normal is where its two directions put it, not its axis
    }
    if (face.Orientation() == TopAbs_REVERSED) {
        pos.ZReverse();
    }
    plane.SetPosition(pos);
    return plane;
}

std::optional<gp_Pln> planeOfFace(const Resolved& found) {
    std::optional<gp_Pln> plane = planeOfFace(TopoDS_Shape(found.face));
    if (plane && found.turned) {
        gp_Ax3 pos = plane->Position();
        pos.ZReverse();
        plane->SetPosition(pos);
    }
    return plane;
}

static gp_Ax3 axesWithUp(const gp_Pln& face, gp_Vec up) {
    const gp_Dir n = face.Axis().Direction();
    const gp_Vec toOrigin(face.Location(), gp_Pnt(0, 0, 0));
    const gp_Pnt origin = gp_Pnt(0, 0, 0).Translated(-gp_Vec(n) * toOrigin.Dot(gp_Vec(n)));
    up -= gp_Vec(n) * up.Dot(gp_Vec(n));
    const gp_Dir x = gp_Dir(up.Crossed(gp_Vec(n)));
    return gp_Ax3(origin, n, x);
}

gp_Ax3 sketchAxesOnFace(const gp_Pln& face) {
    const double y = face.Axis().Direction().Y();
    return axesWithUp(face, std::abs(y) < 0.9 ? gp_Vec(0, 1, 0) : gp_Vec(0, 0, y > 0 ? -1 : 1));
}

gp_Ax3 followFace(const gp_Ax3& old, const gp_Pln& face) {
    const gp_Dir n = face.Axis().Direction();
    if (!n.IsEqual(old.Direction(), 1e-9)) {
        if (n.IsOpposite(old.Direction(), 1e-6)) {
            return sketchAxesOnFace(face); // turned over: there is no nearest way round
        }
        // The sketch turned with the face, and the fresh axes nearest to that: "up" stays the way it was.
        gp_Trsf turn;
        turn.SetRotation(gp_Quaternion(gp_Vec(old.Direction()), gp_Vec(n)));
        const gp_Dir x = old.XDirection().Transformed(turn);
        gp_Ax3 best = sketchAxesOnFace(face);
        for (const gp_Vec& up : {gp_Vec(0, 1, 0), gp_Vec(0, 0, 1), gp_Vec(0, 0, -1)}) {
            if (std::abs(gp_Vec(n).Dot(up)) < 0.999) {
                if (const gp_Ax3 other = axesWithUp(face, up); other.XDirection().Dot(x) > best.XDirection().Dot(x) + 1e-9) {
                    best = other;
                }
            }
        }
        return best.XDirection().Dot(x) > 0.9 ? best : gp_Ax3(best.Location(), n, x);
    }
    const gp_Vec shift = gp_Vec(n) * gp_Vec(old.Location(), face.Location()).Dot(gp_Vec(n));
    gp_Ax3 moved = old;
    moved.SetLocation(old.Location().Translated(shift));
    return moved;
}

} // namespace bl::kernel
