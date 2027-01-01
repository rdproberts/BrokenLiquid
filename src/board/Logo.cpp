// Logos: the closed lines of a drawing, or the edge of what is dark in a picture. See readLogo() in Marks.h.

#include "board/Marks.h"
#include "planar/BoxIndex.h"
#include "sketch/Dxf.h"
#include "sketch/Operations.h"
#include "sketch/Svg.h"

#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QObject>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace bl::board {
namespace {

using planar::Area;
using planar::Bounds;
using planar::Ring;

[[noreturn]] void reject(const QString& why) { throw std::invalid_argument(why.toStdString()); }

double lengthOf(Point way) { return std::hypot(double(way.x), double(way.y)); }

std::vector<Ring> drawn(QFile& file, bool svg) {
    sketch::Sketch s;
    const std::string bytes = file.readAll().toStdString();
    if (const std::string why = svg ? sketch::addSvg(s, bytes).error : sketch::addDxf(s, bytes).error; !why.empty()) {
        reject(QString::fromStdString(why));
    }
    const auto found = sketch::findRegions(s);
    if (!found.openEnds.empty()) reject(QObject::tr("The logo has lines that do not close. Close them in the program it was drawn with."));
    std::vector<Ring> rings;
    for (const auto& region : found.regions) {
        Ring& ring = rings.emplace_back();
        for (const auto& edge : region.outer.pieces) {
            const auto* curve = s.curve(edge.curve);
            const int count = curve->type == sketch::CurveType::Line ? 1 : 128;
            for (int i = 0; i < count; ++i) {
                const auto p = sketch::pointAt(s, *curve, edge.t0 + (edge.t1 - edge.t0) * i / count);
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || std::max(std::abs(p.x), std::abs(p.y)) > 999.0) {
                    reject(QObject::tr("The logo is drawn further than a metre from the origin of its file."));
                }
                ring.push_back({planar::fromMm(p.x), planar::fromMm(p.y)});
            }
        }
    }
    return rings;
}

double areaOf(const Ring& ring) { // whichever way it goes round
    double twice = 0.0;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const Point a = ring[i] - ring[0], b = ring[(i + 1) % ring.size()] - ring[0];
        twice += double(a.x) * double(b.y) - double(a.y) * double(b.x);
    }
    return std::abs(twice) / 2.0;
}

// --- pictures ----------------------------------------------------------------------------------------------------

constexpr Length kPixel = 100'000; // as large as a pixel is made at first
constexpr int kSmall = 64;         // pixels: a picture smaller than that means each of its squares

class Picture {
public:
    explicit Picture(const QImage& image) : m_grey(image.size(), QImage::Format_Grayscale8) {
        QImage paper(image.size(), QImage::Format_RGB32);
        paper.fill(Qt::white);
        QPainter(&paper).drawImage(0, 0, image);
        m_grey = paper.convertToFormat(QImage::Format_Grayscale8);
    }
    int width() const { return m_grey.width(); }
    int height() const { return m_grey.height(); }
    double dark(int x, int y) const { // from 0 to 255; there is white paper all round
        return x < 0 || y < 0 || x >= width() || y >= height() ? 0.0 : 255.0 - m_grey.constScanLine(y)[x];
    }
    bool isDark(int x, int y) const { return dark(x, y) > kHalf; }

    static constexpr double kHalf = 127.5;

private:
    QImage m_grey;
};

std::vector<Ring> squaresOf(const Picture& picture) {
    std::vector<Area> rows;
    for (int y = 0; y < picture.height(); ++y) {
        int start = -1;
        for (int x = 0; x <= picture.width(); ++x) {
            if (picture.isDark(x, y)) {
                if (start < 0) start = x;
            } else if (start >= 0) {
                rows.push_back(Area::rectangle({start * kPixel, -(y + 1) * kPixel}, {x * kPixel, -y * kPixel}));
                start = -1;
            }
        }
    }
    return Area::join(rows).rings();
}

