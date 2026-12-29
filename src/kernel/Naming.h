#pragma once

// Persistent naming (ADR 0003, PLAN.md 6.5). Every face a feature produces gets a name from how it
// was made ("<feature>/Side(<sketch>:<curve>)", "<feature>/EndCap"), and the names travel through
// later operations with OCCT's modelling history (Modified / IsDeleted). References to faces store
// a name plus a small geometric signature; resolving one after a rebuild either finds the face, or
// says that it had to guess (ambiguous / repaired), or that the face is gone. Never a silent guess.

#include <BRepBuilderAPI_MakeShape.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax3.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bl::kernel {

// A shape with names for its faces. A face can carry several names (two coplanar faces merged by a
// boolean) and a name can sit on several faces (a face split in two).
struct NamedShape {
    TopoDS_Shape shape;
    std::vector<std::pair<TopoDS_Face, std::string>> faces;

    bool isNull() const { return shape.IsNull(); }
    std::vector<TopoDS_Face> find(const std::string& name) const;
    std::vector<std::string> namesOf(const TopoDS_Shape& face) const;
    void add(const TopoDS_Face& face, const std::string& name) { faces.emplace_back(face, name); }
};

// What a Board feature calls a face ("top", "H3", "J1"), empty for any other face. Such a name is an
// identity of its own: another part standing in the same place is not taken for it (ADR 0020).
inline std::string boardRole(const std::string& name) {
    constexpr std::string_view marker = "/Board/";
    const auto at = name.find('/'); // the feature's key comes first
    return at == std::string::npos || name.compare(at, marker.size(), marker) != 0 ? std::string{}
                                                                                   : name.substr(at + marker.size());
}

// A sheet has faces and no solid, including a shell read from a file (ADR 0012).
bool isSurface(const TopoDS_Shape& shape);

// Names faces of a shape that has no history (an imported body): "<prefix>/Face<i>" in the
// shape's own face order, which never changes because the imported shape never changes.
NamedShape namedImport(const TopoDS_Shape& shape, const std::string& prefix);

// Replaces each named face by the same face as it sits in the shape (the orientation it has there),
// for operations whose history hands out faces on their own: a face's outward normal then reads
// right everywhere (planeOfFace, signatures).
void orientAsInShape(NamedShape& named);

// Carries the names of `input`'s faces into `result` through an operation's history: deleted faces
// lose their names, modified faces pass them to what they became. Faces of `result` only.
void carryNames(BRepBuilderAPI_MakeShape& op, const NamedShape& input, NamedShape& result);

// Names the faces an operation generated from `input`'s edges and vertices (fillets, chamfers):
// "<feature>/<role>(<edge name>)" for faces from an edge, "<feature>/Corner(<face names>)" for
// faces from a vertex where several of them meet.
void nameGenerated(BRepBuilderAPI_MakeShape& op, const NamedShape& input, NamedShape& result,
                   const std::string& feature, const std::string& role);

// --- Edges ----------------------------------------------------------------------------------------
// An edge is named by the two faces it joins: "<face name>^<face name>", the names sorted, each
// face by its first name. A sheet's free rim uses the adjacent face and its parameter boundary.
// Seam edges (a face meeting itself) and edges of unnamed faces have no name.

// The distinct faces of `shape` that contain `edge` (two for an ordinary edge of a solid).
std::vector<TopoDS_Face> adjacentFaces(const TopoDS_Shape& shape, const TopoDS_Edge& edge);
std::string edgeName(const NamedShape& shape, const TopoDS_Edge& edge);

// --- Geometric signature and references ---------------------------------------------------------

struct FaceSignature {
    int surface = -1;     // GeomAbs_SurfaceType
    gp_Pnt centroid;
    gp_Dir normal;        // planes: outward normal; other surfaces: unused
    bool planar = false;
    double area = 0.0;

    bool operator==(const FaceSignature&) const;
};
FaceSignature signatureOf(const TopoDS_Face& face);
// 0 for identical faces, growing with the difference; `size` scales distances (the model size).
double mismatch(const FaceSignature& a, const FaceSignature& b, double size);

// What tells apart faces or edges that share their names: hashes of the names round them, of which
// at most kMostNear are kept. Not part of what is compared: a pick is the same pick without them.
constexpr std::size_t kMostNear = 16;

struct FaceRef {
    std::string name;
    FaceSignature signature;
    std::vector<std::string> also;   // the other names of a merged face
    std::vector<std::uint32_t> beside; // the faces it borders
    int twins = 0;                   // how many faces had the name when it was picked (0: not known)
    // Its normal is known to point out of the material. Older files have it the wrong way round for mirrored
    // planes: the flat ends of turned parts and faces of mirrored bodies.
    bool outward = false;

