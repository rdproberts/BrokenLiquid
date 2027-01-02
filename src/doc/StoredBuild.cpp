#include "doc/StoredBuild.h"

#include "doc/Rebuild.h"

#include <BRep_Builder.hxx>
#include <BinTools_ShapeSet.hxx>
#include <Standard_Failure.hxx>
#include <Standard_Version.hxx>
#include <TopoDS.hxx>

#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>

namespace bl::doc {

extern const char* const kBuildKey; // written by the build: another one when the code that builds parts changes

namespace {

constexpr double kWorthStoring = 250.0;       // ms: what builds faster is not stored
constexpr qsizetype kLargest = 48 * 1024 * 1024; // bytes: beyond it only what the last feature made

QByteArray keyOf(const QByteArray& modelJson) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray(kBuildKey));
    hash.addData(QByteArray(OCC_VERSION_COMPLETE));
    hash.addData(modelJson);
    return hash.result();
}

// Of what is stored: shapes read from bytes that a bad disk or a broken download changed can be anything.
QByteArray sumOf(const QByteArray& data, const QByteArray& shapes) {
    QCryptographicHash hash(QCryptographicHash::Sha1); // against accidents, so the quick one will do
    hash.addData(data);
    hash.addData(shapes);
    return hash.result();
}

// One description of what is stored, for writing and for reading.
class Writer {
public:
    static constexpr bool kReading = false;

    explicit Writer(QByteArray& data) : m_out(&data, QIODevice::WriteOnly) {
        m_out.setVersion(QDataStream::Qt_6_5);
        m_shapes.SetWithTriangles(false);
        m_shapes.SetWithNormals(false);
    }

    void operator()(const double& v) { m_out << v; }
    void operator()(const bool& v) { m_out << v; }
    void operator()(const int& v) { m_out << qint32(v); }
    void operator()(const QUuid& v) { m_out << v; }
    void operator()(const QString& v) { m_out << v; }
    void operator()(const std::string& v) { // the same names come again and again
        const auto [it, fresh] = m_strings.try_emplace(v, static_cast<quint32>(m_strings.size()));
        m_out << it->second;
        if (fresh) {
            m_out << QByteArray::fromStdString(v);
        }
    }
    void operator()(const TopoDS_Shape& s) {
        if (s.IsNull()) {
            m_out << qint32(0);
            return;
        }
        m_shapes.Add(s);
        TopoDS_Shape plain = s;
        plain.Location(TopLoc_Location(), false);
        m_out << qint32(m_shapes.Index(plain)) << quint8(s.Orientation()) << qint32(m_shapes.Locations().Index(s.Location()));
    }
    std::size_t count(std::size_t n) {
        m_out << quint32(n);
        return n;
    }
    // A thing several features share: true the first time, when it has to be written.
    bool once(const void* thing) {
        const auto [it, fresh] = m_things.try_emplace(thing, static_cast<quint32>(m_things.size()));
        m_out << it->second << fresh;
        return fresh;
    }
    std::string shapes() {
        std::ostringstream out(std::ios::binary);
        m_shapes.Write(out);
        return std::move(out).str();
    }

private:
    QDataStream m_out;
    BinTools_ShapeSet m_shapes;
    std::unordered_map<std::string, quint32> m_strings;
    std::unordered_map<const void*, quint32> m_things;
};

class Reader {
public:
    static constexpr bool kReading = true;

    Reader(const QByteArray& data, const QByteArray& shapes) : m_in(data) {
        m_in.setVersion(QDataStream::Qt_6_5);
        std::istringstream in(shapes.toStdString(), std::ios::binary);
        m_shapes.Read(in);
    }