// Between the middles of a dark and a light pixel the edge is where it would be half dark. So lines at any angle come out
// straight, and the smooth edges of a good picture where they are meant.
std::vector<Ring> edgesOf(const Picture& picture) {
    std::vector<Point> points;
    std::vector<std::array<int, 2>> next; // the two beside each of them
    const auto crossing = [&](int x0, int y0, int x1, int y1) {
        const double a = picture.dark(x0, y0), b = picture.dark(x1, y1);
        if ((a > Picture::kHalf) == (b > Picture::kHalf)) return -1;
        const double t = (Picture::kHalf - a) / (b - a);
        points.push_back({std::llround((x0 + 0.5 + (x1 - x0) * t) * kPixel), -std::llround((y0 + 0.5 + (y1 - y0) * t) * kPixel)});
        next.push_back({-1, -1});
        return static_cast<int>(points.size()) - 1;
    };
    const auto join = [&](int a, int b) {
        (next[a][0] < 0 ? next[a][0] : next[a][1]) = b;
        (next[b][0] < 0 ? next[b][0] : next[b][1]) = a;
    };
    std::vector<int> above(static_cast<std::size_t>(picture.width()) + 1, -1), below(above);
    for (int y = -1; y < picture.height(); ++y) {
        int left = -1;
        for (int x = -1; x < picture.width(); ++x) {
            const auto column = static_cast<std::size_t>(x + 1);
            const int top = above[column], bottom = below[column] = crossing(x, y + 1, x + 1, y + 1), right = crossing(x + 1, y, x + 1, y + 1);
            std::array<int, 4> all{top, right, bottom, left};
            if (const auto count = std::ranges::count_if(all, [](int i) { return i >= 0; }); count == 4) {
                // Two dark pixels that touch at a corner hang together if it is rather dark there.
                const double mean = (picture.dark(x, y) + picture.dark(x + 1, y) + picture.dark(x, y + 1) + picture.dark(x + 1, y + 1)) / 4.0;
                if (picture.isDark(x, y) == (mean > Picture::kHalf)) {
                    join(top, right), join(bottom, left);
                } else {
                    join(top, left), join(bottom, right);
                }
            } else if (count == 2) {
                std::ranges::sort(all);
                join(all[2], all[3]);
            }
            left = right;
        }
        std::swap(above, below);
        if (points.size() > 2'000'000) reject(QObject::tr("This picture has too many details for a logo."));
    }
    std::vector<Ring> rings;
    std::vector<bool> done(points.size());
    for (int first = 0; first < static_cast<int>(points.size()); ++first) {
        if (done[first]) continue;
        Ring ring;
        for (int at = first, before = next[first][1]; !done[at];) {
            done[at] = true;
            ring.push_back(points[at]);
            const int to = next[at][0] == before ? next[at][1] : next[at][0];
            before = at;
            at = to;
        }
        if (areaOf(ring) > 1.5 * kPixel * kPixel) rings.push_back(std::move(ring)); // less is dust
    }
    return rings;
}

// --- shapes ------------------------------------------------------------------------------------------------------

// The same ring with as few corners as it takes to be nowhere further off than that.
Ring thinned(const Ring& ring, double tolerance) {
    const auto n = ring.size();
    if (n < 5) return ring;
    const auto furthest = [&](Point from) { return static_cast<std::size_t>(std::ranges::max_element(ring, {}, [&](Point p) { return lengthOf(p - from); }) - ring.begin()); };
    const std::size_t a = furthest(ring[0]), b = furthest(ring[a]); // two that are corners for certain
    std::vector<bool> kept(n);
    kept[a] = kept[b] = true;
    std::vector<std::pair<std::size_t, std::size_t>> work{{std::min(a, b), std::max(a, b)}, {std::max(a, b), std::min(a, b) + n}};
    while (!work.empty()) {
        const auto [from, to] = work.back();
        work.pop_back();
        const Point start = ring[from % n], way = ring[to % n] - start;
        const double length = std::max(lengthOf(way), 1.0);
        double most = tolerance;
        std::size_t corner = 0;
        for (std::size_t i = from + 1; i < to; ++i) {
            const Point p = ring[i % n] - start;
            if (const double off = std::abs(double(way.x) * double(p.y) - double(way.y) * double(p.x)) / length; off > most) most = off, corner = i;
        }
        if (corner != 0) {
            kept[corner % n] = true;
            work.emplace_back(from, corner);
            work.emplace_back(corner, to);
        }
    }
    Ring out;
    for (std::size_t i = 0; i < n; ++i) {
        if (kept[i]) out.push_back(ring[i]);
    }
    const double before = areaOf(ring); // what is hardly larger than that would lose its shape
    return std::abs(areaOf(out) - before) > 0.05 * before ? ring : out;
}

