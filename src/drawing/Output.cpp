#include "drawing/Output.h"

#include "doc/Thumbnail.h"
#include "sketch/Spline.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QObject>
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <tuple>

namespace bl::drawing {
namespace {

constexpr double kDegrees = 180.0 / std::numbers::pi;
constexpr double kSymbolStroke = 0.09; // the width of drawn symbols' lines, of the text height

QPointF at(P2 p) { return {p.x, p.y}; }

void addTo(QPainterPath& path, const Curve2& c) {
    switch (c.type) {
    case Curve2::Type::Line:
        path.moveTo(at(c.a));
        path.lineTo(at(c.b));
        return;
    case Curve2::Type::Arc: {
        // Qt counts angles clockwise when Y points up.
        const QRectF box(c.center.x - c.radius, c.center.y - c.radius, 2.0 * c.radius, 2.0 * c.radius);
        path.arcMoveTo(box, -c.start * kDegrees);
        path.arcTo(box, -c.start * kDegrees, -c.sweep * kDegrees);
        return;
    }
    case Curve2::Type::Polyline:
        for (size_t i = 0; i < c.points.size(); ++i) {
            i == 0 ? path.moveTo(at(c.points[i])) : path.lineTo(at(c.points[i]));
        }
    }
}

QFont sheetFont() {
    QFont font(QStringLiteral("Arial"));
    font.setStyleHint(QFont::SansSerif);
    font.setPixelSize(100); // drawn scaled down: laid out alike at every size
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setKerning(false);
    return font;
}

constexpr char kLost[] = "#d03030"; // annotations whose geometry is gone, as in the window

void paintLabel(QPainter& painter, const Label& label, const QColor& color, const QFont& font) {
    const TextRuns runs = runsOf(label);
    const double size = label.height / 0.716 / 100.0;
    painter.setFont(font);
    painter.setPen(color);
    const QFontMetricsF metrics(font);
    for (const TextRun& r : runs.texts) {
        const double natural = metrics.horizontalAdvance(r.text);
        if (natural <= 0.0) {
            continue;
        }
        painter.save();
        painter.translate(at(r.at));
        painter.rotate(label.angle * kDegrees);
        painter.scale(r.width / natural, -size);
        painter.drawText(QPointF(0, 0), r.text);
        painter.restore();
    }
    if (!runs.strokes.empty()) {
        QPainterPath path;
        for (const std::vector<P2>& s : runs.strokes) {
            for (size_t i = 0; i < s.size(); ++i) {
                i == 0 ? path.moveTo(at(s[i])) : path.lineTo(at(s[i]));
            }
        }
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(color, kSymbolStroke * label.height, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
    }
}

QPen penOf(Layer layer, const QColor& color, double width) {
    const LayerStyle& style = styleOf(layer);
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    if (!style.dashes.empty()) {
        QList<qreal> pattern; // in line widths
        for (const double d : style.dashes) {
            pattern << d / width;
        }
        pen.setDashPattern(pattern);
        pen.setCapStyle(Qt::FlatCap);
    }
    return pen;
}

} // namespace

// --- Painting --------------------------------------------------------------------------------------------

void paint(QPainter& painter, const std::vector<Item>& items, const PaintOptions& options) {
    const QFont font = sheetFont(); // not one for all: sheets are exported in the background while others are on the screen
    QPainterPath path; // neighbouring lines of one kind are drawn at once
    std::optional<std::pair<Layer, QColor>> kind;
    const auto flush = [&] {
        if (kind && !path.isEmpty()) {
            const bool special = kind->second != options.ink;
            const double width = std::max(styleOf(kind->first).width, options.minWidth) + (special ? options.extraWidth : 0.0);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(penOf(kind->first, kind->second, width));
            painter.drawPath(path);
        }
        path = QPainterPath();
    };
    for (const Item& item : items) {
        QColor color = options.color ? options.color(item) : QColor();
        if (!color.isValid()) {
            color = item.layer == Layer::Lost ? QColor(kLost) : options.ink;
        }
        if (const Curve2* c = std::get_if<Curve2>(&item.shape)) {
            if (!kind || kind->first != item.layer || kind->second != color) {
                flush();
                kind = {item.layer, color};
            }
            addTo(path, *c);
            continue;
        }
        flush();
        if (const Label* l = std::get_if<Label>(&item.shape)) {
            // A sheet normally has Y up. Viewed from below, X is reversed too.
            // Reflect the dimension's baseline and anchor, keeping the text readable.
            if (item.layer == Layer::Dimension && painter.worldTransform().determinant() > 0) {
                Label below = *l;
                below.at.x = -below.at.x;
                below.angle = -below.angle;
                if (below.align != TextAlign::Centre)
                    below.align = below.align == TextAlign::Left ? TextAlign::Right : TextAlign::Left;
                painter.save();
                painter.scale(-1, 1);
                paintLabel(painter, below, color, font);
                painter.restore();
            } else {
                paintLabel(painter, *l, color, font);
            }
        } else {
            QPolygonF polygon;
            for (const P2 p : std::get<std::vector<P2>>(item.shape)) {
                polygon << at(p);
            }
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawPolygon(polygon);
        }
    }
    flush();
}

void paint(QPainter& painter, const Display& display, const PaintOptions& options) { paint(painter, display.items, options); }

bool writePdf(const std::vector<Display>& sheets, const QString& path, const QString& title, QString* error) {
    SheetSet set{.title = title, .sheet = [&](int i) { return sheets[static_cast<size_t>(i)]; }};
    set.names.resize(static_cast<qsizetype>(sheets.size()));
    return writePdf(set, path, error);
}

bool writePdf(const SheetSet& sheets, const QString& path, QString* error) {
    const auto fail = [&](const QString& why) {
        if (error) {
            *error = why;
        }
        return false;
    };
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QObject::tr("Cannot write %1: %2").arg(path, file.errorString()));
    }
    const bool more = static_cast<bool>(sheets.extras);
    QBuffer buffer; // what Qt writes, when something is to go behind it
    buffer.open(QIODevice::WriteOnly);
    std::vector<double> heights;
    {
        QPdfWriter writer(more ? static_cast<QIODevice*>(&buffer) : &file);
        writer.setTitle(sheets.title);
        writer.setCreator(QStringLiteral("BrokenLiquid"));
        writer.setResolution(1200);
        QPainter painter;
        PaintOptions options;
        options.color = sheets.color;
        for (int i = 0; i < sheets.names.size(); ++i) {
            const Display s = sheets.sheet(i);
            heights.push_back(s.height);
            // The page's size goes with it to the printer, which must not "fit" it to anything.
            writer.setPageSize(QPageSize(QSizeF(s.width, s.height), QPageSize::Millimeter, QString(), QPageSize::ExactMatch));
            writer.setPageMargins(QMarginsF(0, 0, 0, 0));
            if (i == 0) {
                if (!painter.begin(&writer)) {
                    return fail(QObject::tr("The PDF could not be made."));
                }
            } else {
                writer.newPage();
            }
            painter.save();
            const double k = 1200.0 / 25.4;
            painter.translate(0.0, s.height * k);
            painter.scale(k, -k);
            paint(painter, s, options);
            painter.restore();
            if (sheets.done && !sheets.done(i + 1)) {
                painter.end();
                return false;
            }
        }
        painter.end();
    }
    if (more) {
        try {
            file.write(buffer.data());
            file.write(appendixOf(buffer.data(), sheets.extras(), heights));
        } catch (const std::exception& e) {
            return fail(QString::fromUtf8(e.what()));
        }
    }
    if (!file.commit()) {
        return fail(QObject::tr("Cannot write %1: %2").arg(path, file.errorString()));
    }
    return true;
}

