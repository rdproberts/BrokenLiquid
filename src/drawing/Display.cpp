#include "drawing/HoleTable.h"
#include "drawing/Display.h"
#include "drawing/HarnessView.h"

#include "drawing/Annotations.h"

#include <QObject>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace bl::drawing {
namespace {

constexpr double kPi = std::numbers::pi;

// Advance widths of Arial (and of the fonts made to its measure), thousandths of the font size, from
// space to tilde.
constexpr std::array<int, 95> kWidths{
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,         // space to /
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,         // 0 to ?
    1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,        // @ to O
    667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,         // P to _
    333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,         // ` to o
    556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584,              // p to ~
};
constexpr double kCapHeight = 716.0;

double advance(QChar c) {
    const char16_t u = c.unicode();
    if (u >= 32 && u < 127) {
        return kWidths[u - 32];
    }
    if (isDrawnSymbol(c)) {
        return kSymbolWidth * kCapHeight;
    }
    switch (u) {
    case u'°': return 400.0;
    case u'±':
    case u'×': return 584.0;
    case u'Ø': return 778.0;
    case u'–': return 556.0;
    case u'—': return 1000.0;
    case u'·': return 333.0;
    default: break;
    }
    if (u >= 0xC0 && u < 0x250) { // accented letters: as wide as the plain one
        const QString plain = QString(c).normalized(QString::NormalizationForm_D);
        if (plain.size() > 1 && plain[0].unicode() < 127) {
            return advance(plain[0]);
        }
        return c.isUpper() ? 722.0 : 556.0;
    }
    return u >= 0x2E80 ? 1000.0 : 600.0; // East Asian writing is square
}

Box2 boxOf(const std::vector<P2>& points) {
    Box2 b;
    for (const P2 p : points) {
        b.add(p);
    }
    return b;
}

class Out {
public:
    Out(std::vector<Item>& items, QUuid owner) : m_items(items), m_owner(owner) {}

