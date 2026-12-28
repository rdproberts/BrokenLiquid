#include "board/Scene.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <tuple>

namespace bl::board {
namespace {

constexpr double kTurn = 2.0 * std::numbers::pi;

struct V { // seen from the place that is asked for: few enough digits for doubles
    double x, y;
};
V from(Point at, Point p) { return {static_cast<double>(p.x - at.x), static_cast<double>(p.y - at.y)}; }

double toPiece(V a, V b) { // from (0, 0)
    const double x = b.x - a.x, y = b.y - a.y, squared = x * x + y * y;
    const double t = squared > 0.0 ? std::clamp(-(a.x * x + a.y * y) / squared, 0.0, 1.0) : 0.0;
    return std::hypot(a.x + t * x, a.y + t * y);
}

double distance(const Stroke& s, Point at) { return std::max(0.0, toPiece(from(at, s.from), from(at, s.to)) - 0.5 * static_cast<double>(s.width)); }

Point endOf(const Bend& b) {
    const V way = from(b.centre, b.start);
    const double c = std::cos(b.sweep), s = std::sin(b.sweep);
    return b.centre + Point{std::llround(way.x * c - way.y * s), std::llround(way.x * s + way.y * c)};
}
bool passes(const Bend& b, V way) { // whether the arc goes through this direction from its centre
    if (std::abs(b.sweep) >= kTurn) {
        return true;
    }
    const V start = from(b.centre, b.start);
    const double sense = b.sweep < 0.0 ? -1.0 : 1.0;
    double angle = sense * std::atan2(start.x * way.y - start.y * way.x, start.x * way.x + start.y * way.y);
    if (angle < 0.0) {
        angle += kTurn;
    }
    return angle <= std::abs(b.sweep);
}
double distance(const Bend& b, Point at) {
    const V way = from(b.centre, at), start = from(b.centre, b.start);
    const V one = from(at, b.start), other = from(at, endOf(b));
    const double nearest = passes(b, way) ? std::abs(std::hypot(way.x, way.y) - std::hypot(start.x, start.y))
                                          : std::min(std::hypot(one.x, one.y), std::hypot(other.x, other.y));
    return std::max(0.0, nearest - 0.5 * static_cast<double>(b.width));
}

double distance(const Rounded& r, Point at) {
    const V way = from(r.centre, at);
    const double c = std::cos(r.angle), s = std::sin(r.angle), corner = static_cast<double>(r.corner);
    const double x = std::abs(way.x * c + way.y * s) - 0.5 * static_cast<double>(r.size.x) + corner;
    const double y = std::abs(way.y * c - way.x * s) - 0.5 * static_cast<double>(r.size.y) + corner;
    return std::max(0.0, std::hypot(std::max(x, 0.0), std::max(y, 0.0)) + std::min(std::max(x, y), 0.0) - corner);
}

double distance(const Filled& f, Point at) {
    bool in = false;
    double nearest = std::numeric_limits<double>::max();
    for (const auto& ring : f.rings) {
        for (size_t i = 0, k = ring.size() - 1; i < ring.size(); k = i++) {
            const V a = from(at, ring[i]), b = from(at, ring[k]);
            if ((a.y > 0.0) != (b.y > 0.0)) {
                in ^= a.x + (b.x - a.x) * (-a.y / (b.y - a.y)) > 0.0;
            }
            nearest = std::min(nearest, toPiece(a, b));
        }
    }
    return in ? 0.0 : nearest;
}

Bounds grown(Bounds b, Length by) {
    b.low = b.low - Point{by, by};
    b.high = b.high + Point{by, by};
    return b;
}

double sizeOf(const Figure& figure) {
    const auto disc = [](Length width) { return 0.25 * std::numbers::pi * static_cast<double>(width) * static_cast<double>(width); };
    if (const auto* s = std::get_if<Stroke>(&figure)) {
        const V way = from(s->from, s->to);
        return std::hypot(way.x, way.y) * static_cast<double>(s->width) + disc(s->width);
    }
    if (const auto* b = std::get_if<Bend>(&figure)) {
        const V way = from(b->centre, b->start);
        return std::hypot(way.x, way.y) * std::abs(b->sweep) * static_cast<double>(b->width) + disc(b->width);
    }
    if (const auto* r = std::get_if<Rounded>(&figure)) {
        return static_cast<double>(r->size.x) * static_cast<double>(r->size.y);
    }
    double sum = 0.0;
    for (const auto& ring : std::get<Filled>(figure).rings) {
        double twice = 0.0;
        for (size_t i = 0; i < ring.size(); ++i) {
            const V a = from(ring[0], ring[i]), b = from(ring[0], ring[(i + 1) % ring.size()]);
            twice += a.x * b.y - a.y * b.x;
        }
        sum = std::max(sum, 0.5 * std::abs(twice)); // the ring round the others
    }
    return sum;
}

void check(const Shape& shape) {
    if (const auto* f = std::get_if<Filled>(&shape.figure)) {
        if (f->rings.empty() || std::ranges::any_of(f->rings, [](const auto& ring) { return ring.empty(); })) {
            throw std::invalid_argument("An area of the board view has no corners.");
        }
    } else if (const auto* b = std::get_if<Bend>(&shape.figure); b && !std::isfinite(b->sweep)) {
        throw std::invalid_argument("An arc of the board view has no angle.");
    } else if (const auto* r = std::get_if<Rounded>(&shape.figure); r && !std::isfinite(r->angle)) {
        throw std::invalid_argument("A box of the board view has no angle.");
    }
}

QColor mixed(QColor base, const QColor& over) {
    const float a = over.alphaF();
    return QColor::fromRgbF(base.redF() + a * (over.redF() - base.redF()), base.greenF() + a * (over.greenF() - base.greenF()),
                            base.blueF() + a * (over.blueF() - base.blueF()));
}

} // namespace

double distanceTo(const Figure& figure, Point at) {
    return std::visit([&](const auto& f) { return distance(f, at); }, figure);
}

Bounds boundsOf(const Figure& figure) {
    Bounds box;
    if (const auto* s = std::get_if<Stroke>(&figure)) {
        box.add(s->from);
        box.add(s->to);
        return grown(box, (s->width + 1) / 2);
    }
    if (const auto* b = std::get_if<Bend>(&figure)) {
        box.add(b->start);
        box.add(endOf(*b));
        const V way = from(b->centre, b->start);
        const auto r = static_cast<Length>(std::ceil(std::hypot(way.x, way.y)));
        for (const Point p : {Point{r, 0}, Point{0, r}, Point{-r, 0}, Point{0, -r}}) {
            if (passes(*b, from({}, p))) {
                box.add(b->centre + p);
            }
        }
        return grown(box, (b->width + 1) / 2 + 1);
    }
    if (const auto* r = std::get_if<Rounded>(&figure)) {
        const double c = std::abs(std::cos(r->angle)), s = std::abs(std::sin(r->angle)), corner = static_cast<double>(r->corner);
        const double x = 0.5 * static_cast<double>(r->size.x) - corner, y = 0.5 * static_cast<double>(r->size.y) - corner;
        const Point half{static_cast<Length>(std::ceil(x * c + y * s + corner - 1e-3)), static_cast<Length>(std::ceil(x * s + y * c + corner - 1e-3))};
        return {r->centre - half, r->centre + half};
    }
    for (const auto& ring : std::get<Filled>(figure).rings) {
        for (const Point p : ring) {
            box.add(p);
        }
    }
    return box;
}

// --- how it is shown -----------------------------------------------------------------------------------

QColor Look::marked(QColor layer, int marks) const {
    for (const auto& [mark, colour] : {std::pair(Mark::Lit, &lit), std::pair(Mark::Pointed, &pointed), std::pair(Mark::Selected, &selected)}) {
        if (marks & mark) {
            layer = mixed(layer, *colour);
        }
    }
    return layer;
}

std::vector<int> Look::frontToBack() const {
    std::vector<int> above, between, below;
    for (const LayerLook& l : layers) {
        if (l.visible && l.opacity > 0.0) {
            (l.place == LayerLook::Place::Above ? above : l.place == LayerLook::Place::Below ? below : between).push_back(l.layer);
        }
    }
    if (fromBelow) {
        std::ranges::reverse(between);
    }
    if (active) {
        std::ranges::stable_partition(between, [&](int layer) { return layer == *active; });
    }
    above.insert(above.end(), between.begin(), between.end());
    above.insert(above.end(), below.begin(), below.end());
    return above;
}

std::vector<LayerPaint> Scene::backToFront(const Look& look) const {
    std::vector<LayerPaint> out;
    for (const int layer : look.frontToBack()) {
        const auto& l = *std::ranges::find(look.layers, layer, &LayerLook::layer);
        double opacity = std::min(l.opacity, 1.0) * l.colour.alphaF();
        if (l.place == LayerLook::Place::Between) {
            opacity *= (look.active && layer != *look.active ? look.others : 1.0) * (anyLit() ? look.unlit : 1.0);
        }
        out.push_back({layer, QColor(l.colour.red(), l.colour.green(), l.colour.blue()), opacity});
    }
    std::ranges::reverse(out);
    return out;
}

// --- the scene ----------------------------------------------------------------------------------------

Scene::Scene() {
    static std::atomic<std::uint64_t> made = 0;
    m_serial = ++made;
}

int Scene::marksOf(int number) const {
    const Shape& s = shape(number);
    int marks = 0;
    for (size_t i = 0; i < m_marked.size(); ++i) {
        const auto& ids = m_marked[i];
        if (!ids.isEmpty() && ((!s.id.isNull() && ids.contains(s.id)) || (!s.group.isNull() && ids.contains(s.group)))) {
            marks |= 1 << i;
        }
    }
    return marks;
}

void Scene::setMarks(int number) {
    const Kept& kept = *m_shapes[static_cast<size_t>(number)];
    DisplayList& list = m_lists.at(kept.shape.layer);
    const int marks = marksOf(number);
    for (size_t i = 0; i < kept.count; ++i) {
        list.mark(kept.first + i, marks);
    }
}

// Gives the shape's instances a place in the list of its layer.
void Scene::show(int number) {
    Kept& kept = *m_shapes[static_cast<size_t>(number)];
    m_made.clear();
    if (const auto* s = std::get_if<Stroke>(&kept.shape.figure)) {
        m_made.push_back(Instance::line(s->from, s->to, s->width));
    } else if (const auto* b = std::get_if<Bend>(&kept.shape.figure)) {
        m_made.push_back(b->centre == b->start ? Instance::disc(b->centre, b->width) : Instance::arc(b->centre, b->start, b->sweep, b->width));
    } else if (const auto* r = std::get_if<Rounded>(&kept.shape.figure)) {
        m_made.push_back(Instance::box(r->centre, r->size, r->corner, r->angle));
    } else {
        fill(m_made, std::get<Filled>(kept.shape.figure).rings);
    }
    DisplayList& list = m_lists[kept.shape.layer];
    Places& places = m_places[kept.shape.layer];
    kept.count = m_made.size();
    const auto room = places.free.lower_bound(kept.count);
    if (kept.count == 0) {
        kept.first = 0;
    } else if (room == places.free.end()) {
        kept.first = list.items().size();
        for (const Instance& item : m_made) {
            list.add(item);
        }
    } else {
        const size_t had = room->first;
        kept.first = room->second.back();
        room->second.pop_back();
        if (room->second.empty()) {
            places.free.erase(room);
        }
        if (had > kept.count) {
            places.free[had - kept.count].push_back(kept.first + kept.count);
        }
        places.count -= kept.count;
        for (size_t i = 0; i < kept.count; ++i) {
            list.replace(kept.first + i, m_made[i]);
        }
    }
    setMarks(number);
}

void Scene::hide(int number) {
    const Kept& kept = *m_shapes[static_cast<size_t>(number)];
    if (kept.count == 0) {
        return;
    }
    DisplayList& list = m_lists.at(kept.shape.layer);
    for (size_t i = 0; i < kept.count; ++i) {
        list.replace(kept.first + i, Instance::nothing());
    }
    Places& places = m_places[kept.shape.layer];
    places.free[kept.count].push_back(kept.first);
    places.count += kept.count;
}

// Makes the list of a layer again when more of it is empty than used.
void Scene::tidy(int layer) {
    DisplayList& list = m_lists.at(layer);
    Places& places = m_places[layer];
    if (places.count < 1024 || 2 * places.count < list.items().size()) {
        return;
    }
    list.clear();
    places = {};
    for (size_t i = 0; i < m_shapes.size(); ++i) {
        if (m_shapes[i] && m_shapes[i]->shape.layer == layer) {
            show(static_cast<int>(i));
        }
    }
}

void Scene::join(int number) {
    const Shape& s = shape(number);
    if (!s.id.isNull()) {
        m_byId[s.id].push_back(number);
    }
    if (!s.group.isNull()) {
        m_byGroup[s.group].push_back(number);
    }
}

void Scene::leave(int number) {
    const Shape& s = shape(number);
    for (const auto& [map, id] : {std::pair(&m_byId, s.id), std::pair(&m_byGroup, s.group)}) {
        if (const auto found = map->find(id); !id.isNull() && found != map->end()) {
            std::erase(*found, number);
            if (found->empty()) {
                map->erase(found);
            }
        }
    }
}

int Scene::add(Shape shape) {
    check(shape);
    const Bounds box = boundsOf(shape.figure);
    const int number = m_free.empty() ? static_cast<int>(m_shapes.size()) : m_free.back();
    m_index.put(number, box); // refuses what is too far out
    if (m_free.empty()) {
        m_shapes.emplace_back();
    } else {
        m_free.pop_back();
    }
    const double size = sizeOf(shape.figure);
    m_shapes[static_cast<size_t>(number)] = Kept{std::move(shape), size};
    try {
        show(number); // refuses sizes that make no sense
    } catch (...) {
        m_index.remove(number);
        m_shapes[static_cast<size_t>(number)].reset();
        m_free.push_back(number);
        throw;
    }
    join(number);
    ++m_count;
    return number;
}

void Scene::replace(int number, Shape shape) {
    check(shape);
    Kept& kept = m_shapes.at(static_cast<size_t>(number)).value();
    Kept before = kept;
    m_index.put(number, boundsOf(shape.figure));
    const double size = sizeOf(shape.figure);
    hide(number);
    leave(number);
    kept = Kept{std::move(shape), size};
    try {
        show(number); // most often in the place that has just come free
    } catch (...) {
        kept = std::move(before);
        m_index.put(number, boundsOf(kept.shape.figure));
        show(number);
        join(number);
        throw;
    }
    join(number);
    tidy(before.shape.layer);
}

void Scene::remove(int number) {
    const int layer = m_shapes.at(static_cast<size_t>(number)).value().shape.layer;
    hide(number);
    leave(number);
    m_index.remove(number);
    m_shapes[static_cast<size_t>(number)].reset();
    m_free.push_back(number);
    --m_count;
    tidy(layer);
}

void Scene::clear() {
    m_shapes.clear();
    m_free.clear();
    m_count = 0;
    m_byId.clear();
    m_byGroup.clear();
    m_index.clear();
    m_places.clear();
    for (auto& [layer, list] : m_lists) {
        list.clear();
    }
}

std::vector<int> Scene::of(const QUuid& id) const {
    std::vector<int> out = m_byId.value(id);
    const std::vector<int> group = m_byGroup.value(id);
    out.insert(out.end(), group.begin(), group.end());
    return out;
}

Bounds Scene::bounds() const {
    Bounds box;
    for (const auto& kept : m_shapes) {
        if (kept) {
            const Bounds own = boundsOf(kept->shape.figure);
            box.add(own.low);
            box.add(own.high);
        }
    }
    return box;
}

void Scene::mark(Mark mark, const QSet<QUuid>& ids) {
    QSet<QUuid>& now = m_marked[static_cast<size_t>(std::countr_zero(static_cast<unsigned>(mark)))];
    if (now == ids) {
        return;
    }
    const QSet<QUuid> before = std::exchange(now, ids);
    const auto differ = [this](const QSet<QUuid>& some, const QSet<QUuid>& others) {
        for (const QUuid& id : some) {
            if (!others.contains(id)) {
                for (const auto* map : {&m_byId, &m_byGroup}) {
                    if (const auto found = map->constFind(id); found != map->cend()) {
                        for (const int number : *found) {
                            setMarks(number);
                        }
                    }
                }
            }
        }
    };
    differ(before, ids);
    differ(ids, before);
}

std::vector<int> Scene::at(Point place, Length reach, std::span<const int> frontToBack) const {
    struct Found {
        bool beside;
        double nearest; // the distance of those beside it; the rank of the layer of those under it
        double next;    // the other way round for those beside it; the size of those under it
        int number;
    };
    std::vector<Found> found;
    Bounds room;
    room.add(place);
    for (const int number : m_index.meeting(grown(room, reach))) {
        const Kept& kept = *m_shapes[static_cast<size_t>(number)];
        const auto layer = std::ranges::find(frontToBack, kept.shape.layer);
        if (kept.shape.id.isNull() || layer == frontToBack.end()) {
            continue;
        }
        const double far = distanceTo(kept.shape.figure, place), rank = static_cast<double>(layer - frontToBack.begin());
        if (far <= static_cast<double>(reach)) {
            found.push_back(far > 0.0 ? Found{true, far, rank, number} : Found{false, rank, kept.size, number});
        }
    }
    std::ranges::sort(found, {}, [](const Found& f) { return std::tuple(f.beside, f.nearest, f.next, f.number); });
    std::vector<int> out;
    for (const Found& f : found) {
        out.push_back(f.number);
    }
    return out;
}

std::vector<QUuid> Scene::inside(const Bounds& box, std::span<const int> layers) const {
    std::vector<QUuid> out;
    QSet<QUuid> asked;
    const auto seen = [&](int number) { return std::ranges::find(layers, shape(number).layer) != layers.end(); };
    const auto within = [&](int number) {
        const Bounds own = boundsOf(shape(number).figure);
        return box.contains(own.low) && box.contains(own.high);
    };
    for (const int number : m_index.meeting(box)) {
        const QUuid id = shape(number).id;
        if (id.isNull() || !seen(number) || asked.contains(id)) {
            continue;
        }
        asked.insert(id);
        const auto& all = *m_byId.constFind(id);
        if (std::ranges::all_of(all, [&](int own) { return !seen(own) || within(own); })) {
            out.push_back(id);
        }
    }
    return out;
}

} // namespace bl::board