QImage imageOf(const Display& sheet, double dotsPerInch, const ColorOf& color, bool plainLetters) {
    const double k = dotsPerInch / 25.4;
    QImage image(static_cast<int>(std::lround(sheet.width * k)), static_cast<int>(std::lround(sheet.height * k)),
                 plainLetters ? QImage::Format_RGB888 : QImage::Format_RGB32); // letters get coloured edges on 32 bits only
    if (image.isNull()) {
        return image;
    }
    image.fill(Qt::white);
    image.setDotsPerMeterX(static_cast<int>(std::lround(dotsPerInch / 0.0254)));
    image.setDotsPerMeterY(image.dotsPerMeterX());
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(0.0, image.height());
    painter.scale(k, -k);
    PaintOptions options;
    options.minWidth = 1.0 / k;
    options.color = color;
    paint(painter, sheet, options);
    return image;
}

QByteArray thumbnailOf(const DrawingModel& model) {
    if (model.sheets.empty()) {
        return {};
    }
    const Sheet& first = model.sheets.front();
    const double large = std::max({first.width(), first.height(), 1.0});
    return doc::thumbnailOf(imageOf(displayOf(model, first, {}), 2.0 * doc::kThumbnailSize * 25.4 / large)); // twice as large, for smooth lines
}

void paintPage(QPainter& painter, const Display& sheet, double dotsPerInch, QSizeF paper, bool shrink, const PaintOptions& options) {
    const double fit = std::min(paper.width() / sheet.width, paper.height() / sheet.height);
    const double size = shrink ? std::min(1.0, fit) : 1.0;
    const double k = dotsPerInch / 25.4;
    painter.save();
    painter.scale(k, k);
    painter.translate(0.5 * (paper.width() - size * sheet.width), 0.5 * (paper.height() + size * sheet.height));
    painter.scale(size, -size);
    paint(painter, sheet, options);
    painter.restore();
}

// --- SVG ---------------------------------------------------------------------------------------------------

namespace {

// Up to `places` decimals, without zeros at the end.
QByteArray number(double v, int places = 3) {
    QByteArray s = QByteArray::number(v, 'f', places);
    if (s.contains('.')) {
        while (s.endsWith('0')) {
            s.chop(1);
        }
        if (s.endsWith('.')) {
            s.chop(1);
        }
    }
    return s == "-0" ? QByteArray("0") : s;
}

} // namespace

QByteArray svgOf(const Display& sheet, const QString& title, const ColorOf& color) {
    QByteArray out;
    const double h = sheet.height;
    const auto point = [h](P2 p) { return number(p.x) + ' ' + number(h - p.y); };
    out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out += "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + number(sheet.width) + "mm\" height=\"" + number(h) +
           "mm\" viewBox=\"0 0 " + number(sheet.width) + ' ' + number(h) + "\">\n";
    if (!title.isEmpty()) {
        out += "<title>" + title.toHtmlEscaped().toUtf8() + "</title>\n";
    }
    out += "<rect width=\"100%\" height=\"100%\" fill=\"white\"/>\n";
    const auto ink = [&color](const Item& item) -> QByteArray {
        const QColor own = color ? color(item) : QColor();
        return own.isValid() ? own.name().toLatin1() : item.layer == Layer::Lost ? QByteArray(kLost) : QByteArray("black");
    };
    std::optional<std::pair<Layer, QByteArray>> open; // the group of lines being written
    const auto close = [&] {
        if (open) {
            out += "\"/>\n";
            open.reset();
        }
    };
    const auto path = [&](const Item& item) {
        const std::pair<Layer, QByteArray> group{item.layer, ink(item)};
        if (open == group) {
            out += ' ';
            return;
        }
        close();
        const LayerStyle& style = styleOf(item.layer);
        out += "<path class=\"" + QByteArray(style.name) + "\" fill=\"none\" stroke=\"" + group.second + "\" stroke-width=\"" +
               number(style.width) + "\" stroke-linejoin=\"round\" stroke-linecap=\"";
        out += style.dashes.empty() ? "round\"" : "butt\"";
        if (!style.dashes.empty()) {
            out += " stroke-dasharray=\"";
            for (size_t i = 0; i < style.dashes.size(); ++i) {
                out += (i ? " " : "") + number(style.dashes[i]);
            }
            out += '"';
        }
        out += " d=\"";
        open = group;
    };
    for (const Item& item : sheet.items) {
        if (const Curve2* c = std::get_if<Curve2>(&item.shape)) {
            path(item);
            if (c->type == Curve2::Type::Line) {
                out += 'M' + point(c->a) + 'L' + point(c->b);
            } else if (c->type == Curve2::Type::Polyline) {
                for (size_t i = 0; i < c->points.size(); ++i) {
                    out += (i ? 'L' : 'M') + point(c->points[i]);
                }
            } else { // in halves: SVG's arcs do not go all the way round
                const double half = 0.5 * c->sweep;
                const QByteArray r = number(c->radius);
                out += 'M' + point(c->at(0.0));
                for (const double t : {0.5, 1.0}) {
                    out += 'A' + r + ' ' + r + " 0 " + (half > std::numbers::pi + 1e-9 ? '1' : '0') + " 0 " + point(c->at(t));
                }
            }
            continue;
        }
        close();
        const QByteArray own = ink(item);
        if (const Label* l = std::get_if<Label>(&item.shape)) {
            const TextRuns runs = runsOf(*l);
            for (const TextRun& r : runs.texts) {
                const bool turned = std::abs(l->angle) > 1e-9;
                out += "<text font-family=\"Arial, Helvetica, sans-serif\" xml:space=\"preserve\" font-size=\"" +
                       number(l->height / 0.716) + "\" textLength=\"" + number(r.width) +
                       "\" lengthAdjust=\"spacingAndGlyphs\" x=\"" + number(r.at.x) + "\" y=\"" + number(h - r.at.y) + '"';
                if (own != "black") {
                    out += " fill=\"" + own + '"';
                }
                if (turned) {
                    out += " transform=\"rotate(" + number(-l->angle * kDegrees) + ' ' + point(r.at) + ")\"";
                }
                out += '>' + r.text.toHtmlEscaped().toUtf8() + "</text>\n";
            }
            for (const std::vector<P2>& s : runs.strokes) {
                out += "<path fill=\"none\" stroke=\"" + own + "\" stroke-linecap=\"round\" stroke-linejoin=\"round\" stroke-width=\"" +
                       number(kSymbolStroke * l->height) + "\" d=\"";
                for (size_t i = 0; i < s.size(); ++i) {
                    out += (i ? 'L' : 'M') + point(s[i]);
                }
                out += "\"/>\n";
            }
        } else {
            out += "<path fill=\"" + own + "\" d=\"";
            const std::vector<P2>& polygon = std::get<std::vector<P2>>(item.shape);
            for (size_t i = 0; i < polygon.size(); ++i) {
                out += (i ? 'L' : 'M') + point(polygon[i]);
            }
            out += "Z\"/>\n";
        }
    }
    close();
    out += "</svg>\n";
    return out;
}