    void curve(Layer layer, Curve2 c, int line = -1) { m_items.push_back({layer, m_owner, line, std::move(c)}); }
    void line(Layer layer, P2 a, P2 b) {
        if (sketch::length(b - a) > 1e-9) {
            curve(layer, Curve2::line(a, b));
        }
    }
    void text(Layer layer, P2 at, const QString& words, double height, TextAlign align = TextAlign::Left, double width = 0.0) {
        if (!words.trimmed().isEmpty()) {
            m_items.push_back({layer, m_owner, -1, Label{at, words, height, 0.0, align, width}});
        }
    }
    void arrow(Layer layer, P2 tip, P2 towards, double length) {
        const P2 d = sketch::normalized(towards), side = sketch::perpendicular(d) * (length / 6.0);
        const P2 base = tip - d * length;
        m_items.push_back({layer, m_owner, -1, std::vector<P2>{tip, base + side, base - side}});
    }

private:
    std::vector<Item>& m_items;
    QUuid m_owner;
};

// --- Sheet format ---------------------------------------------------------------------------------------

// The truncated cone and its end view that say how views are projected (ISO 5456-2), left to right
// from `at` (its lower left corner), `height` tall.
void projectionSymbol(Out& out, P2 at, double height, bool firstAngle) {
    const double big = 0.5 * height, small = 0.5 * big, length = height, gap = 0.6 * height;
    const double y = at.y + big;
    const double coneX = firstAngle ? at.x : at.x + height + gap;
    const double circleX = firstAngle ? at.x + length + gap + big : at.x + big;
    // Both circles show: the end view looks at the small end, which is on the left.
    const std::array<P2, 4> cone{P2{coneX, y - small}, P2{coneX + length, y - big}, P2{coneX + length, y + big}, P2{coneX, y + small}};
    for (size_t i = 0; i < 4; ++i) {
        out.line(Layer::Format, cone[i], cone[(i + 1) % 4]);
    }
    out.curve(Layer::Format, Curve2::circle({circleX, y}, big));
    out.curve(Layer::Format, Curve2::circle({circleX, y}, small));
    const double over = 0.15 * height;
    out.line(Layer::Centre, {coneX - over, y}, {coneX + length + over, y});
    out.line(Layer::Centre, {circleX - big - over, y}, {circleX + big + over, y});
    out.line(Layer::Centre, {circleX, y - big - over}, {circleX, y + big + over});
}

void drawFormat(Display& d, const DrawingModel& model, const Sheet& sheet, const QString& fileName) {
    const SheetFormat format = formatOf(model, sheet);
    Out out(d.items, {});
    for (const FormatLine& l : format.lines) {
        out.line(l.thick ? Layer::Border : Layer::Format, l.a, l.b);
    }
    for (const FormatText& t : format.texts) {
        if (t.text == QLatin1String("{ProjectionSymbol}")) {
            projectionSymbol(out, t.at, 7.0, model.firstAngle);
        } else {
            out.text(Layer::Format, t.at, withFields(t.text, model, sheet, fileName), t.height, t.align, t.width);
        }
    }
}

// --- Views -----------------------------------------------------------------------------------------------

std::optional<Layer> layerOf(const View& view, const ViewLine& line) {
    switch (line.kind) {
    case LineKind::Visible:
    case LineKind::Silhouette: return Layer::Visible;
    case LineKind::Tangent: return view.tangentLines ? std::optional(Layer::Tangent) : std::nullopt;
    case LineKind::Hidden:
    case LineKind::HiddenSilhouette: return view.hiddenLines ? std::optional(Layer::Hidden) : std::nullopt;
    }
    return std::nullopt;
}

// Adds a curve in the view's coordinates, cut off at a detail view's circle.
void addToView(Out& out, const View& view, Layer layer, const Curve2& curve, int line = -1) {
    const P2 offset = view.toSheet({0, 0});
    if (view.kind == ViewKind::Detail) {
        for (const Curve2& c : clippedToCircle(curve, view.center, view.radius)) {
            out.curve(layer, c.placed(view.drawnScale, offset), line);
        }
    } else {
        out.curve(layer, curve.placed(view.drawnScale, offset), line);
    }
}

void drawHatching(Out& out, const View& view) {
    const Projection& p = *view.projection;
    // One direction and spacing for all of a body; neighbours in an assembly differ.
    std::vector<int> bodies;
    for (const CutFace& cut : p.cuts) {
        if (std::find(bodies.begin(), bodies.end(), cut.body) == bodies.end()) {
            bodies.push_back(cut.body);
        }
    }
    const P2 offset = view.toSheet({0, 0});
    for (size_t i = 0; i < bodies.size(); ++i) {
        std::vector<std::vector<P2>> loops;
        Box2 box;
        for (const CutFace& cut : p.cuts) {
            if (cut.body != bodies[i]) {
                continue;
            }
            for (const std::vector<P2>& loop : cut.loops) {
                std::vector<P2> placed;
                placed.reserve(loop.size());
                for (const P2 q : loop) {
                    placed.push_back(q * view.drawnScale + offset);
                }
                box.add(boxOf(placed));
                loops.push_back(std::move(placed));
            }
        }
        const double size = std::hypot(box.width(), box.height());
        const double spacing = std::clamp(0.04 * size, 1.2, 4.0) * (i % 4 >= 2 ? 1.4 : 1.0);
        for (const Curve2& c : hatch(loops, (i % 2 == 0 ? 0.25 : 0.75) * kPi, spacing)) {
            if (view.kind == ViewKind::Detail) {
                for (const Curve2& inside : clippedToCircle(c, view.at, view.radius * view.drawnScale)) {
                    out.curve(Layer::Hatch, inside);
                }
            } else {
                out.curve(Layer::Hatch, c);
            }
        }
    }
}

// Tapped holes' threads: thin lines at the major diameter from the side, three quarters of a circle
// seen along the hole (ISO 6410).
void drawThreads(Out& out, const View& view) {
    if (!view.part) {
        return;
    }
    for (const doc::BuiltThread& t : view.part->threads) {
        if (!t.cosmetic) {
            continue; // in the shape
        }
        const double r = 0.5 * t.diameter;
        const P2 along = view.axes.project(t.axis.Direction());
        const P2 start = view.axes.project(t.axis.Location());
        if (sketch::length(along) < 1e-6) {
            // Seen if the hole is: its edge is drawn around the same middle.
            bool seen = false, hidden = false;
            for (const ViewLine& l : view.projection->lines) {
                if (l.curve.type == Curve2::Type::Arc && l.curve.radius <= r + 1e-6 &&
                    sketch::length(l.curve.center - start) < 1e-5) {
                    (l.hidden() ? hidden : seen) = true;
                }
            }
            if (seen || (hidden && view.hiddenLines)) {
                addToView(out, view, seen ? Layer::Thread : Layer::Hidden, Curve2::arc(start, r, -0.06, 1.5 * kPi));
            }
            continue;
        }
        if (sketch::length(along) < 1.0 - 1e-6 || t.length <= 0.0) {
            continue; // at an angle: left out, as on paper
        }
        bool cut = false; // open to see where a section runs through the axis
        if (view.made.section && view.made.section->Distance(t.axis.Location()) < 1e-5) {
            const gp_Pnt far = t.axis.Location().Translated(gp_Vec(t.axis.Direction()) * t.length);
            cut = view.made.section->Distance(far) < 1e-5;
        }
        if (!cut && !view.hiddenLines) {
            continue;
        }
        if (view.made.section && !cut) { // the part it is in may have been taken away
            const gp_Pln& plane = *view.made.section;
            const gp_Vec to(plane.Location(), t.axis.Location());
            if (to.Dot(gp_Vec(plane.Axis().Direction())) > -r) {
                continue;
            }
        }
        const Layer layer = cut ? Layer::Thread : Layer::Hidden;
        const P2 end = start + along * t.length, side = sketch::perpendicular(along) * r;
        addToView(out, view, layer, Curve2::line(start + side, end + side));
        addToView(out, view, layer, Curve2::line(start - side, end - side));
        if (!t.throughAll) {
            addToView(out, view, cut ? Layer::Visible : Layer::Hidden, Curve2::line(end + side, end - side));
        }
    }
}

// On the parent: where a section view is cut, or the circle a detail view shows.
void drawOrigin(Out& out, const DrawingModel& model, const Sheet& sheet, const View& view, const Style& style) {
    const View* parent = sheet.view(view.parent);
    if (!parent || !parent->projection) {
        return;
    }
    const double letter = 1.4 * style.text;
    if (view.kind == ViewKind::Detail) {
        const P2 c = parent->toSheet(view.center);
        const double r = view.radius * parent->drawnScale;
        out.curve(Layer::Dimension, Curve2::circle(c, r));
        const P2 d = sketch::normalized({1.0, 1.0});
        out.text(Layer::Cutting, c + d * (r + 1.0), view.label, letter);
        return;
    }
    const CuttingLine cut = cuttingLine(*parent, view);
    const P2 along = sketch::normalized(cut.to - cut.from);
    const P2 look = sketch::perpendicular(along) * -1.0; // the left side is taken away, seen from there
    const bool ansi = model.standard == DraftingStandard::Ansi;
    out.line(Layer::Centre, cut.from, cut.to);
    constexpr double thick = 5.0, stem = 10.0, head = 4.0;
    for (const auto& [end, inward] : {std::pair{cut.from, along}, std::pair{cut.to, along * -1.0}}) {
        out.line(Layer::Cutting, end, end + inward * thick);
        // ISO: the arrow points at the line; ANSI: away from it. Both the way the view looks.
        const P2 tail = ansi ? end : end - look * stem, tip = ansi ? end + look * stem : end;
        out.line(Layer::Dimension, tail, tip - look * (0.5 * head));
        out.arrow(Layer::Cutting, tip, look, head);
        const P2 middle = (ansi ? tip : tail) + look * ((ansi ? 1.0 : -1.0) * (0.5 * letter + 1.5));
        out.text(Layer::Cutting, middle - P2{0.0, 0.5 * letter}, view.label, letter, TextAlign::Centre);
    }
}

} // namespace