// About how wide its thinnest line is: from places all along the edge straight across to the other side, where that runs the same
// way. Points and corners are no lines.
Length thinnestOf(const Area& ink) {
    struct Side {
        Point from, way;
        double length;
    };
    std::vector<Side> sides;
    planar::BoxIndex index;
    for (const Ring& ring : ink.rings()) {
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const Point a = ring[i], b = ring[(i + 1) % ring.size()];
            Bounds box;
            box.add(a), box.add(b);
            index.put(static_cast<int>(sides.size()), box);
            sides.push_back({a, b - a, std::max(1.0, lengthOf(b - a))});
        }
    }
    const Bounds whole = ink.bounds();
    const double most = double(std::min(whole.high.x - whole.low.x, whole.high.y - whole.low.y)), step = std::max(most / 200.0, 1000.0);
    const auto cross = [](double ax, double ay, double bx, double by) { return ax * by - ay * bx; };
    static const double kSameWay = std::cos(10.0 * std::numbers::pi / 180.0);
    std::vector<std::pair<double, double>> across; // how wide, and along how much of the edge
    for (std::size_t i = 0; i < sides.size(); ++i) {
        const Side& side = sides[i];
        const double nx = -double(side.way.y) / side.length, ny = double(side.way.x) / side.length; // what is printed is on the left
        const int count = std::clamp(static_cast<int>(std::ceil(side.length / step)), 1, 200);
        for (int k = 0; k < count; ++k) {
            const double px = double(side.from.x) + double(side.way.x) * (k + 0.5) / count, py = double(side.from.y) + double(side.way.y) * (k + 0.5) / count;
            for (double reach = step;; reach *= 4.0) {
                Bounds box;
                box.add({std::llround(px), std::llround(py)});
                box.add({std::llround(px + nx * reach), std::llround(py + ny * reach)});
                double nearest = std::numeric_limits<double>::infinity();
                std::size_t other = i;
                for (const int j : index.meeting(box)) {
                    const Side& there = sides[static_cast<std::size_t>(j)];
                    const double ex = double(there.way.x), ey = double(there.way.y), det = cross(nx, ny, ex, ey);
                    if (static_cast<std::size_t>(j) == i || std::abs(det) < 1e-9 * there.length) continue;
                    const double qx = double(there.from.x) - px, qy = double(there.from.y) - py, away = cross(qx, qy, ex, ey) / det, at = cross(qx, qy, nx, ny) / det;
                    if (at >= 0.0 && at <= 1.0 && away > 1.0 && away < nearest) nearest = away, other = static_cast<std::size_t>(j);
                }
                if (nearest <= reach) {
                    const double turn = (nx * -double(sides[other].way.y) + ny * double(sides[other].way.x)) / sides[other].length;
                    if (turn < -kSameWay) across.emplace_back(nearest, side.length / count);
                    break;
                }
                if (reach >= most) break;
            }
        }
    }
    // The first width that the edge has for at least as long as it is wide.
    std::ranges::sort(across);
    double along = 0.0, sum = 0.0;
    for (std::size_t from = 0, to = 0; from < across.size(); ++from) {
        for (; to < across.size() && across[to].first <= 1.25 * across[from].first; ++to) along += across[to].second, sum += across[to].first * across[to].second;
        if (along >= 2.0 * across[from].first) return std::max<Length>(1, std::llround(sum / along));
        along -= across[from].second, sum -= across[from].first * across[from].second;
    }
    return std::llround(most);
}

} // namespace

