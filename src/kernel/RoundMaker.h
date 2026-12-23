#pragma once

// The library's makers of rounds and of bevels, with what they lack: they can be stopped, and they give up. A round
// that turns out not to settle (the outlines of some letters, a bevel far smaller than its faces' bends) is cut into
// thousands of ever shorter pieces there, for minutes.

#include <BRepBuilderAPI_MakeShape.hxx>
#include <ChFi3d_ChBuilder.hxx>
#include <ChFi3d_FilBuilder.hxx>
#include <ChFiDS_Spine.hxx>
#include <NCollection_Map.hxx>
#include <TopTools_ShapeMapHasher.hxx>

namespace bl::kernel {

// What both have in common; `Library` is the library's builder.
template <class Library>
class EdgeBuilder : public Library {
public:
    using Library::Library;

    void watch(const Message_ProgressRange* range) { m_range = range; }

protected:
    using Pieces = NCollection_Sequence<occ::handle<ChFiDS_SurfData>>;
    // What PerformSurf is given.
    struct Task {
        Pieces& pieces;
        const occ::handle<ChFiDS_ElSpine>& guide;
        const occ::handle<ChFiDS_Spine>& spine;
        const occ::handle<BRepAdaptor_Surface>& s1;
        const occ::handle<Adaptor3d_TopolTool>& i1;
        const occ::handle<BRepAdaptor_Surface>& s2;
        const occ::handle<Adaptor3d_TopolTool>& i2;
        double maxStep, sag, guideTolerance;
        double &first, &last;
        bool inside, approach, forward, onS1, onS2;
        const math_Vector& start;
        int &atFirst, &atLast;
    };
    // The surface of the round or bevel that `function` gives the sections of. `size`: its radius or width.
    template <class Function, class Inverse>
    bool make(const Task& t, Function& function, Inverse& inverse, double size);
    // Whether to stop, now and then: throws.
    void look();

private:
    const Message_ProgressRange* m_range = nullptr;
    int m_looks = 0;
    bool m_over = false;
};

class RoundBuilder : public EdgeBuilder<ChFi3d_FilBuilder> {
public:
    using EdgeBuilder::EdgeBuilder;

protected:
    using ChFi3d_FilBuilder::PerformSurf;
    bool PerformSurf(Pieces& pieces, const occ::handle<ChFiDS_ElSpine>& guide, const occ::handle<ChFiDS_Spine>& spine, int side,
                     const occ::handle<BRepAdaptor_Surface>& s1, const occ::handle<Adaptor3d_TopolTool>& i1,
                     const occ::handle<BRepAdaptor_Surface>& s2, const occ::handle<Adaptor3d_TopolTool>& i2, double maxStep, double sag,
                     double guideTolerance, double& first, double& last, bool inside, bool approach, bool forward, bool onS1, bool onS2,
                     const math_Vector& start, int& atFirst, int& atLast) override;
};

class BevelBuilder : public EdgeBuilder<ChFi3d_ChBuilder> {
public:
    using EdgeBuilder::EdgeBuilder;

protected:
    using ChFi3d_ChBuilder::PerformSurf;
    bool PerformSurf(Pieces& pieces, const occ::handle<ChFiDS_ElSpine>& guide, const occ::handle<ChFiDS_Spine>& spine, int side,
                     const occ::handle<BRepAdaptor_Surface>& s1, const occ::handle<Adaptor3d_TopolTool>& i1,
                     const occ::handle<BRepAdaptor_Surface>& s2, const occ::handle<Adaptor3d_TopolTool>& i2, double maxStep, double sag,
                     double guideTolerance, double& first, double& last, bool inside, bool approach, bool forward, bool onS1, bool onS2,
                     const math_Vector& start, int& atFirst, int& atLast) override;
};

// As the library's BRepFilletAPI_MakeFillet and BRepFilletAPI_MakeChamfer, of which they have what is used.
template <class Builder>
class EdgeMaker : public BRepBuilderAPI_MakeShape {
public:
    explicit EdgeMaker(const TopoDS_Shape& body) : m_builder(body) {}

    int NbContours() const { return m_builder.NbElements(); }
    int Contour(const TopoDS_Edge& edge) const { return m_builder.Contains(edge); }
    int NbEdges(int contour) const { return m_builder.Value(contour)->NbEdges(); }
    const TopoDS_Edge& Edge(int contour, int i) const { return m_builder.Value(contour)->Edges(i); }
    bool Closed(int contour) const { return m_builder.Closed(contour); }

    void Build(const Message_ProgressRange& range = Message_ProgressRange()) override;
    const NCollection_List<TopoDS_Shape>& Generated(const TopoDS_Shape& edge) override { return m_builder.Generated(edge); }
    const NCollection_List<TopoDS_Shape>& Modified(const TopoDS_Shape& face) override;
    bool IsDeleted(const TopoDS_Shape& face) override;

protected:
    Builder m_builder;

private:
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> m_faces; // of the result
};

class RoundMaker : public EdgeMaker<RoundBuilder> {
public:
    using EdgeMaker::EdgeMaker;

    void Add(double radius, const TopoDS_Edge& edge) { Add(radius, radius, edge); }
    void Add(double first, double last, const TopoDS_Edge& edge);
};

class BevelMaker : public EdgeMaker<BevelBuilder> {
public:
    using EdgeMaker::EdgeMaker;

    void Add(double distance, const TopoDS_Edge& edge) { m_builder.Add(distance, edge); }
    void Add(double onFace, double other, const TopoDS_Edge& edge, const TopoDS_Face& face) { m_builder.Add(onFace, other, edge, face); }
    void AddDA(double distance, double angle, const TopoDS_Edge& edge, const TopoDS_Face& face) { m_builder.AddDA(distance, angle, edge, face); }
};

} // namespace bl::kernel