// --- Layers and texts ------------------------------------------------------------------------------------

const LayerStyle& styleOf(Layer layer) {
    static const std::array<LayerStyle, kLayers> styles{{
        {"Border", 0.7, {}},
        {"Format", 0.25, {}},
        {"Visible", 0.5, {}},
        {"Tangent", 0.18, {}},
        {"Hidden", 0.25, {3.0, 1.2}},
        {"Hatch", 0.18, {}},
        {"Thread", 0.25, {}},
        {"Centre", 0.18, {8.0, 1.2, 1.2, 1.2}},
        {"Cutting", 0.7, {}},
        {"Dimension", 0.25, {}},
        {"Table", 0.25, {}},
        {"Lost", 0.25, {}},
        {"Symbol", 0.25, {}},
        {"Wire", 0.25, {}},
        {"Bus", 0.7, {}},
    }};
    return styles[static_cast<size_t>(layer)];
}

bool isDrawnSymbol(QChar c) { return c == u'↧' || c == u'⌴' || c == u'⌵'; }

double textWidth(const QString& text, double height) {
    double units = 0.0;
    for (const QChar c : text) {
        if (!c.isLowSurrogate()) {
            units += advance(c);
        }
    }
    return units / kCapHeight * height;
}

TextRuns runsOf(const Label& label) {
    TextRuns out;
    const double natural = textWidth(label.text, label.height);
    const double squeeze = label.width > 0.0 && natural > label.width ? label.width / natural : 1.0;
    const P2 along{std::cos(label.angle), std::sin(label.angle)}, up = sketch::perpendicular(along);
    const double shift = label.align == TextAlign::Left ? 0.0 : label.align == TextAlign::Centre ? -0.5 : -1.0;
    P2 at = label.at + along * (shift * natural * squeeze);
    QString run;
    P2 runAt = at;
    const auto flush = [&] {
        if (!run.isEmpty()) {
            const double width = textWidth(run, label.height) * squeeze;
            out.texts.push_back({runAt, run, width});
            at = runAt + along * width;
            run.clear();
        }
        runAt = at;
    };
    for (const QChar c : label.text) {
        if (!isDrawnSymbol(c)) {
            run += c;
            continue;
        }
        flush();
        const double h = label.height, w = kSymbolWidth * h * squeeze;
        const auto p = [&](double x, double y) { return at + along * (x * w) + up * (y * h); };
        if (c == u'↧') { // depth
            out.strokes.push_back({p(0.15, 1.0), p(0.85, 1.0)});
            out.strokes.push_back({p(0.5, 1.0), p(0.5, 0.0)});
            out.strokes.push_back({p(0.3, 0.3), p(0.5, 0.0), p(0.7, 0.3)});
        } else if (c == u'⌴') { // counterbore
            out.strokes.push_back({p(0.1, 0.8), p(0.1, 0.0), p(0.9, 0.0), p(0.9, 0.8)});
        } else { // countersink
            out.strokes.push_back({p(0.1, 0.9), p(0.5, 0.0), p(0.9, 0.9)});
        }
        at = at + along * w;
        runAt = at;
    }
    flush();
    return out;
}

