#include "board/read/BoardFile.h"
#include "board/read/Outline.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace bl::board::read {
namespace {

// Public format descriptions: Board File Format and S-Expression Format,
// especially Footprint, Graphical Items, Track and Zone. Select syntax by
// the fields present so that both dated versions and older modules work.
using E = Expression;
constexpr Length limit = 1'000'000'000'000; // arithmetic guard, one kilometre
constexpr size_t maxBytes = 128 * 1024 * 1024;

const E& arg(const E& group, size_t i = 0) {
    if (i >= group.children.size() || group.children[i].kind == E::List)
        throw Error(group.where, "Missing value in " + group.value + ".");
    return group.children[i];
}

bool has(const E& group, size_t i) {
    return i < group.children.size() && group.children[i].kind != E::List;
}

Length length(const E& n, double units = 1.0) {
    const double value = n.number() * units;
    if (std::abs(value) > planar::toMm(limit)) throw Error(n.where, "Length is too large.");
    return planar::fromMm(value);
}

Length positive(const E& n) {
    const auto d = length(n);
    if (d <= 0) throw Error(n.where, "Expected a positive length.");
    return d;
}

double angle(const E& n) {
    const double a = n.number();
    if (std::abs(a) > 360'000) throw Error(n.where, "Angle is too large.");
    return a;
}

Point xy(const E& e) { return {length(arg(e)), length(arg(e, 1))}; }
Placement placement(const E& e) { return {xy(e), has(e, 2) ? angle(arg(e, 2)) : 0}; }

Point rotated(Point p, double degrees) {
    const double a = degrees * std::numbers::pi / 180;
    return {std::llround(p.x * std::cos(a) - p.y * std::sin(a)),
            std::llround(p.x * std::sin(a) + p.y * std::cos(a))};
}

std::vector<std::string> words(const E& n) {
    std::vector<std::string> result;
    for (const auto& e : n.children) {
        if (e.kind != E::List) result.push_back(e.value);
    }
    return result;
}

// Words from the same descriptions that say how the other program works, checks, prints or
// numbers things. They are passed over without a word: a list of a thousand of them would hide
// the one drawing that is really missing.
bool harmless(std::string_view word) {
    static const std::unordered_set<std::string_view> words{
        // the file and its page
        "generator", "generator_version", "host", "paper", "page", "title_block", "setup", "embedded_fonts",
        "links", "no_connects", "area", "drawings", "tracks", "zones", "modules", "nets", "legacy_teardrops",
        // names, order and state
        "uuid", "tstamp", "tedit", "status", "locked", "unlocked", "free", "descr", "tags", "path", "sheetname",
        "sheetfile", "attr", "units", "component_classes", "autoplace_cost90", "autoplace_cost180", "priority",
        // looks
        "stroke", "width", "fill", "justify", "bold", "italic", "face", "line_spacing", "render_cache", "hatch",
        "opacity",
        // rules for checks, for filling areas again and for the mask
        "clearance", "solder_mask_margin", "solder_mask_min_width", "solder_paste_margin", "solder_paste_ratio",
        "solder_paste_margin_ratio", "zone_connect", "connect_pads", "min_thickness", "filled_areas_thickness",
        "thermal_width", "thermal_gap", "thermal_bridge_width", "thermal_bridge_angle", "die_length",
        "net_tie_pad_groups", "remove_unused_layers", "keep_end_layers", "zone_layer_connections", "teardrops",
        "tenting", "island"};
    return words.contains(word);
}

class Reader {
public:
    BoardFile read(const E& root, Length tolerance);
    Part part(const E& e);
    Curve curve(const E& e);

private:
    BoardFile board;
    std::vector<Curve> edges;
    std::unordered_set<const E*> handled, opaque;

    bool is(const E& e, std::string_view name) {
        if (e.kind != E::List || e.value != name) return false;
        handled.insert(&e);
        return true;
    }

    const E* find(const E& n, std::string_view name) {
        for (const auto& e : n.children) {
            if (is(e, name)) return &e;
        }
        return nullptr;
    }

    const E& need(const E& n, std::string_view name) {
        if (auto* e = find(n, name)) return *e;
        throw Error(n.where, "Missing " + std::string(name) + " in " + n.value + ".");
    }

    std::string field(const E& n, std::string_view name) {
        auto* e = find(n, name);
        return e ? arg(*e).value : std::string{};
    }

    std::string id(const E& n) {
        auto uuid = field(n, "uuid");
        return uuid.empty() ? field(n, "tstamp") : uuid;
    }

    void omissions(const E& n) {
        for (const auto& e : n.children) {
            if (e.kind != E::List || opaque.contains(&e)) continue;
            if (handled.contains(&e)) omissions(e);
            else if (!harmless(e.value)) ++board.skipped[e.value]; // one unsupported item, including its subtree
        }
    }

    std::vector<std::string> layers(const E& n) {
        if (auto* names = find(n, "layers")) return words(*names);
        if (auto* name = find(n, "layer")) return {arg(*name).value};
        return {};
    }

    Net net(const E& e) {
        const auto& first = arg(e);
        if (!has(e, 1) && first.kind != E::Number) return {{}, first.value};
        return {first.value, has(e, 1) ? arg(e, 1).value : std::string{}};
    }

    Net connection(const E& e) {
        Net result;
        if (auto* entry = find(e, "net")) result = net(*entry);
        if (auto* name = find(e, "net_name")) result.name = arg(*name).value;
        return result;
    }

    Polygon polygon(const E& e);
    void outline(const E& e, Placement place = {});
    Text text(const E& e);
    Pad pad(const E& e);
    Model model(const E& e);
    Zone zone(const E& e);
};

Curve Reader::curve(const E& e) {
    Curve result{xy(need(e, "start")), xy(need(e, "end")), {}, id(e), e.where};
    if (const auto* mid = find(e, "mid")) {
        result.mid = xy(*mid);
    } else if (auto* sweep = find(e, "angle")) {
        // Older arcs store the centre, the first point and the sweep in file axes.
        const auto centre = result.start, vector = result.end - centre;
        const double degrees = angle(arg(*sweep));
        result.start = result.end;
        result.mid = centre + rotated(vector, degrees / 2);
        result.end = centre + rotated(vector, degrees);
    } else if (e.value.ends_with("arc")) {
        throw Error(e.where, "Missing arc midpoint or sweep.");
    }
    return result;
}

Polygon Reader::polygon(const E& e) {
    Polygon poly{field(e, "layer")};
    const auto& pts = need(e, "pts");
    std::optional<Point> first, previous;
    const auto link = [&](Point p) {
        if (previous && *previous != p) poly.edges.push_back({*previous, p, {}, {}, e.where});
        if (!first) first = p;
        previous = p;
    };
    for (const auto& item : pts.children) {
        if (is(item, "xy")) link(xy(item));
        else if (is(item, "arc")) {
            auto arc = curve(item);
            link(arc.start);
            previous = arc.end;
            poly.edges.push_back(std::move(arc));
        }
    }
    if (!first) throw Error(e.where, "Missing polygon points.");
    link(*first);
    if (poly.edges.size() < 2) throw Error(e.where, "Too few polygon points.");
    return poly;
}

void Reader::outline(const E& e, Placement place) {
    if (field(e, "layer") != "Edge.Cuts") {
        ++board.skipped[e.value];
        opaque.insert(&e);
        return;
    }
    const auto first = edges.size();
    if (e.value.ends_with("_rect")) {
        const auto a = xy(need(e, "start")), b = xy(need(e, "end"));
        const Point c{b.x, a.y}, d{a.x, b.y};
        for (auto [p, q] : {std::pair{a, c}, {c, b}, {b, d}, {d, a}})
            edges.push_back({p, q, {}, {}, e.where});
    } else if (e.value.ends_with("_circle")) {
        const auto c = xy(need(e, "center")), p = xy(need(e, "end"));
        const Point r = p - c, v{-r.y, r.x};
        edges.push_back({p, c - r, c + v, {}, e.where});
        edges.push_back({c - r, p, c - v, {}, e.where});
    } else if (e.value.ends_with("_poly")) {
        auto poly = polygon(e);
        edges.insert(edges.end(), poly.edges.begin(), poly.edges.end());
    } else {
        edges.push_back(curve(e));
    }
    const auto key = id(e);
    const auto absolute = [&](Point p) { return place.at + rotated(p, -place.angle); };
    for (auto i = first; i < edges.size(); ++i) {
        auto& edge = edges[i];
        edge.start = absolute(edge.start);
        edge.end = absolute(edge.end);
        if (edge.mid) edge.mid = absolute(*edge.mid);
        if (edge.id.empty()) edge.id = key;
    }
}

Text Reader::text(const E& e) {
    Text result;
    result.id = id(e);
    result.layer = field(e, "layer");
    if (e.value == "fp_text" || e.value == "property") {
        result.role = arg(e).value;
        result.value = arg(e, 1).value;
    } else {
        result.value = arg(e, has(e, 1) && arg(e).value == "locked" ? 1 : 0).value;
    }
    if (auto* at = find(e, "at")) result.place = placement(*at);
    else if (auto* start = find(e, "start")) result.place.at = xy(*start);
    if (auto* hide = find(e, "hide")) result.hidden = !has(*hide, 0) || arg(*hide).value != "no";
    for (const auto& token : e.children) {
        if (token.kind == E::Word && token.value == "hide") result.hidden = true;
    }
    if (auto* effects = find(e, "effects")) {
        if (auto* font = find(*effects, "font")) {
            if (auto* size = find(*font, "size")) result.size = xy(*size);
            if (auto* width = find(*font, "thickness")) result.width = length(arg(*width));
        }
    }
    return result;
}

Pad Reader::pad(const E& e) {
    Pad p;
    p.id = id(e);
    p.number = arg(e).value;
    p.type = arg(e, 1).value;
    p.shape = arg(e, 2).value;
    p.place = placement(need(e, "at"));
    p.size = xy(need(e, "size"));
    if (p.size.x <= 0 || p.size.y <= 0) throw Error(e.where, "Check the pad dimensions.");
    if (auto* delta = find(e, "rect_delta")) p.rectDelta = xy(*delta);
    if (auto* ratio = find(e, "roundrect_rratio")) p.roundRatio = arg(*ratio).number();
    if (auto* ratio = find(e, "chamfer_ratio")) p.chamferRatio = arg(*ratio).number();
    if (auto* corners = find(e, "chamfer")) p.chamfer = words(*corners);
    if (auto* drill = find(e, "drill")) {
        // A pad without a hole uses the same words to move its copper alone.
        if (auto* offset = find(*drill, "offset")) p.offset = xy(*offset);
        if (has(*drill, 0)) {
            Drill hole;
            hole.oval = arg(*drill).value == "oval";
            const size_t i = hole.oval ? 1 : 0;
            hole.size.x = positive(arg(*drill, i));
            hole.size.y = has(*drill, i + 1) ? positive(arg(*drill, i + 1)) : hole.size.x;
            p.hole = hole;
        }
    }
    if (auto* options = find(e, "options")) p.anchor = field(*options, "anchor");
    if (auto* custom = find(e, "primitives")) {
        p.primitives = custom->children;
        opaque.insert(custom);
    }
    p.pinFunction = field(e, "pinfunction");
    p.pinType = field(e, "pintype");
    p.layers = layers(e);
    p.net = connection(e);
    return p;
}

Model Reader::model(const E& e) {
    Model model;
    model.name = arg(e).value;
    const auto* offset = find(e, "offset");
    const auto* position = offset ? offset : find(e, "at");
    if (position) {
        const auto& xyz = need(*position, "xyz");
        for (size_t i = 0; i < 3; ++i) {
            // Legacy model positions use inches. New offsets are millimetres.
            model.offset[i] = length(arg(xyz, i), offset ? 1.0 : 25.4);
        }
    }
    if (auto* scale = find(e, "scale")) {
        const auto& xyz = need(*scale, "xyz");
        for (size_t i = 0; i < 3; ++i) model.scale[i] = arg(xyz, i).number();
    }
    if (auto* rotate = find(e, "rotate")) {
        const auto& xyz = need(*rotate, "xyz");
        for (size_t i = 0; i < 3; ++i) model.rotation[i] = angle(arg(xyz, i));
    }
    return model;
}

Zone Reader::zone(const E& e) {
    Zone z;
    z.id = id(e);
    z.name = field(e, "name");
    z.layers = layers(e);
    z.net = connection(e);
    if (auto* keepout = find(e, "keepout")) {
        z.keepout = true;
        for (const auto& rule : keepout->children) {
            if (rule.kind != E::List) continue;
            handled.insert(&rule);
            if (has(rule, 0) && arg(rule).value == "not_allowed") z.forbidden.push_back(rule.value);
        }
    }
    if (auto* fill = find(e, "fill")) {
        z.fillRequested = has(*fill, 0) && arg(*fill).value == "yes";
        opaque.insert(fill); // the rest says how to fill it again
    }
    for (const auto& item : e.children) {
        if (is(item, "polygon")) z.outlines.push_back(polygon(item));
        else if (is(item, "filled_polygon")) z.filled.push_back(polygon(item));
        else if (is(item, "fill_segments") || is(item, "filled_segments")) {
            const auto layer = field(item, "layer");
            for (const auto& pair : item.children) {
                if (!is(pair, "pts")) continue;
                std::vector<Point> points;
                for (const auto& p : pair.children) {
                    if (is(p, "xy")) points.push_back(xy(p));
                }
                if (points.empty() || points.size() % 2) throw Error(pair.where, "A fill segment needs two ends.");
                for (size_t i = 1; i < points.size(); i += 2) {
                    z.fillSegments.push_back({layer, {points[i - 1], points[i], {}, {}, pair.where}});
                }
            }
        }
    }
    return z;
}

Part Reader::part(const E& e) {
    Part p;
    p.id = id(e);
    p.library = arg(e).value;
    p.layer = field(e, "layer");
    p.bottom = p.layer.starts_with("B.") || p.layer.starts_with("bottom_side.") || p.layer == "Back";
    if (auto* at = find(e, "at")) p.place = placement(*at);
    for (const auto& entry : e.children) {
        if (is(entry, "fp_text") || is(entry, "property") || is(entry, "fp_text_box")) {
            const auto& t = p.texts.emplace_back(text(entry));
            if (t.role == "reference" || t.role == "Reference") p.reference = t.value;
            if (t.role == "value" || t.role == "Value") p.value = t.value;
        } else if (is(entry, "pad")) p.pads.push_back(pad(entry));
        else if (is(entry, "model")) p.models.push_back(model(entry));
        else if (is(entry, "zone")) p.zones.push_back(zone(entry));
        else if (is(entry, "fp_line") || is(entry, "fp_arc") || is(entry, "fp_rect") ||
                 is(entry, "fp_circle") || is(entry, "fp_poly")) {
            outline(entry, p.place);
        }
    }
    return p;
}

BoardFile Reader::read(const E& root, Length tolerance) {
    if (!root.value.ends_with("_pcb") || root.value.size() == 4)
        throw Error(root.where, "Expected the open board file format.");
    board.version = field(root, "version");
    if (auto* general = find(root, "general")) {
        if (auto* t = find(*general, "thickness")) board.thickness = positive(arg(*t));
    }
    if (const auto* stack = find(root, "layers")) {
        for (const auto& row : stack->children) {
            if (row.kind != E::List || row.value.find_first_not_of("0123456789") != std::string::npos)
                continue;
            handled.insert(&row);
            board.layers.push_back({row.value, arg(row).value, arg(row, 1).value,
                                    has(row, 2) ? arg(row, 2).value : std::string{}});
        }
    }
    for (const auto& e : root.children) {
        if (is(e, "footprint") || is(e, "module")) {
            const auto& p = board.parts.emplace_back(part(e));
            for (size_t i = 0; i < p.pads.size(); ++i) {
                const auto& pad = p.pads[i];
                const bool fixing = p.reference.size() > 1 && p.reference.front() == 'H' &&
                                    p.reference.find_first_not_of("0123456789", 1) == std::string::npos;
                if (pad.hole && (pad.type == "np_thru_hole" || fixing ||
                                 p.library.find("MountingHole") != std::string::npos)) {
                    board.mountingHoles.push_back({board.parts.size() - 1, i});
                }
            }
        } else if (is(e, "gr_line") || is(e, "gr_arc") || is(e, "gr_rect") || is(e, "gr_circle") ||
                   is(e, "gr_poly")) {
            outline(e);
        } else if (is(e, "gr_text") || is(e, "gr_text_box")) {
            board.texts.push_back(text(e));
        } else if (is(e, "net")) {
            board.nets.push_back(net(e));
        } else if (is(e, "net_class")) {
            NetClass entry;
            entry.name = arg(e).value;
            if (has(e, 1)) entry.description = arg(e, 1).value;
            for (const auto& detail : e.children) {
                if (is(detail, "add_net")) entry.members.push_back(arg(detail).value);
                else if (is(detail, "clearance") || is(detail, "trace_width") || is(detail, "via_dia") ||
                         is(detail, "via_drill") || is(detail, "uvia_dia") || is(detail, "uvia_drill") ||
                         is(detail, "diff_pair_width") || is(detail, "diff_pair_gap") ||
                         is(detail, "diff_pair_via_gap")) {
                    entry.sizes[detail.value] = length(arg(detail));
                }
            }
            board.classes.push_back(std::move(entry));
        } else if (is(e, "segment") || is(e, "arc")) {
            board.tracks.push_back({curve(e), field(e, "layer"), positive(arg(need(e, "width"))), connection(e)});
        } else if (is(e, "via")) {
            Via v;
            v.id = id(e);
            if (has(e, 0) && arg(e).value != "locked") v.type = arg(e).value;
            v.at = xy(need(e, "at"));
            v.size = positive(arg(need(e, "size")));
            if (auto* drill = find(e, "drill")) v.drill = positive(arg(*drill));
            v.layers = layers(e);
            v.net = connection(e);
            board.vias.push_back(std::move(v));
        } else if (is(e, "zone")) {
            board.zones.push_back(zone(e));
        } else if (e.kind != E::List) {
            ++board.skipped[e.value];
        }
    }
    omissions(root);
    board.outline = joinOutline(std::move(edges), tolerance);
    return std::move(board);
}

} // namespace

Part readFootprint(const Expression& root) {
    if (root.value != "footprint" && root.value != "module") throw Error(root.where, "Expected a footprint.");
    return Reader{}.part(root);
}

Curve readCurve(const Expression& item) { return Reader{}.curve(item); }

size_t BoardFile::skippedCount() const {
    size_t count = 0;
    for (const auto& entry : skipped) count += entry.second;
    return count;
}

BoardFile readBoard(std::string_view input, Length tolerance) {
    if (input.size() > maxBytes) throw Error({}, "Board file exceeds the reading limit.");
    return Reader{}.read(parse(input), tolerance);
}

BoardFile openBoard(const std::filesystem::path& file, Length tolerance) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    if (!stream) throw Error({}, "Cannot open the board file.");
    const auto size = stream.tellg();
    if (size < 0 || size > std::streamoff(maxBytes)) throw Error({}, "Invalid board file size.");
    std::string input(static_cast<size_t>(size), '\0');
    if (!stream.seekg(0).read(input.data(), static_cast<std::streamsize>(input.size())))
        throw Error({}, "Cannot read the board file.");
    return readBoard(input, tolerance);
}

} // namespace bl::board::read