// --- DXF ---------------------------------------------------------------------------------------------------

namespace {

// Group codes and values of an ASCII DXF file. R2000 wants a handle on every object, and who owns it.
class Dxf {
public:
    void group(int code, const QByteArray& value) { m_out += QByteArray::number(code) + "\r\n" + value + "\r\n"; }
    void group(int code, const char* value) { group(code, QByteArray(value)); }
    void group(int code, int value) { group(code, QByteArray::number(value)); }
    void real(int code, double value) {
        const QByteArray text = number(value, 8);
        group(code, text.contains('.') ? text : text + ".0");
    }
    void point(P2 p, int code = 10) {
        real(code, p.x);
        real(code + 10, p.y);
        real(code + 20, 0.0);
    }
    QByteArray next() { return QByteArray::number(m_handle++, 16).toUpper(); }
    QByteArray take() { return std::move(m_out); }
    int handles() const { return m_handle; }

    void section(const char* name) {
        group(0, "SECTION");
        group(2, name);
    }
    void end() { group(0, "ENDSEC"); }

    // A table of symbols; `handle` is its own, which its entries name as their owner.
    void table(const char* name, const QByteArray& handle, int entries) {
        group(0, "TABLE");
        group(2, name);
        group(5, handle);
        group(330, "0");
        group(100, "AcDbSymbolTable");
        group(70, entries);
    }
    QByteArray record(const char* type, const QByteArray& owner, const char* subclass, const QByteArray& handle = {}) {
        const QByteArray own = handle.isEmpty() ? next() : handle;
        group(0, type);
        group(qstrcmp(type, "DIMSTYLE") == 0 ? 105 : 5, own);
        group(330, owner);
        group(100, "AcDbSymbolTableRecord");
        group(100, subclass);
        return own;
    }
    void ink(int color) { m_color = color; } // of the entities from here on, by its number in DXF; 0: their layer's
    void entity(const char* type, const QByteArray& owner, const char* layer, const char* subclass) {
        group(0, type);
        group(5, next());
        group(330, owner);
        group(100, "AcDbEntity");
        group(8, layer);
        if (m_color > 0) {
            group(62, m_color);
        }
        if (subclass) {
            group(100, subclass);
        }
    }

private:
    QByteArray m_out;
    int m_handle = 0x100; // below: the fixed ones
    int m_color = 0;
};

// The nearest of the colours that DXF has numbers for: 1 to 6 are the plain ones, from 10 on every ten numbers are one hue, of
// which each second one is darker than the last.
int dxfColor(const QColor& color) {
    if (!color.isValid()) {
        return 0;
    }
    static constexpr int kLight[] = {255, 189, 129, 104, 79};
    int best = 7, off = 3 * 255 * 255;
    const auto look = [&](int number, const QColor& c) {
        const int r = c.red() - color.red(), g = c.green() - color.green(), b = c.blue() - color.blue();
        if (const int now = r * r + g * g + b * b; now < off) {
            best = number, off = now;
        }
    };
    look(7, Qt::black);
    for (int hue = 0; hue < 24; ++hue) {
        for (int k = 0; k < 5; ++k) {
            look(10 + 10 * hue + 2 * k, QColor::fromHsv(15 * hue, 255, kLight[k]));
        }
    }
    return best;
}

// DXF text: ASCII, with codes for the drafting signs and \U+XXXX for the rest. Symbols no DXF font
// has become words.
QByteArray dxfText(const QString& text) {
    QByteArray out;
    for (const QChar c : text) {
        switch (c.unicode()) {
        case u'Ø': out += "%%c"; break;
        case u'°': out += "%%d"; break;
        case u'±': out += "%%p"; break;
        case u'×': out += 'x'; break;
        case u'↧': out += "DEPTH"; break;
        case u'⌴': out += "CBORE"; break;
        case u'⌵': out += "CSK"; break;
        default:
            if (c.unicode() < 32) {
                out += ' ';
            } else if (c.unicode() < 127) {
                out += c.toLatin1();
            } else {
                out += "\\U+" + QByteArray::number(c.unicode(), 16).rightJustified(4, '0').toUpper();
            }
        }
    }
    return out;
}

constexpr const char* kModel = "1F"; // block record of the model space
constexpr const char* kPaper = "1B";

void dxfCurve(Dxf& f, const Curve2& c, const char* layer) {
    switch (c.type) {
    case Curve2::Type::Line:
        f.entity("LINE", kModel, layer, "AcDbLine");
        f.point(c.a);
        f.point(c.b, 11);
        return;
    case Curve2::Type::Arc:
        if (c.isCircle()) {
            f.entity("CIRCLE", kModel, layer, "AcDbCircle");
            f.point(c.center);
            f.real(40, c.radius);
        } else {
            f.entity("ARC", kModel, layer, "AcDbCircle");
            f.point(c.center);
            f.real(40, c.radius);
            f.group(100, "AcDbArc");
            const auto degrees = [](double a) {
                a = std::fmod(a * kDegrees, 360.0);
                return a < 0.0 ? a + 360.0 : a;
            };
            f.real(50, degrees(c.start));
            f.real(51, degrees(c.start + c.sweep));
        }
        return;
    case Curve2::Type::Polyline:
        f.entity("LWPOLYLINE", kModel, layer, "AcDbPolyline");
        f.group(90, static_cast<int>(c.points.size()));
        f.group(70, 0);
        for (const P2 p : c.points) {
            f.real(10, p.x);
            f.real(20, p.y);
        }
    }
}

void dxfLabel(Dxf& f, const Label& l, const char* layer) {
    const QByteArray text = dxfText(l.text);
    if (text.trimmed().isEmpty()) {
        return;
    }
    const double natural = textWidth(l.text, l.height);
    f.entity("TEXT", kModel, layer, "AcDbText");
    f.point(l.at);
    f.real(40, l.height);
    f.group(1, text);
    if (std::abs(l.angle) > 1e-9) {
        f.real(50, l.angle * kDegrees);
    }
    if (l.width > 0.0 && natural > l.width) {
        f.real(41, l.width / natural);
    }
    f.group(7, "BL");
    if (l.align != TextAlign::Left) {
        f.group(72, l.align == TextAlign::Centre ? 1 : 2);
        f.point(l.at, 11);
    }
    f.group(100, "AcDbText");
}

} // namespace