Box2 Label::box() const {
    double w = textWidth(text, height);
    if (width > 0.0) {
        w = std::min(w, width);
    }
    const double shift = align == TextAlign::Left ? 0.0 : align == TextAlign::Centre ? -0.5 : -1.0;
    const P2 along{std::cos(angle), std::sin(angle)}, up = sketch::perpendicular(along);
    const P2 start = at + along * (shift * w);
    Box2 b;
    for (const P2 p : {start, start + along * w}) { // below the line hang g, j, p, ...
        b.add(p - up * (0.28 * height));
        b.add(p + up * height);
    }
    return b;
}

Box2 Item::box() const {
    if (const Curve2* c = std::get_if<Curve2>(&shape)) {
        return c->box();
    }
    if (const Label* l = std::get_if<Label>(&shape)) {
        return l->box();
    }
    return boxOf(std::get<std::vector<P2>>(shape));
}

Style styleFor(DraftingStandard standard) {
    Style s;
    if (standard == DraftingStandard::Ansi) {
        s.text = 3.0;
        s.gap = 1.5;
        s.overshoot = 3.0;
        s.textOnLine = true;
    }
    return s;
}

// --- Views -------------------------------------------------------------------------------------------------

CuttingLine cuttingLine(const View& parent, const View& section) {
    const P2 a = parent.toSheet(section.from), b = parent.toSheet(section.to);
    const P2 along = sketch::normalized(b - a);
    double from = 0.0, to = sketch::dot(b - a, along);
    // The cut goes through the whole model, so the line runs at least that far.
    const Box2 box = parent.kind == ViewKind::Detail ? parent.box() : parent.projection ? parent.projection->box.placed(parent.drawnScale, parent.at) : Box2{};
    if (!box.isEmpty()) {
        constexpr double beyond = 6.0;
        for (const P2 corner : {P2{box.x0, box.y0}, P2{box.x1, box.y0}, P2{box.x1, box.y1}, P2{box.x0, box.y1}}) {
            const double t = sketch::dot(corner - a, along);
            from = std::min(from, t - beyond);
            to = std::max(to, t + beyond);
        }
    }
    return {a + along * from, a + along * to};
}