    bool isNull() const { return name.empty() && signature.surface < 0; }
    bool operator==(const FaceRef& o) const { return name == o.name && signature == o.signature; }
};

// The hash references keep of a name; the names of the faces that border `face`, a face of `shape`.
std::uint32_t nameHash(const std::string& name);
std::vector<std::string> namesRound(const NamedShape& shape, const TopoDS_Face& face);

enum class RefStatus {
    Exact,     // the name found one face, or one of several that stands where the picked one stood
    Ambiguous, // the name sits on several faces (split) that nothing tells apart, or the names of a
               // merged face have parted: the closest by signature was taken
    Repaired,  // the name is gone: a face that looks the same was taken
    Missing,   // nothing found: the user must pick again
};
const char* refStatusName(RefStatus status);

struct Resolved {
    TopoDS_Face face;
    RefStatus status = RefStatus::Missing;
    // The reference is from before normals always pointed out of the material (FaceRef::outward), and took
    // this one the other way: what was made on it then goes that way still.
    bool turned = false;
};

// Notes how each reference looked for on this thread was found, while one is alive: what one of them
// was found as is the best answer of all the shapes it was looked for in. For features that take
// planes, axes and points through several hands to say so when one was a guess.
class RefLog {
public:
    RefLog();
    ~RefLog();
    RefLog(const RefLog&) = delete;
    RefLog& operator=(const RefLog&) = delete;
    // The worst of the answers, leaving out references that were not found at all.
    RefStatus worst() const;

    static void note(const std::string& key, RefStatus status);

private:
    std::map<std::string, RefStatus> m_found;
    RefLog* m_outer;
};

// A reference to `face` (a face of `shape`) for storing in a feature.
FaceRef referenceTo(const NamedShape& shape, const TopoDS_Face& face);
// How different a face looks from the one a reference was made to.
double mismatch(const FaceRef& ref, const TopoDS_Face& face, double size);
// Finds the referenced face among `shapes` (all bodies of the part at that point of the history).
Resolved resolve(const std::vector<const NamedShape*>& shapes, const FaceRef& ref);

struct EdgeSignature {
    int curve = -1;        // GeomAbs_CurveType
    gp_Pnt middle;         // point at the middle parameter
    gp_Dir direction;      // straight edges: the line direction (sign ignored)
    bool straight = false;
    double length = 0.0;

    bool operator==(const EdgeSignature&) const;
};
EdgeSignature edgeSignatureOf(const TopoDS_Edge& edge);
double mismatch(const EdgeSignature& a, const EdgeSignature& b, double size);

struct EdgeRef {
    std::string face1, face2; // the names of the two faces it joins, sorted (empty: no name)
    EdgeSignature signature;
    std::vector<std::string> also1, also2; // the other names of those faces, when merged
    std::vector<std::uint32_t> beside;       // the faces that meet it at its ends
    gp_XYZ offset;                         // from the middle of the first face to the middle of the edge
    int twins = 0;                         // how many edges had the name when it was picked (0: not known)

    bool isNull() const { return face1.empty() && face2.empty() && signature.curve < 0; }
    std::string name() const { return face1.empty() && face2.empty() ? std::string() : face1 + "^" + face2; }
    bool operator==(const EdgeRef& o) const { return face1 == o.face1 && face2 == o.face2 && signature == o.signature; }
};

struct ResolvedEdge {
    TopoDS_Edge edge;
    RefStatus status = RefStatus::Missing;
    int shape = -1; // index into the searched shapes
};

EdgeRef edgeReferenceTo(const NamedShape& shape, const TopoDS_Edge& edge);
ResolvedEdge resolveEdge(const std::vector<const NamedShape*>& shapes, const EdgeRef& ref);

// --- Planes ------------------------------------------------------------------------------------------

// The plane of a planar face with its normal pointing out of the material (null for curved faces).
std::optional<gp_Pln> planeOfFace(const TopoDS_Shape& face);
// The same for a face that a reference was found as, with its normal the way the reference took it.
std::optional<gp_Pln> planeOfFace(const Resolved& found);
// Sketch axes on a face: origin is the model origin projected onto the face, "up" as close to +Y
// as the face allows (like the standard views).
gp_Ax3 sketchAxesOnFace(const gp_Pln& face);
// The sketch axes after the face moved: same in-plane directions when the normal did not change
// (only the origin follows the face); otherwise fresh axes, "up" chosen so that the sketch turns
// no further than the face did.
gp_Ax3 followFace(const gp_Ax3& old, const gp_Pln& face);

} // namespace bl::kernel