namespace {

// A whole DXF file (R2000, millimetres) whose model space holds what `entities` writes, `area`
// being its extents: the tables, blocks and objects other programs expect round them.
QByteArray dxfDocument(const Box2& area, const std::function<void(Dxf&)>& entities,
                       bool flatPattern = false, const std::set<Layer>& schematic = {},
                       const std::vector<DxfLayer>& custom = {}) {
    Dxf body; // written first: the header needs to know the last handle
    const QByteArray vports = "8", linetypes = "5", layers = "2", styles = "3", views = "6", ucs = "7", apps = "9",
                     dimstyles = "A", records = "1", named = "C", groups = "D", layout = "E", continuous = "16";

    body.section("CLASSES");
    body.end();
    body.section("TABLES");
    body.table("VPORT", vports, 1);
    body.record("VPORT", vports, "AcDbViewportTableRecord");
    body.group(2, "*Active");
    body.group(70, 0);
    const auto pair = [&body](int code, double x, double y) {
        body.real(code, x);
        body.real(code + 10, y);
    };
    pair(10, 0, 0);
    pair(11, 1, 1);
    pair(12, area.middle().x, area.middle().y);
    pair(13, 0, 0);
    pair(14, 10, 10);
    pair(15, 10, 10);
    pair(16, 0, 0);
    body.real(36, 1.0); // looking down
    body.point({0, 0}, 17);
    body.real(40, 1.05 * std::max(area.height(), 1.0));
    body.real(41, std::max(area.width(), 1.0) / std::max(area.height(), 1.0));
    body.real(42, 50.0);
    body.group(0, "ENDTAB");

    body.table("LTYPE", linetypes, kLayers + 3);
    const auto linetype = [&](const QByteArray& name, const char* about, const std::vector<double>& dashes, const QByteArray& handle = {}) {
        body.record("LTYPE", linetypes, "AcDbLinetypeTableRecord", handle);
        body.group(2, name);
        body.group(70, 0);
        body.group(3, about);
        body.group(72, 65);
        body.group(73, static_cast<int>(dashes.size()));
        double length = 0.0;
        for (const double d : dashes) {
            length += d;
        }
        body.real(40, length);
        for (size_t i = 0; i < dashes.size(); ++i) {
            body.real(49, i % 2 == 0 ? dashes[i] : -dashes[i]);
            body.group(74, 0);
        }
    };
    linetype("ByBlock", "", {}, "14");
    linetype("ByLayer", "", {}, "15");
    linetype("Continuous", "Solid line", {}, continuous);
    linetype("BL_HIDDEN", "Hidden", styleOf(Layer::Hidden).dashes);
    linetype("BL_CENTRE", "Centre", styleOf(Layer::Centre).dashes);
    body.group(0, "ENDTAB");

    // Drawings of parts are written without the layers of schematics.
    std::vector<Layer> used;
    for (int i = 0; i < kLayers; ++i) {
        const Layer l = static_cast<Layer>(i);
        if (l < Layer::Symbol || schematic.contains(l)) {
            used.push_back(l);
        }
    }
    if (!custom.empty()) used.clear();
    body.table("LAYER", layers, static_cast<int>(used.size() + custom.size()) + 1 + (flatPattern ? 4 : 0));
    const auto layer = [&](const char* name, const char* type, int width, const QByteArray& handle = {}, int color = 7) {
        body.record("LAYER", layers, "AcDbLayerTableRecord", handle);
        body.group(2, name);
        body.group(70, 0);
        body.group(62, color);
        body.group(6, type);
        body.group(370, width); // hundredths of a millimetre
        body.group(390, "F");
    };
    layer("0", "Continuous", -3, "10");
    for (const auto& entry : custom) layer(entry.name.constData(), "Continuous", 25);
    if (flatPattern) {
        layer("OUTLINE", "Continuous", 50);
        layer("BEND_UP", "BL_CENTRE", 25);
        layer("BEND_DOWN", "BL_HIDDEN", 25);
        layer("GRAIN", "Continuous", 18);
    }
    for (const Layer l : used) {
        const LayerStyle& style = styleOf(l);
        layer(style.name, l == Layer::Hidden ? "BL_HIDDEN" : l == Layer::Centre ? "BL_CENTRE" : "Continuous",
              static_cast<int>(std::lround(100.0 * style.width)), {}, l == Layer::Lost ? 1 : 7);
    }
    body.group(0, "ENDTAB");

    body.table("STYLE", styles, 2);
    const auto style = [&](const char* name, const char* font, const QByteArray& handle = {}) {
        body.record("STYLE", styles, "AcDbTextStyleTableRecord", handle);
        body.group(2, name);
        body.group(70, 0);
        body.real(40, 0.0);
        body.real(41, 1.0);
        body.real(50, 0.0);
        body.group(71, 0);
        body.real(42, 2.5);
        body.group(3, font);
        body.group(4, "");
    };
    style("Standard", "txt", "11");
    style("BL", "arial.ttf");
    body.group(0, "ENDTAB");
    body.table("VIEW", views, 0);
    body.group(0, "ENDTAB");
    body.table("UCS", ucs, 0);
    body.group(0, "ENDTAB");
    body.table("APPID", apps, 1);
    body.record("APPID", apps, "AcDbRegAppTableRecord", "12");
    body.group(2, "ACAD");
    body.group(70, 0);
    body.group(0, "ENDTAB");
    body.table("DIMSTYLE", dimstyles, 1);
    body.group(100, "AcDbDimStyleTable");
    body.record("DIMSTYLE", dimstyles, "AcDbDimStyleTableRecord", "27");
    body.group(2, "Standard");
    body.group(70, 0);
    body.group(0, "ENDTAB");
    body.table("BLOCK_RECORD", records, 2);
    for (const auto& [handle, name, sheetLayout] :
         {std::tuple{kModel, "*Model_Space", "22"}, std::tuple{kPaper, "*Paper_Space", "1E"}}) {
        body.record("BLOCK_RECORD", records, "AcDbBlockTableRecord", handle);
        body.group(2, name);
        body.group(340, sheetLayout);
    }
    body.group(0, "ENDTAB");
    body.end();

    body.section("BLOCKS");
    for (const auto& [record, name, begin, finish] : {std::tuple{kModel, "*Model_Space", "20", "21"},
                                                      std::tuple{kPaper, "*Paper_Space", "1C", "1D"}}) {
        body.group(0, "BLOCK");
        body.group(5, begin);
        body.group(330, record);
        body.group(100, "AcDbEntity");
        body.group(8, "0");
        body.group(100, "AcDbBlockBegin");
        body.group(2, name);
        body.group(70, 0);
        body.point({0, 0});
        body.group(3, name);
        body.group(1, "");
        body.group(0, "ENDBLK");
        body.group(5, finish);
        body.group(330, record);
        body.group(100, "AcDbEntity");
        body.group(8, "0");
        body.group(100, "AcDbBlockEnd");
    }
    body.end();

    body.section("ENTITIES");
    entities(body);
    body.end();

    body.section("OBJECTS");
    const auto dictionary = [&body](const QByteArray& handle, const QByteArray& owner,
                                    const std::vector<std::pair<const char*, QByteArray>>& entries) {
        body.group(0, "DICTIONARY");
        body.group(5, handle);
        body.group(330, owner);
        body.group(100, "AcDbDictionary");
        body.group(281, 1);
        for (const auto& [name, entry] : entries) {
            body.group(3, name);
            body.group(350, entry);
        }
    };
    dictionary(named, "0", {{"ACAD_GROUP", groups}, {"ACAD_LAYOUT", layout}, {"ACAD_PLOTSTYLENAME", "B"}});
    dictionary(groups, named, {});
    dictionary(layout, named, {{"Layout1", "1E"}, {"Model", "22"}});
    body.group(0, "ACDBDICTIONARYWDFLT");
    body.group(5, "B");
    body.group(330, named);
    body.group(100, "AcDbDictionary");
    body.group(281, 1);
    body.group(3, "Normal");
    body.group(350, "F");
    body.group(100, "AcDbDictionaryWithDefault");
    body.group(340, "F");
    body.group(0, "ACDBPLACEHOLDER");
    body.group(5, "F");
    body.group(330, "B");
    for (const auto& [handle, name, record, order] :
         {std::tuple{"1E", "Layout1", kPaper, 1}, std::tuple{"22", "Model", kModel, 0}}) {
        body.group(0, "LAYOUT");
        body.group(5, handle);
        body.group(330, layout);
        body.group(100, "AcDbPlotSettings");
        body.group(1, "");
        body.group(2, "none_device");
        body.group(4, "");
        body.group(6, "");
        body.real(40, 0.0);
        body.real(41, 0.0);
        body.real(42, 0.0);
        body.real(43, 0.0);
        body.real(44, area.width());
        body.real(45, area.height());
        body.real(46, 0.0);
        body.real(47, 0.0);
        body.real(48, 0.0);
        body.real(49, 0.0);
        body.real(140, 0.0);
        body.real(141, 0.0);
        body.real(142, 1.0);
        body.real(143, 1.0);
        body.group(70, order == 0 ? 1712 : 688);
        body.group(72, 1); // millimetres
        body.group(73, 0);
        body.group(74, 1); // the extents
        body.group(7, "");
        body.group(75, 16); // 1:1
        body.real(147, 1.0);
        body.real(148, 0.0);
        body.real(149, 0.0);
        body.group(100, "AcDbLayout");
        body.group(1, name);
        body.group(70, 1);
        body.group(71, order);
        pair(10, area.x0, area.y0);
        pair(11, area.x1, area.y1);
        body.point({0, 0}, 12);
        body.point({area.x0, area.y0}, 14);
        body.point({area.x1, area.y1}, 15);
        body.real(146, 0.0);
        body.point({0, 0}, 13);
        body.point({1, 0}, 16);
        body.point({0, 1}, 17);
        body.group(76, 0);
        body.group(330, record);
    }
    body.end();
    body.group(0, "EOF");

    Dxf head;
    head.section("HEADER");
    const auto variable = [&head](const char* name) { head.group(9, name); };
    variable("$ACADVER");
    head.group(1, "AC1015");
    variable("$DWGCODEPAGE");
    head.group(3, "ANSI_1252");
    variable("$INSBASE");
    head.point({0, 0});
    variable("$EXTMIN");
    head.point({area.x0, area.y0});
    variable("$EXTMAX");
    head.point({area.x1, area.y1});
    variable("$LTSCALE");
    head.real(40, 1.0);
    variable("$MEASUREMENT");
    head.group(70, 1);
    variable("$INSUNITS");
    head.group(70, 4); // millimetres
    variable("$LWDISPLAY");
    head.group(290, 1);
    variable("$HANDSEED");
    head.group(5, QByteArray::number(body.handles() + 1, 16).toUpper());
    head.end();
    return head.take() + body.take();
}

} // namespace