static void drawBends(Out& out, const View& view) {
    const auto& flat = *view.part->flat;
    const auto box = view.box();
    if (box.isEmpty()) {
        return;
    }
    const auto first = P2{box.middle().x - 60, box.y0 - 14};
    const auto row = [&](int i, const QStringList& cells) {
        const double y = first.y - 6 * i;
        for (int col = 0; col < cells.size(); ++col) {
            const double x = first.x + 20 * col;
            out.line(Layer::Table, {x, y}, {x, y - 6});
            out.text(Layer::Table, {x + 10, y - 4}, cells[col], 2.5, TextAlign::Centre, 19);
        }
        out.line(Layer::Table, {first.x, y - 6}, {first.x + 120, y - 6});
        out.line(Layer::Table, {first.x + 120, y}, {first.x + 120, y - 6});
    };
    if (view.bendTable) {
        out.line(Layer::Table, first, first + P2{120, 0});
        row(0, {QObject::tr("Bend"), QObject::tr("Direction"), QObject::tr("Angle"),
                QObject::tr("Radius"), QObject::tr("K-factor"), QObject::tr("Allowance")});
    }
    int i = 0;
    for (const auto& mark : flat.lines) {
        const auto a = view.toSheet(view.axes.project(mark.a)), b = view.toSheet(view.axes.project(mark.b));
        out.line(Layer::Centre, a, b);
        const auto& bend = mark.bend;
        const auto direction = mark.up ? QObject::tr("Up") : QObject::tr("Down");
        const auto angle = QObject::tr("%1°").arg(bend.angle * 180 / kPi, 0, 'g', 5);
        out.text(Layer::Dimension, (a + b) * 0.5 + P2{1, 1},
                 QObject::tr("%1 %2 %3 R%4").arg(++i).arg(direction, angle).arg(bend.radius), 2.5);
        if (view.bendTable) {
            row(i, {QString::number(i), direction, angle, QString::number(bend.radius),
                    QString::number(bend.kFactor), QString::number(bend.allowance(), 'f', 3)});
        }
    }
    auto grain = flat.axes.XDirection();
    grain.Rotate(flat.axes.Axis(), flat.grain * kPi / 180);
    const auto d = view.axes.project(grain);
    const P2 centre{box.x0 + 10, box.y1 + 10};
    out.line(Layer::Dimension, centre - d * 8, centre + d * 8);
    out.arrow(Layer::Dimension, centre + d * 8, d * -1, 3);
    out.text(Layer::Dimension, centre + P2{10, -1}, QObject::tr("Grain"), 2.5);
}