    void operator()(double& v) { m_in >> v; }
    void operator()(bool& v) { m_in >> v; }
    void operator()(int& v) {
        qint32 n = 0;
        m_in >> n;
        v = n;
    }
    void operator()(QUuid& v) { m_in >> v; }
    void operator()(QString& v) { m_in >> v; }
    void operator()(std::string& v) {
        quint32 at = 0;
        m_in >> at;
        if (at == m_strings.size()) {
            QByteArray text;
            m_in >> text;
            m_strings.push_back(text.toStdString());
        }
        v = m_strings.at(at);
    }
    void operator()(TopoDS_Shape& s) {
        qint32 index = 0, location = 0;
        m_in >> index;
        if (index == 0) {
            s.Nullify();
            return;
        }
        quint8 orientation = 0;
        m_in >> orientation >> location;
        if (index < 1 || index > m_shapes.NbShapes() || orientation > TopAbs_EXTERNAL) {
            throw std::runtime_error("a shape is missing");
        }
        s = m_shapes.Shape(index);
        s.Orientation(static_cast<TopAbs_Orientation>(orientation));
        s.Location(location > 0 ? m_shapes.Locations().Location(location) : TopLoc_Location(), false);
    }
    std::size_t count(std::size_t) {
        quint32 n = 0;
        m_in >> n;
        if (n > 100'000'000 || m_in.status() != QDataStream::Ok) {
            throw std::runtime_error("it ends too soon");
        }
        return n;
    }
    std::pair<std::size_t, bool> once() {
        quint32 at = 0;
        bool fresh = false;
        m_in >> at >> fresh;
        return {at, fresh};
    }
    std::vector<std::shared_ptr<const void>>& things() { return m_things; }
    bool good() const { return m_in.status() == QDataStream::Ok; }

private:
    QDataStream m_in;
    BinTools_ShapeSet m_shapes;
    std::vector<std::string> m_strings;
    std::vector<std::shared_ptr<const void>> m_things;
};

// const when writing.
template <class A, class T>
using In = std::conditional_t<A::kReading, T, const T>;

template <class A, class E>
    requires std::is_enum_v<E>
void put(A& a, E& v) {
    int n = static_cast<int>(v);
    a(n);
    if constexpr (A::kReading) {
        v = static_cast<E>(n);
    }
}

template <class A>
void put(A& a, In<A, gp_Pnt>& p) {
    double x = p.X(), y = p.Y(), z = p.Z();
    a(x), a(y), a(z);
    if constexpr (A::kReading) {
        p.SetCoord(x, y, z);
    }
}

// Unit vectors go to and from their numbers without being made unit again, which could change the last bit.
template <class A>
void putDir(A& a, In<A, gp_Dir>& d) {
    double x = d.X(), y = d.Y(), z = d.Z();
    a(x), a(y), a(z);
    if constexpr (A::kReading) {
        d = gp_Dir(x, y, z);
    }
}

template <class A>
void put(A& a, In<A, gp_Ax1>& axis) {
    gp_Pnt at = axis.Location();
    gp_Dir along = axis.Direction();
    put(a, at);
    putDir(a, along);
    if constexpr (A::kReading) {
        axis = gp_Ax1(at, along);
    }
}

template <class A>
void put(A& a, In<A, gp_Ax3>& axes) {
    gp_Pnt at = axes.Location();
    gp_Dir z = axes.Direction(), x = axes.XDirection();
    bool direct = axes.Direct();
    put(a, at);
    putDir(a, z);
    putDir(a, x);
    a(direct);
    if constexpr (A::kReading) {
        axes = gp_Ax3(at, z, x);
        if (!direct) {
            axes.YReverse();
        }
    }
}

template <class A>
void put(A& a, In<A, gp_Pln>& plane) {
    gp_Ax3 axes = plane.Position();
    put(a, axes);
    if constexpr (A::kReading) {
        plane = gp_Pln(axes);
    }
}

template <class A>
void put(A& a, In<A, gp_Trsf>& t) {
    TopoDS_Shape carrier; // the exact numbers, as a shape's place keeps them
    if constexpr (!A::kReading) {
        TopoDS_Vertex v;
        BRep_Builder().MakeVertex(v, gp_Pnt(), 1e-7);
        carrier = v.Moved(TopLoc_Location(t), false);
    }
    a(carrier);
    if constexpr (A::kReading) {
        t = carrier.Location().Transformation();
    }
}

template <class A, class T, class F>
void list(A& a, T& items, F each) {
    const std::size_t n = a.count(items.size());
    if constexpr (A::kReading) {
        items.clear();
        items.resize(n);
    }
    for (auto& item : items) {
        each(item);
    }
}

template <class A>
void put(A& a, In<A, kernel::NamedShape>& s) {
    a(s.shape);
    list(a, s.faces, [&](auto& named) {
        if constexpr (A::kReading) {
            TopoDS_Shape face;
            a(face);
            named.first = TopoDS::Face(face);
        } else {
            a(static_cast<const TopoDS_Shape&>(named.first));
        }
        a(named.second);
    });
}