QByteArray dxfOf(const kernel::FlatPattern& flat) {
    const ViewAxes axes{flat.axes.Direction(), flat.axes.XDirection()};
    const auto outline = flatProjection(flat.blank, axes);
    if (outline.lines.empty()) {
        return {};
    }
    return dxfDocument(outline.box, [&](Dxf& body) {
        for (const auto& line : outline.lines) {
            dxfCurve(body, line.curve, "OUTLINE");
        }
        for (const auto& mark : flat.lines) {
            dxfCurve(body, Curve2::line(axes.project(mark.a), axes.project(mark.b)),
                     mark.up ? "BEND_UP" : "BEND_DOWN");
        }
        const auto centre = outline.box.middle();
        const double angle = flat.grain * std::numbers::pi / 180;
        const auto half = P2{std::cos(angle), std::sin(angle)} *
                          (0.15 * std::min(outline.box.width(), outline.box.height()));
        dxfCurve(body, Curve2::line(centre - half, centre + half), "GRAIN");
    }, true);
}

QByteArray dxfOf(const Display& sheet, const ColorOf& color) {
    Box2 area;
    area.add(P2{0.0, 0.0});
    area.add(P2{sheet.width, sheet.height});
    std::set<Layer> layers;
    for (const Item& item : sheet.items) {
        layers.insert(item.layer);
    }
    return dxfDocument(area, [&](Dxf& body) {
        for (const Item& item : sheet.items) {
            const char* name = styleOf(item.layer).name;
            body.ink(color ? dxfColor(color(item)) : 0);
            if (const Curve2* c = std::get_if<Curve2>(&item.shape)) {
                dxfCurve(body, *c, name);
            } else if (const Label* l = std::get_if<Label>(&item.shape)) {
                dxfLabel(body, *l, name);
            } else {
                // Filled as a fan of triangles; arrowheads are one.
                const std::vector<P2>& p = std::get<std::vector<P2>>(item.shape);
                for (size_t i = 2; i < p.size(); ++i) {
                    body.entity("SOLID", kModel, name, "AcDbTrace");
                    body.point(p[0], 10);
                    body.point(p[i - 1], 11);
                    body.point(p[i], 12);
                    body.point(p[i], 13);
                }
            }
        }
    }, false, layers);
}

