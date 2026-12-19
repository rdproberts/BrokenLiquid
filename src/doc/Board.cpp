#include "doc/Board.h"

#include "doc/Rebuild.h"

#include <QFile>
#include <QObject>
#include <QRegularExpression>

#include <cmath>
#include <stdexcept>

namespace bl::doc {
namespace {

QString read(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
    return QString::fromLatin1(file.readAll());
}

void check(bool ok) {
    if (!ok) {
        throw std::runtime_error(QObject::tr("Check the board layer, drill tools, units and coordinate format.")
                                     .toStdString());
    }
}

struct Format {
    double unit = 0;
    int whole = 0, fraction = 0;
    bool omitTrailing = false;

    double value(QString digits) const {
        check(unit != 0);
        const int sign = digits.startsWith('-') ? -1 : 1;
        if (digits.startsWith('-') || digits.startsWith('+')) digits.remove(0, 1);
        if (!digits.contains('.')) {
            check(fraction > 0 && digits.size() <= whole + fraction);
            if (omitTrailing) digits = digits.leftJustified(whole + fraction, '0');
            digits = digits.rightJustified(whole + fraction, '0');
            digits.insert(whole, '.');
        }
        bool ok;
        const double result = digits.toDouble(&ok);
        check(ok && std::isfinite(result));
        return sign * result * unit;
    }
};

struct XY {
    double x = 0, y = 0;
};

XY coordinates(const QString& command, const Format& f, XY previous = {}, bool offsets = false) {
    static const QRegularExpression axes(R"(([XYIJ])([+-]?[0-9.]+))");
    auto it = axes.globalMatch(command);
    while (it.hasNext()) {
        const auto m = it.next();
        const auto axis = m.captured(1).front();
        if (axis == (offsets ? 'I' : 'X')) previous.x = f.value(m.captured(2));
        if (axis == (offsets ? 'J' : 'Y')) previous.y = f.value(m.captured(2));
    }
    return previous;
}

void profile(sketch::Sketch& sketch, const QString& data) {
    Format f;
    XY at;
    int mode = 1, operation = 2;
    bool single = false;
    const QRegularExpression format(R"(FS([LT])A[X](\d)(\d)Y\2\3)");
    const QRegularExpression codes(R"(([GD])(\d+))");
    int drawn = 0;
    for (auto line : data.toUpper().split('*')) {
        line.remove('%');
        line = line.simplified().remove(' ');
        if (line.startsWith("G04") || line.startsWith("G4") || line.startsWith('T') ||
            line.startsWith('A') || line.startsWith("LP")) continue;
        if (line.startsWith("FS")) {
            auto m = format.match(line);
            check(m.hasMatch());
            f.omitTrailing = m.captured(1) == "T";
            f.whole = m.captured(2).toInt();
            f.fraction = m.captured(3).toInt();
            continue;
        }
        if (line == "MOMM") f.unit = 1;
        if (line == "MOIN") f.unit = 25.4;
        if (line == "M02") break;
        auto it = codes.globalMatch(line);
        while (it.hasNext()) {
            const auto m = it.next();
            const int code = m.captured(2).toInt();
            if (m.captured(1) == "D") {
                if (code <= 3) operation = code;
            } else {
                if (code >= 1 && code <= 3) mode = code;
                if (code == 74 || code == 75) single = code == 74;
                if (code == 70 || code == 71) f.unit = code == 70 ? 25.4 : 1;
                check(code != 91);
            }
        }
        if (!line.contains('X') && !line.contains('Y') && !line.contains('I') && !line.contains('J')) continue;
        const auto end = coordinates(line, f, at);
        if (operation == 1) {
            if (mode == 1) {
                check(at.x != end.x || at.y != end.y);
                sketch.addLine(at.x, at.y, end.x, end.y);
            } else {
                const auto delta = coordinates(line, f, {}, true);
                const double radius = std::hypot(delta.x, delta.y);
                check(radius > 0);
                XY centre{at.x + delta.x, at.y + delta.y};
                const auto error = [&](XY c) {
                    return std::abs(std::hypot(end.x - c.x, end.y - c.y) - radius);
                };
                if (single) {
                    double best = std::numeric_limits<double>::infinity();
                    for (int i : {-1, 1}) for (int j : {-1, 1}) {
                        XY c{at.x + i * delta.x, at.y + j * delta.y};
                        const double cross = (at.x - c.x) * (end.y - c.y) - (at.y - c.y) * (end.x - c.x);
                        if ((mode == 2 ? -cross : cross) > 0 && error(c) < best) {
                            best = error(c);
                            centre = c;
                        }
                    }
                    check(std::isfinite(best));
                }
                check(error(centre) < std::max(1e-5, 2 * f.unit * std::pow(10., -f.fraction)));
                if (at.x == end.x && at.y == end.y) {
                    sketch.addCircle(centre.x, centre.y, radius);
                } else {
                    const XY a = mode == 2 ? end : at, b = mode == 2 ? at : end;
                    sketch.addArc(centre.x, centre.y, a.x, a.y, b.x, b.y);
                }
            }
            ++drawn;
        }
        at = end;
    }
    check(drawn > 0);
}

void holes(sketch::Sketch& sketch, const QString& data) {
    Format f;
    XY at;
    QMap<int, double> tools;
    int tool = 0;
    const QRegularExpression digits(R"(FILE_FORMAT\s*=\s*(\d):(\d))");
    const QRegularExpression mask(R"((0+)\.(0+))");
    const QRegularExpression number(R"(^T(\d+))");
    const QRegularExpression diameter(R"(C([0-9.]+))");
    for (auto line : data.toUpper().split('\n')) {
        line = line.trimmed();
        if (auto m = digits.match(line); m.hasMatch()) {
            f.whole = m.captured(1).toInt();
            f.fraction = m.captured(2).toInt();
        }
        line = line.section(';', 0, 0).simplified().remove(' ');
        if (line == "M30") break;
        if (line.startsWith("METRIC") || line.startsWith("INCH") || line == "M71" || line == "M72") {
            const bool inch = line.startsWith("INCH") || line == "M72";
            f.unit = inch ? 25.4 : 1;
            // Drill LZ means leading zeroes are present.
            f.omitTrailing = line.contains(",LZ");
            if (auto m = mask.match(line); m.hasMatch()) {
                f.whole = int(m.capturedLength(1));
                f.fraction = int(m.capturedLength(2));
            } else if (!f.fraction) {
                f.whole = inch ? 2 : 3;
                f.fraction = inch ? 4 : 3;
            }
        } else if (auto m = number.match(line); m.hasMatch()) {
            tool = m.captured(1).toInt();
            if (auto d = diameter.match(line); d.hasMatch()) {
                const double size = d.captured(1).toDouble() * f.unit;
                check(size > 0);
                tools[tool] = size;
            }
        } else if (line.startsWith('X') || line.startsWith('Y') || line.startsWith("G05X")) {
            check(tools.contains(tool) && !line.contains("G85"));
            at = coordinates(line, f, at);
            sketch.addCircle(at.x, at.y, tools[tool] / 2);
        } else {
            check(line != "G91" && line != "ICI,ON" && !line.startsWith('R') &&
                  !line.contains('X') && !line.contains('Y'));
        }
    }
}

} // namespace

QString boardLayer(const QString& file) {
    const QRegularExpression attr(R"(TF\.FileFunction,([^*%]+))", QRegularExpression::CaseInsensitiveOption);
    return attr.match(read(file)).captured(1);
}

sketch::Sketch readBoard(const QString& outline, const QString& drills) {
    sketch::Sketch sketch;
    profile(sketch, read(outline));
    if (!drills.isEmpty()) holes(sketch, read(drills));
    return sketch;
}

QUuid insertBoard(PartModel& model, sketch::Sketch outline) {
    auto& s = model.sketches.emplace_back();
    s.sketch = std::move(outline);
    s.name = QStringLiteral("Sketch%1").arg(++model.sketchCount);
    s.planeName = QStringLiteral("Front Plane");
    s.plane = standardPlane(0);
    Feature entry;
    entry.id = s.id;
    entry.type = FeatureType::Sketch;
    if (model.rollback >= 0 && model.rollback <= int(model.features.size())) {
        model.features.insert(model.features.begin() + model.rollback, entry);
        ++model.rollback;
    } else {
        model.features.push_back(entry);
    }
    return s.id;
}

} // namespace bl::doc