Logo readLogo(const QString& file, Layer layer, Point at, Length width, double angle, Length minimum) {
    if (width < 2 || width > kBoardLimit || !std::isfinite(angle) || minimum < 0) reject(QObject::tr("A logo needs a width and an angle."));
    QFile input(file);
    if (!input.open(QIODevice::ReadOnly)) reject(QObject::tr("The file cannot be opened: %1").arg(input.errorString()));
    if (input.size() > 32 * 1024 * 1024) reject(QObject::tr("The file is larger than 32 MB. That is too much for a logo."));
    const QString suffix = QFileInfo(file).suffix().toLower();
    std::vector<Ring> rings;
    double tolerance = 0.0; // of what is made of it, in the size of the file
    if (suffix == QLatin1String("svg") || suffix == QLatin1String("dxf")) {
        rings = drawn(input, suffix == QLatin1String("svg"));
    } else {
        QImageReader reader(&input);
        reader.setAutoTransform(true);
        const QSize size = reader.size();
        if (size.width() > 4096 || size.height() > 4096) reject(QObject::tr("The picture is larger than 4096 by 4096 pixels."));
        const QImage image = reader.read();
        if (image.isNull()) reject(QObject::tr("This is no picture or drawing that can be read: %1").arg(reader.errorString()));
        const Picture picture(image);
        const bool isSmall = std::max(picture.width(), picture.height()) < kSmall;
        rings = isSmall ? squaresOf(picture) : edgesOf(picture);
        tolerance = isSmall ? 0.0 : kPixel / 2.0;
    }
    const Bounds box = Area::clean(rings).bounds();
    if (box.empty() || box.high.x == box.low.x) reject(QObject::tr("There is no closed shape in the file, and nothing dark on a light ground."));
    const Point span = box.high - box.low, middle{(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2};
    const double scale = double(width) / double(span.x);
    if (scale * double(span.y) > double(kBoardLimit)) reject(QObject::tr("The logo would be too high. Make it less wide."));
    tolerance = std::max(tolerance, 2000.0 / scale);
    std::size_t corners = 0;
    for (Ring& ring : rings) {
        ring = thinned(ring, tolerance);
        corners += ring.size();
        for (Point& p : ring) {
            const Point v = p - middle;
            p = at + planar::turned({std::llround(double(v.x) * scale * (layer.bottom ? -1 : 1)), std::llround(double(v.y) * scale)}, angle);
            if (std::abs(p.x) > kBoardLimit || std::abs(p.y) > kBoardLimit) reject(QObject::tr("The logo would lie outside the space of the board."));
        }
    }
    if (corners > 50'000) reject(QObject::tr("This picture has too many details for a logo."));
    std::vector<FormLoop> loops;
    const Area clean = Area::clean(rings);
    for (const Ring& ring : clean.rings()) loops.emplace_back().ring = ring;
    // In rows to and fro, so that the next one is never far: the outline goes there and back.
    const Length row = std::max<Length>(1, std::llround(double(width) / std::sqrt(double(std::max<std::size_t>(loops.size(), 1)))));
    std::ranges::sort(loops, {}, [&](const FormLoop& loop) {
        const Point p = loop.ring.front();
        const Length number = (p.y + kBoardLimit) / row;
        return std::pair(number, number % 2 == 0 ? p.x : -p.x);
    });

    Logo result;
    result.print = {layer, PrintArea{oneOutline(loops)}};
    const Area ink = areaOf(result.print);
    if (ink.empty()) reject(QObject::tr("The logo is too small."));
    result.thinnest = thinnestOf(ink);
    if (result.thinnest + 1000 < minimum) {
        result.warning = QObject::tr("The thinnest line of the logo is about %1 mm wide. The board asks for %2 mm here: make the logo larger.")
                             .arg(planar::toMm(result.thinnest), 0, 'f', 3)
                             .arg(planar::toMm(minimum));
    }
    return result;
}

} // namespace bl::board