// --- Sketches ----------------------------------------------------------------------------------------------

namespace {

using sketch::CurveType;

std::vector<const sketch::Curve*> curvesToWrite(const sketch::Sketch& s, bool construction) {
    std::vector<const sketch::Curve*> out;
    for (const sketch::Curve& c : s.curves()) {
        if (construction || !c.construction) {
            out.push_back(&c);
        }
    }
    return out;
}

// Round the curves: exact for lines, arcs and circles, the control points of the others (which hold
// the curve).
Box2 boxOf(const sketch::Sketch& s, const std::vector<const sketch::Curve*>& curves) {
    Box2 box;
    for (const sketch::Curve* c : curves) {
        switch (c->type) {
        case CurveType::Line:
            box.add(sketch::pointOf(s, c->p1));
            box.add(sketch::pointOf(s, c->p2));
            break;
        case CurveType::Circle:
        case CurveType::Arc: {
            const P2 o = sketch::pointOf(s, c->center);
            const double r = sketch::radiusOf(s, *c);
            for (int k = 0; k < 4; ++k) {
                const double a = k * std::numbers::pi / 2.0;
                if (c->type == CurveType::Circle || sketch::arcContains(s, *c, a)) {
                    box.add(o + P2{std::cos(a), std::sin(a)} * r);
                }
            }
            if (c->type == CurveType::Arc) {
                box.add(sketch::pointOf(s, c->p1));
                box.add(sketch::pointOf(s, c->p2));
            }
            break;
        }
        default: {
            // Keep the spline alive while its poles are read: splineOf may build it on the spot.
            const auto spline = sketch::splineOf(s, *c);
            for (const P2& p : spline->poles) {
                box.add(p);
            }
            break;
        }
        }
    }
    if (box.isEmpty()) {
        box.add(P2{0.0, 0.0});
    }
    return box;
}

// An ellipse as its centre, the half axis it is measured along and the other's length, and where a
// partial one starts and ends in its own parameter (counter-clockwise, end after start).
struct EllipseParts {
    P2 center, axis;
    double other = 0.0, start = 0.0, end = 2.0 * std::numbers::pi;
};
EllipseParts ellipseParts(const sketch::Sketch& s, const sketch::Curve& c) {
    EllipseParts e;
    e.center = sketch::pointOf(s, c.center);
    const P2 major = sketch::pointOf(s, c.points.at(0)) - e.center;
    const P2 minor = sketch::pointOf(s, c.points.at(1)) - e.center;
    // DXF wants the longer axis first; the parameter is measured from it.
    const bool swap = sketch::length(minor) > sketch::length(major);
    e.axis = swap ? minor : major;
    e.other = sketch::length(swap ? major : minor);
    if (sketch::hasEnds(c)) {
        const P2 u = sketch::normalized(e.axis), v = sketch::perpendicular(u);
        const double a = sketch::length(e.axis), b = std::max(e.other, 1e-300);
        const auto param = [&](sketch::Id point) {
            const P2 d = sketch::pointOf(s, point) - e.center;
            return std::atan2(sketch::dot(d, v) / b, sketch::dot(d, u) / a);
        };
        e.start = param(c.p1);
        e.end = param(c.p2);
        while (e.end <= e.start + 1e-12) {
            e.end += 2.0 * std::numbers::pi;
        }
    }
    return e;
}

void dxfSketchCurve(Dxf& f, const sketch::Sketch& s, const sketch::Curve& c, const char* layer) {
    switch (c.type) {
    case CurveType::Line:
        dxfCurve(f, Curve2::line(sketch::pointOf(s, c.p1), sketch::pointOf(s, c.p2)), layer);
        return;
    case CurveType::Circle: dxfCurve(f, Curve2::circle(sketch::pointOf(s, c.center), c.radius), layer); return;
    case CurveType::Arc:
        dxfCurve(f, Curve2::arc(sketch::pointOf(s, c.center), sketch::radiusOf(s, c), sketch::arcStart(s, c), sketch::arcSweep(s, c)),
                 layer);
        return;
    case CurveType::Ellipse: {
        const EllipseParts e = ellipseParts(s, c);
        f.entity("ELLIPSE", kModel, layer, "AcDbEllipse");
        f.point(e.center);
        f.point(e.axis, 11);
        f.real(40, e.other / std::max(sketch::length(e.axis), 1e-300));
        f.group(41, QByteArray::number(e.start, 'g', 17)); // a whole turn to the last place
        f.group(42, QByteArray::number(e.end, 'g', 17));
        return;
    }
    default: break;
    }
    const std::shared_ptr<const sketch::BSpline> spline = sketch::splineOf(s, c); // keeps it alive
    const sketch::BSpline& b = *spline;
    const bool periodic = b.closed && !b.clampedLoop();
    f.entity("SPLINE", kModel, layer, "AcDbSpline");
    f.real(210, 0.0); // the plane's normal
    f.real(220, 0.0);
    f.real(230, 1.0);
    f.group(70, 8 | (b.weights.empty() ? 0 : 4) | (b.closed ? 1 : 0) | (periodic ? 2 : 0));
    f.group(71, b.degree);
    f.group(72, static_cast<int>(b.knots.size()));
    f.group(73, static_cast<int>(b.poles.size()));
    f.group(74, 0);
    f.group(42, "0.0000000001"); // knot and control point tolerances
    f.group(43, "0.0000000001");
    for (const double k : b.knots) {
        f.real(40, k);
    }
    for (const double w : b.weights) {
        f.real(41, w);
    }
    for (const P2& p : b.poles) {
        f.point(p);
    }
}

// SVG path data of a sketch curve, y turned to point down.
QByteArray svgPath(const sketch::Sketch& s, const sketch::Curve& c) {
    const auto at = [](P2 p) { return number(p.x, 6) + ',' + number(-p.y, 6); };
    const auto len = [](double v) { return number(v, 6); };
    switch (c.type) {
    case CurveType::Line: return "M" + at(sketch::pointOf(s, c.p1)) + "L" + at(sketch::pointOf(s, c.p2));
    case CurveType::Arc: {
        // Counter-clockwise in the sketch is clockwise once y points down: sweep flag 0.
        const double r = sketch::radiusOf(s, c);
        const bool large = sketch::arcSweep(s, c) > std::numbers::pi;
        return "M" + at(sketch::pointOf(s, c.p1)) + "A" + len(r) + ',' + len(r) + " 0 " + (large ? "1" : "0") + " 0 " +
               at(sketch::pointOf(s, c.p2));
    }
    case CurveType::Ellipse: {
        const EllipseParts e = ellipseParts(s, c);
        const double a = sketch::length(e.axis);
        const P2 u = sketch::normalized(e.axis), v = sketch::perpendicular(u);
        const auto on = [&](double t) { return e.center + u * (a * std::cos(t)) + v * (e.other * std::sin(t)); };
        const QByteArray turn = number(-std::atan2(u.y, u.x) * 180.0 / std::numbers::pi, 6);
        const auto arc = [&](double to, bool large) {
            return "A" + len(a) + ',' + len(e.other) + ' ' + turn + (large ? " 1 0 " : " 0 0 ") + at(on(to));
        };
        return "M" + at(on(e.start)) + arc(e.end, e.end - e.start > std::numbers::pi);
    }
    default: break;
    }
    // A spline or conic: a Bezier piece for each knot span, cut in halves
    // until a cubic is within a micron where the span is rational or of a higher degree.
    const std::shared_ptr<const sketch::BSpline> spline = sketch::splineOf(s, c); // keeps it alive
    const sketch::BSpline& b = *spline;
    std::vector<double> knots;
    for (size_t i = static_cast<size_t>(b.degree); i <= b.poles.size(); ++i) {
        if (knots.empty() || b.knots[i] > knots.back()) {
            knots.push_back(b.knots[i]);
        }
    }
    QByteArray d = "M" + at(b.at(b.first()));
    std::function<void(const sketch::BSpline&, int)> piece = [&](const sketch::BSpline& p, int depth) {
        if (p.weights.empty() && p.degree <= 3 && static_cast<int>(p.poles.size()) == p.degree + 1) {
            const std::vector<P2>& q = p.poles;
            d += p.degree == 1 ? "L" + at(q[1]) : p.degree == 2 ? "Q" + at(q[1]) + ' ' + at(q[2]) : "C" + at(q[1]) + ' ' + at(q[2]) + ' ' + at(q[3]);
            return;
        }
        const double t0 = p.first(), t1 = p.last();
        const P2 a = p.at(t0), e = p.at(t1);
        const P2 c1 = a + p.derivative(t0) * ((t1 - t0) / 3.0), c2 = e - p.derivative(t1) * ((t1 - t0) / 3.0);
        double off = 0.0;
        for (const double f : {0.25, 0.5, 0.75}) {
            const double g = 1.0 - f;
            const P2 bez = a * (g * g * g) + c1 * (3.0 * g * g * f) + c2 * (3.0 * g * f * f) + e * (f * f * f);
            off = std::max(off, sketch::length(bez - p.at(t0 + f * (t1 - t0))));
        }
        if (off <= 1e-3 || depth >= 12) {
            d += "C" + at(c1) + ' ' + at(c2) + ' ' + at(e);
            return;
        }
        const double m = 0.5 * (t1 - t0);
        piece(sketch::segment(p, t0, t0 + m), depth + 1);
        piece(sketch::segment(p, t0 + m, t1), depth + 1);
    };
    for (size_t i = 1; i < knots.size(); ++i) {
        piece(sketch::segment(b, knots[i - 1], knots[i]), 0);
    }
    if (b.closed) {
        d += "Z";
    }
    return d;
}

// The SVG element of a sketch curve: whole circles and ellipses as such, the rest as paths.
QByteArray svgElement(const sketch::Sketch& s, const sketch::Curve& c) {
    const auto len = [](double v) { return number(v, 6); };
    if (c.type == CurveType::Circle) {
        const P2 o = sketch::pointOf(s, c.center);
        return "<circle cx=\"" + len(o.x) + "\" cy=\"" + len(-o.y) + "\" r=\"" + len(c.radius) + "\"/>\n";
    }
    if (c.type == CurveType::Ellipse && !sketch::hasEnds(c)) {
        const EllipseParts e = ellipseParts(s, c);
        const QByteArray x = len(e.center.x), y = len(-e.center.y);
        return "<ellipse cx=\"" + x + "\" cy=\"" + y + "\" rx=\"" + len(sketch::length(e.axis)) + "\" ry=\"" + len(e.other) +
               "\" transform=\"rotate(" + number(-std::atan2(e.axis.y, e.axis.x) * 180.0 / std::numbers::pi, 9) + ' ' + x + ' ' + y +
               ")\"/>\n";
    }
    return "<path d=\"" + svgPath(s, c) + "\"/>\n";
}

} // namespace