template <class A>
void put(A& a, In<A, kernel::FaceRef>& r) {
    a(r.name);
    list(a, r.also, [&](auto& name) { a(name); });
    list(a, r.beside, [&](auto& hash) {
        int n = static_cast<int>(hash);
        a(n);
        if constexpr (A::kReading) {
            hash = static_cast<std::uint32_t>(n);
        }
    });
    a(r.twins);
    auto& g = r.signature;
    a(g.surface);
    put(a, g.centroid);
    putDir(a, g.normal);
    a(g.area);
    a(g.planar);
}

template <class A>
void put(A& a, In<A, kernel::SheetRules>& r) {
    a(r.thickness), a(r.radius), a(r.kFactor);
    put(a, r.relief);
    a(r.reliefWidth), a(r.reliefDepth);
}

template <class A>
void put(A& a, In<A, kernel::SheetBend>& b) {
    put(a, b.inner);
    put(a, b.outer);
    put(a, b.axis);
    putDir(a, b.start);
    a(b.angle), a(b.radius), a(b.thickness), a(b.kFactor);
}

template <class A>
void put(A& a, In<A, kernel::FlatPattern>& f) {
    put(a, f.blank);
    a(f.folded);
    put(a, f.axes);
    a(f.grain);
    list(a, f.lines, [&](auto& line) {
        put(a, line.bend);
        put(a, line.a);
        put(a, line.b);
        a(line.up);
    });
}

template <class A>
void put(A& a, In<A, std::vector<kernel::UnfoldStep>>& steps) {
    list(a, steps, [&](auto& s) {
        put(a, s.before);
        put(a, s.after);
        put(a, s.moving);
        put(a, s.bend);
        a(s.width);
        put(a, s.move);
    });
}

template <class A>
void put(A& a, In<A, kernel::Stock>& s) {
    auto& c = s.section;
    a(c.name), a(c.shape), a(c.width), a(c.height), a(c.wall), a(c.flange), a(c.sketch), a(c.corner), a(c.root), a(c.toe);
    a(s.key);
    put(a, s.frame);
    put(a, s.end);
    for (int k : {0, 1}) {
        put(a, s.ends[k]);
        a(s.angles[k]);
        a(s.flat[k]);
        list(a, s.more[k], [&](auto& plane) { put(a, plane); });
    }
    a(s.x), a(s.y), a(s.length);
    put(a, s.bend);
    a(s.sweep), a(s.turned), a(s.from), a(s.to);
    a(s.made);
}

template <class A>
void put(A& a, In<A, kernel::PlasticSizes>& s) {
    put(a, s.kind);
    put(a, s.mode);
    a(s.outside), a(s.width), a(s.height), a(s.clearance), a(s.length), a(s.root), a(s.tip), a(s.catchDepth), a(s.catchAngle);
    a(s.direction), a(s.diameter), a(s.draft), a(s.fillet), a(s.pinHeight), a(s.ribs), a(s.ribThickness), a(s.ribHeight);
    a(s.ribLength), a(s.toWalls), a(s.pin);
}

// What several features' results share is stored once and shared again after reading.
template <class A, class P>
    requires requires(P& p) { p.use_count(); }
void put(A& a, P& thing) {
    using T = std::remove_const_t<typename std::remove_const_t<P>::element_type>;
    if constexpr (A::kReading) {
        const auto [at, fresh] = a.once();
        if (fresh) {
            bool there = false;
            a(there);
            std::shared_ptr<T> made;
            if (there) {
                made = std::make_shared<T>();
                put(a, *made);
            }
            if (a.things().size() <= at) {
                a.things().resize(at + 1);
            }
            a.things()[at] = made;
        }
        thing = std::static_pointer_cast<const T>(a.things().at(at));
    } else if (a.once(thing.get())) {
        const bool there = thing != nullptr;
        a(there);
        if (there) {
            put(a, *thing);
        }
    }
}