std::vector<Item> itemsOf(const DrawingModel& model, const Sheet& sheet, const View& view) {
    std::vector<Item> items;
    Out out(items, view.id);
    const Style style = styleFor(model.standard);
    if (view.projection) {
        drawHatching(out, view);
        if (view.flatPattern && view.part && view.part->flat) {
            drawBends(out, view);
        }
        // Thin lines first, so that thick ones end up on top.
        for (const Layer wanted : {Layer::Hidden, Layer::Tangent, Layer::Visible}) {
            for (size_t i = 0; i < view.projection->lines.size(); ++i) {
                if (layerOf(view, view.projection->lines[i]) == wanted) {
                    addToView(out, view, wanted, view.projection->lines[i].curve, static_cast<int>(i));
                }
            }
            if (wanted == Layer::Tangent && !view.flatPattern && !view.picture) {
                drawThreads(out, view);
            }
        }
        // An exploded view's explode lines: thin chain lines from where each component was.
        if (view.kind != ViewKind::Section) {
            for (const auto& [from, to] : view.explodeLines) {
                const P2 a = view.axes.project(from), b = view.axes.project(to);
                if (sketch::length(b - a) > 1e-6) {
                    addToView(out, view, Layer::Centre, Curve2::line(a, b));
                }
            }
        }
    }
    if (view.kind == ViewKind::Detail) {
        out.curve(Layer::Dimension, Curve2::circle(view.at, view.radius * view.drawnScale));
    }
    if (view.kind == ViewKind::Section || view.kind == ViewKind::Detail) {
        drawOrigin(out, model, sheet, view, style);
    }
    if (view.picture && view.projection)
        for (const auto& label : view.picture->labels)
            out.text(Layer::Dimension, view.toSheet(label.at), label.text, 2.5, TextAlign::Centre);
    const QStringList caption = captionOf(sheet, view);
    if (const Box2 box = view.box(); !caption.isEmpty() && !box.isEmpty()) {
        double y = box.y0 - kCaptionGap;
        for (int i = 0; i < caption.size(); ++i) {
            const double height = i == 0 && view.kind != ViewKind::Model && view.kind != ViewKind::Projected ? 1.4 * style.text : style.text;
            y -= height;
            out.text(Layer::Cutting, {box.middle().x, y}, caption[i], height, TextAlign::Centre);
            y -= 0.6 * style.text;
        }
    }
    return items;
}

QStringList captionOf(const Sheet& sheet, const View& view) {
    if (view.kind == ViewKind::Harness && view.harness.compact)
        return {QObject::tr("NOT TO SCALE")};
    QStringList out;
    if (view.kind == ViewKind::Section) {
        out << QObject::tr("SECTION %1-%1").arg(view.label);
    } else if (view.kind == ViewKind::Detail) {
        out << QObject::tr("DETAIL %1").arg(view.label);
    }
    if (std::abs(view.drawnScale - sheet.scale) > 1e-9 * sheet.scale) {
        out << QObject::tr("SCALE %1").arg(scaleText(view.drawnScale));
    }
    return out;
}

Item moved(Item item, P2 by) {
    if (auto* curve = std::get_if<Curve2>(&item.shape)) {
        *curve = curve->placed(1.0, by);
    } else if (auto* label = std::get_if<Label>(&item.shape)) {
        label->at = label->at + by;
    } else {
        for (P2& p : std::get<std::vector<P2>>(item.shape)) {
            p = p + by;
        }
    }
    return item;
}

Display displayOf(const DrawingModel& model, const Sheet& sheet, const QString& fileName, bool format) {
    Display d;
    d.width = sheet.width();
    d.height = sheet.height();
    if (format) {
        drawFormat(d, model, sheet, fileName);
    }
    const auto append = [&d](std::vector<Item> items) {
        d.items.insert(d.items.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    };
    for (const View& v : sheet.views) {
        append(itemsOf(model, sheet, v));
    }
    for (const Annotation& a : sheet.annotations) {
        append(itemsOf(model, sheet, a));
        append(tagsOf(model, sheet, a));
    }
    return d;
}

} // namespace bl::drawing