QByteArray layeredDxf(const std::vector<DxfLayer>& layers, const sketch::Sketch* source) {
    Box2 box;
    if (source) box = boxOf(*source, curvesToWrite(*source, false));
    for (const auto& layer : layers)
        for (const auto& curve : layer.curves) box.add(curve.box());
    if (box.isEmpty()) return {};
    return dxfDocument(box, [&](Dxf& body) {
        for (const auto& layer : layers) {
            for (const auto& curve : layer.curves) dxfCurve(body, curve, layer.name.constData());
            if (source) {
                for (const auto id : layer.sketchCurves)
                    dxfSketchCurve(body, *source, *source->curve(id), layer.name.constData());
            }
        }
    }, false, {}, layers);
}

QByteArray dxfOf(const sketch::Sketch& sketch, bool construction) {
    const std::vector<const sketch::Curve*> curves = curvesToWrite(sketch, construction);
    const char* outline = styleOf(Layer::Visible).name;
    const char* centre = styleOf(Layer::Centre).name;
    return dxfDocument(boxOf(sketch, curves), [&](Dxf& body) {
        for (const sketch::Curve* c : curves) {
            dxfSketchCurve(body, sketch, *c, c->construction ? centre : outline);
        }
    });
}

QByteArray svgOf(const sketch::Sketch& sketch, bool construction) {
    const std::vector<const sketch::Curve*> curves = curvesToWrite(sketch, construction);
    const Box2 box = boxOf(sketch, curves).grown(0.5);
    QByteArray out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out += "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + number(box.width(), 4) + "mm\" height=\"" +
           number(box.height(), 4) + "mm\" viewBox=\"" + number(box.x0, 6) + ' ' + number(-box.y1, 6) + ' ' +
           number(box.width(), 6) + ' ' + number(box.height(), 6) + "\">\n";
    for (const bool dashed : {false, true}) {
        QByteArray paths;
        for (const sketch::Curve* c : curves) {
            if (c->construction == dashed) {
                paths += svgElement(sketch, *c);
            }
        }
        if (!paths.isEmpty()) {
            out += dashed ? "<g fill=\"none\" stroke=\"black\" stroke-width=\"0.1\" stroke-dasharray=\"2 1 0.5 1\">\n"
                          : "<g fill=\"none\" stroke=\"black\" stroke-width=\"0.1\">\n";
            out += paths + "</g>\n";
        }
    }
    out += "</svg>\n";
    return out;
}

