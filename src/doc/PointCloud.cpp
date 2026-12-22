#include "doc/PointCloud.h"

#include <QDataStream>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QtEndian>

#include <bit>
#include <cmath>
#include <stdexcept>

namespace bl::doc {
namespace {

void require(bool ok) {
    if (!ok) {
        throw std::runtime_error(QObject::tr("Check the scan format, coordinates and point count.").toStdString());
    }
}

double number(const QByteArray& text) {
    bool ok;
    const auto d = text.toDouble(&ok);
    require(ok && std::isfinite(d));
    return d;
}

struct Column {
    QByteArray name;
    QByteArray type;
};

double binary(QFile& f, const QByteArray& type, bool little) {
    const auto read = [&]<class T>(T v) {
        require(f.read(reinterpret_cast<char*>(&v), sizeof(v)) == sizeof(v));
        return double(little ? qFromLittleEndian(v) : qFromBigEndian(v));
    };
    if (type == "float" || type == "float32") return read(float{});
    if (type == "double" || type == "float64") return read(double{});
    if (type == "int" || type == "int32") return read(qint32{});
    if (type == "uint" || type == "uint32") return read(quint32{});
    if (type == "short" || type == "int16") return read(qint16{});
    if (type == "ushort" || type == "uint16") return read(quint16{});
    if (type == "char" || type == "int8") return read(qint8{});
    require(type == "uchar" || type == "uint8");
    return read(quint8{});
}

void add(PointCloud& out, const std::vector<Column>& fields, const std::vector<double>& row) {
    require(row.size() == fields.size());
    Sample s;
    int channels = 0, axes = 0;
    double rgb[3]{};
    for (size_t i = 0; i < fields.size(); ++i) {
        const auto& name = fields[i].name;
        const double v = row[i];
        require(std::isfinite(v));
        if (name == "x" || name == "y" || name == "z") {
            const int axis = name[0] - 'x';
            axes |= 1 << axis;
            s.point.SetCoord(axis + 1, v);
        } else if (name == "nx" || name == "ny" || name == "nz" ||
                   name == "normal_x" || name == "normal_y" || name == "normal_z") {
            s.normal.SetCoord(name.back() - 'x' + 1, v);
        } else if (name == "r" || name == "red") {
            rgb[0] = v;
            channels |= 1;
        } else if (name == "g" || name == "green") {
            rgb[1] = v;
            channels |= 2;
        } else if (name == "b" || name == "blue") {
            rgb[2] = v;
            channels |= 4;
        } else if (name == "rgb" || name == "rgba") {
            require(v >= 0 && v <= UINT32_MAX);
            s.color = QColor::fromRgb(fields[i].type == "f" ? std::bit_cast<quint32>(float(v)) : quint32(v));
        }
    }
    require(axes == 7 && (channels == 0 || channels == 7));
    if (channels == 7) {
        for (double c : rgb) require(c >= 0 && c <= 255);
        s.color = QColor(qRound(rgb[0]), qRound(rgb[1]), qRound(rgb[2]));
    }
    out.points.push_back(s);
}

QList<QByteArray> words(QFile& f) {
    const bool first = f.pos() == 0;
    QByteArray line = f.readLine();
    if (first && line.startsWith("\xEF\xBB\xBF")) { // a byte order mark, as spreadsheets put before the text
        line.remove(0, 3);
    }
    return line.split('#').front().replace(',', ' ').simplified().toLower().split(' ');
}

void readTable(QFile& file, PointCloud& cloud, bool ply, bool pcd) {
    std::vector<Column> fields;
    bool raw = false, little = true;
    int count = -1;
    if (ply || pcd) {
        bool vertices = false, ready = false;
        while (!file.atEnd()) {
            const auto w = words(file);
            const auto& key = w.front();
            if (ply && key == "format") {
                raw = w.value(1) != "ascii";
                little = w.value(1) == "binary_little_endian";
                require(!raw || little || w.value(1) == "binary_big_endian");
            } else if (ply && key == "element") {
                vertices = w.value(1) == "vertex";
                require(w.size() == 3 && (vertices || count >= 0));
                if (vertices) count = w[2].toInt();
            } else if (ply && vertices && key == "property") {
                require(w.size() == 3);
                fields.push_back({w[2], w[1]});
            } else if (pcd && key == "fields") {
                for (const auto& name : w.mid(1)) fields.push_back({name, {}});
            } else if (pcd && key == "type") {
                require(size_t(w.size()) == fields.size() + 1);
                for (size_t i = 0; i < fields.size(); ++i) fields[i].type = w[i + 1];
            } else if (pcd && key == "count") {
                std::vector<Column> expanded;
                require(size_t(w.size()) == fields.size() + 1);
                for (size_t i = 0; i < fields.size(); ++i) {
                    const int n = w[i + 1].toInt();
                    require(n > 0 && n <= 4096);
                    expanded.push_back(fields[i]);
                    expanded.resize(expanded.size() + n - 1);
                }
                fields = std::move(expanded);
            } else if (pcd && key == "points") {
                count = w.value(1).toInt();
            } else if ((ply && key == "end_header") || (pcd && key == "data")) {
                require(ply || w.value(1) == "ascii");
                ready = true;
                break;
            }
        }
        require(ready && count > 0 && !fields.empty());
    }
    std::vector<double> row;
    while (!file.atEnd() && (count < 0 || cloud.points.size() < size_t(count))) {
        row.clear();
        if (raw) {
            for (const auto& col : fields) row.push_back(binary(file, col.type, little));
        } else {
            const auto w = words(file);
            if (w.front().isEmpty()) continue;
            if (fields.empty() && w.front() == "x") {
                for (const auto& name : w) fields.push_back({name, {}});
                continue;
            }
            for (const auto& v : w) row.push_back(number(v));
            if (fields.empty()) {
                require(row.size() == 3 || row.size() == 6 || row.size() == 9);
                fields = {{"x"}, {"y"}, {"z"}};
                // Six columns can mean normals or byte RGB. A header resolves ambiguous dark colours.
                if (row.size() == 9 || (row.size() == 6 && std::hypot(row[3], row[4], row[5]) <= 1.001)) {
                    fields.insert(fields.end(), {{"nx"}, {"ny"}, {"nz"}});
                }
                if (row.size() > fields.size()) fields.insert(fields.end(), {{"r"}, {"g"}, {"b"}});
            }
        }
        add(cloud, fields, row);
    }
    require(!cloud.points.empty() && (count < 0 || cloud.points.size() == size_t(count)));
}

} // namespace

Scan readCloud(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
    auto cloud = std::make_shared<PointCloud>();
    cloud->name = QFileInfo(path).fileName();
    const auto ext = QFileInfo(path).suffix().toLower();
    readTable(file, *cloud, ext == "ply", ext == "pcd");
    return cloud;
}

QByteArray packCloud(const PointCloud& cloud) {
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << cloud.name << quint64(cloud.points.size());
    for (const auto& s : cloud.points) {
        out << s.point.X() << s.point.Y() << s.point.Z()
            << s.normal.X() << s.normal.Y() << s.normal.Z() << s.color;
    }
    require(out.status() == QDataStream::Ok);
    return bytes;
}

Scan unpackCloud(const QByteArray& bytes) {
    QDataStream in(bytes);
    in.setVersion(QDataStream::Qt_6_0);
    auto scan = std::make_shared<PointCloud>();
    quint64 count;
    in >> scan->name >> count;
    require(in.status() == QDataStream::Ok && count && count <= quint64(bytes.size() / 48));
    for (quint64 i = 0; i < count; ++i) {
        double v[6];
        for (auto& x : v) {
            in >> x;
            require(in.status() == QDataStream::Ok && std::isfinite(x));
        }
        auto& s = scan->points.emplace_back();
        s.point = gp_Pnt(v[0], v[1], v[2]);
        s.normal = gp_Vec(v[3], v[4], v[5]);
        in >> s.color;
    }
    require(in.status() == QDataStream::Ok && in.atEnd());
    return scan;
}

} // namespace bl::doc