template <class A>
void put(A& a, In<A, BuildState>& s) {
    list(a, s.bodies, [&](auto& b) {
        a(b.id), a(b.creator);
        put(a, b.shape);
        a(b.pieceName);
        put(a, b.stock);
        a(b.piece);
    });
    list(a, s.planes, [&](auto& p) { a(p.id), put(a, p.axes); });
    list(a, s.axes, [&](auto& x) { a(x.id), put(a, x.axis); });
    list(a, s.points, [&](auto& p) { a(p.id), put(a, p.point); });
    list(a, s.csystems, [&](auto& c) { a(c.id), put(a, c.axes); });
    list(a, s.connections, [&](auto& c) {
        a(c.id), put(a, c.kind), put(a, c.axes), a(c.straight), a(c.largest), a(c.allowance), a(c.owner), a(c.part), a(c.name);
        list(a, c.pins, [&](auto& p) { a(p.number), a(p.name), a(p.signal), put(a, p.at), a(p.row), a(p.column); });
    });
    list(a, s.threads, [&](auto& t) {
        a(t.feature), put(a, t.axis), a(t.diameter), a(t.length), a(t.throughAll), a(t.depth), a(t.cosmetic), a(t.external), a(t.minor);
    });
    list(a, s.curves, [&](auto& c) { a(c.id), a(c.shape); });
    a(s.sheetBody);
    put(a, s.sheetRules);
    put(a, s.flat);
    put(a, s.unfolded);
    put(a, s.developed);
    a(s.refolded);
    list(a, s.hooks, [&](auto& h) { a(h.id), a(h.body), put(a, h.axes), put(a, h.sizes); });
}

// The features' results from `first` on, and the part's own.
template <class A>
void putAll(A& a, In<A, PartModel>& m, int first) {
    a(first);
    int i = 0;
    for (auto& f : m.features) {
        put(a, f.state);
        a(f.message), a(f.ofWhole), a(f.buildTime);
        if (i++ >= first) {
            put(a, f.after);
        }
    }
    put(a, m.flat);
}

QByteArray packed(const PartModel& model, const QByteArray& key, int first) {
    QByteArray data;
    std::string shapes;
    {
        Writer writer(data);
        putAll(writer, model, first);
        shapes = writer.shapes();
    }
    QByteArray out;
    QDataStream stream(&out, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_5);
    const QByteArray made = QByteArray::fromStdString(shapes);
    stream << key << sumOf(data, made) << data << made;
    return out;
}

} // namespace

const char* buildKey() { return kBuildKey; }

double buildTime(const PartModel& model) {
    double ms = 0.0;
    for (const Feature& f : model.features) {
        ms += f.buildTime;
    }
    return ms;
}

QByteArray packBuild(const PartModel& model, const QByteArray& modelJson) {
    // A route also needs its exact paths and guide positions, which the shape cache does not store.
    if (std::ranges::any_of(model.features, [](const Feature& f) { return bool(f.route); })) return {};
    if (buildTime(model) < kWorthStoring || !hasBuildResults(model)) {
        return {};
    }
    const auto started = std::chrono::steady_clock::now();
    try {
        const QByteArray key = keyOf(modelJson);
        QByteArray out = packed(model, key, 0);
        if (out.size() > kLargest) {
            out = packed(model, key, static_cast<int>(model.features.size()) - 1);
        }
        spdlog::info("stored what the part's features made: {} KB in {} ms", out.size() / 1024,
                     std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
        return out;
    } catch (const Standard_Failure& e) {
        spdlog::warn("what the part's features made could not be stored: {}", e.what());
    } catch (const std::exception& e) {
        spdlog::warn("what the part's features made could not be stored: {}", e.what());
    }
    return {};
}

bool unpackBuild(PartModel& model, const QByteArray& stored, const QByteArray& modelJson) {
    if (stored.isEmpty()) {
        return false;
    }
    const auto started = std::chrono::steady_clock::now();
    PartModel with = model;
    try {
        QByteArray key, sum, data, shapes;
        QDataStream stream(stored);
        stream.setVersion(QDataStream::Qt_6_5);
        stream >> key;
        if (key != keyOf(modelJson)) { // built in another way, or changed by hand
            return false;
        }
        stream >> sum >> data >> shapes;
        if (stream.status() != QDataStream::Ok || sum != sumOf(data, shapes)) {
            spdlog::warn("what the part's features made is damaged in the file: the part is built again");
            return false;
        }
        Reader reader(data, shapes);
        int first = 0;
        putAll(reader, with, first);
        if (!reader.good()) {
            return false;
        }
    } catch (const Standard_Failure& e) {
        spdlog::warn("what the part's features made could not be read: {}", e.what());
        return false;
    } catch (const std::exception& e) {
        spdlog::warn("what the part's features made could not be read: {}", e.what());
        return false;
    }
    with.stored = true;
    model = std::move(with);
    spdlog::info("read what the part's {} features made in {} ms", model.features.size(),
                 std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
    return true;
}

} // namespace bl::doc