// --- Files -------------------------------------------------------------------------------------------------

QStringList exportSheets(const DrawingModel& model, const QString& title, const QString& path, QString* error) {
    SheetSet set{.title = title, .sheet = [&](int i) { return displayOf(model, model.sheets[static_cast<size_t>(i)], title); }};
    for (const Sheet& s : model.sheets) {
        set.names << s.name;
    }
    return exportSheets(set, path, error);
}

QStringList filesFor(const QStringList& sheets, const QString& path) {
    const QFileInfo info(path);
    const QString format = info.suffix().toLower();
    if (format == QLatin1String("pdf") || sheets.size() == 1) {
        return {path};
    }
    QStringList files;
    for (QString name : sheets) {
        static const QRegularExpression notInNames(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])"));
        name.replace(notInNames, QStringLiteral("_"));
        QString to = info.absoluteDir().filePath(info.completeBaseName() + QLatin1Char('-') + name);
        for (int i = 2; files.contains(to + QLatin1Char('.') + format, Qt::CaseInsensitive); ++i) { // two of one name
            to = info.absoluteDir().filePath(QStringLiteral("%1-%2 (%3)").arg(info.completeBaseName(), name).arg(i));
        }
        files << to + QLatin1Char('.') + format;
    }
    return files;
}

QStringList exportSheets(const SheetSet& sheets, const QString& path, QString* error) {
    const QFileInfo info(path);
    const QString format = info.suffix().toLower();
    QStringList written;
    const auto fail = [error](const QString& why) {
        if (error) {
            *error = why;
        }
    };
    if (format == QLatin1String("pdf")) {
        if (writePdf(sheets, path, error)) {
            written << path;
        }
        return written;
    }
    if (format != QLatin1String("dxf") && format != QLatin1String("svg") && format != QLatin1String("png")) {
        fail(QObject::tr("Drawings are exported as PDF, DXF, SVG or PNG."));
        return written;
    }
    for (const QString& to : filesFor(sheets.names, path)) {
        const Display sheet = sheets.sheet(static_cast<int>(written.size()));
        QByteArray data;
        if (format == QLatin1String("dxf")) {
            data = dxfOf(sheet, sheets.color);
        } else if (format == QLatin1String("svg")) {
            data = svgOf(sheet, sheets.title, sheets.color);
        } else {
            // 300 dpi; large sheets a little less, to stay below 80 million pixels.
            const double dpi = std::min(300.0, 25.4 * std::sqrt(8e7 / (sheet.width * sheet.height)));
            QBuffer buffer(&data);
            buffer.open(QIODevice::WriteOnly);
            imageOf(sheet, dpi, sheets.color, sheets.plainLetters).save(&buffer, "PNG");
        }
        QSaveFile file(to);
        if (data.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
            fail(QObject::tr("Cannot write %1: %2").arg(to, file.errorString()));
            return written;
        }
        written << to;
        if (sheets.done && !sheets.done(static_cast<int>(written.size()))) {
            break;
        }
    }
    return written;
}

} // namespace bl::drawing
