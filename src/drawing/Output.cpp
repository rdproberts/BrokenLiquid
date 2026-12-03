#include "drawing/Output.h"

#include "doc/Thumbnail.h"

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
#include <numbers>
#include <optional>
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

void paintLabel(QPainter& painter, const Label& label, const QColor& color) {
    const TextRuns runs = runsOf(label);
    static const QFont font = sheetFont();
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
            color = options.ink;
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
            paintLabel(painter, *l, color);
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
    {
        QPdfWriter writer(&file);
        writer.setTitle(title);
        writer.setCreator(QStringLiteral("BrokenLiquid"));
        writer.setResolution(1200);
        QPainter painter;
        for (size_t i = 0; i < sheets.size(); ++i) {
            const Display& s = sheets[i];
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
            paint(painter, s);
            painter.restore();
        }
        painter.end();
    }
    if (!file.commit()) {
        return fail(QObject::tr("Cannot write %1: %2").arg(path, file.errorString()));
    }
    return true;
}

QImage imageOf(const Display& sheet, double dotsPerInch) {
    const double k = dotsPerInch / 25.4;
    QImage image(static_cast<int>(std::lround(sheet.width * k)), static_cast<int>(std::lround(sheet.height * k)),
                 QImage::Format_RGB32);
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

void paintPage(QPainter& painter, const Display& sheet, double dotsPerInch, QSizeF paper, bool shrink) {
    const double fit = std::min(paper.width() / sheet.width, paper.height() / sheet.height);
    const double size = shrink ? std::min(1.0, fit) : 1.0;
    const double k = dotsPerInch / 25.4;
    painter.save();
    painter.scale(k, k);
    painter.translate(0.5 * (paper.width() - size * sheet.width), 0.5 * (paper.height() + size * sheet.height));
    painter.scale(size, -size);
    paint(painter, sheet);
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

QByteArray svgOf(const Display& sheet, const QString& title) {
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
    std::optional<Layer> open; // the group of lines being written
    const auto close = [&] {
        if (open) {
            out += "\"/>\n";
            open.reset();
        }
    };
    const auto path = [&](Layer layer) {
        if (open == layer) {
            out += ' ';
            return;
        }
        close();
        const LayerStyle& style = styleOf(layer);
        out += "<path class=\"" + QByteArray(style.name) + "\" fill=\"none\" stroke=\"black\" stroke-width=\"" +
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
        open = layer;
    };
    for (const Item& item : sheet.items) {
        if (const Curve2* c = std::get_if<Curve2>(&item.shape)) {
            path(item.layer);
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
        if (const Label* l = std::get_if<Label>(&item.shape)) {
            const TextRuns runs = runsOf(*l);
            for (const TextRun& r : runs.texts) {
                const bool turned = std::abs(l->angle) > 1e-9;
                out += "<text font-family=\"Arial, Helvetica, sans-serif\" xml:space=\"preserve\" font-size=\"" +
                       number(l->height / 0.716) + "\" textLength=\"" + number(r.width) +
                       "\" lengthAdjust=\"spacingAndGlyphs\" x=\"" + number(r.at.x) + "\" y=\"" + number(h - r.at.y) + '"';
                if (turned) {
                    out += " transform=\"rotate(" + number(-l->angle * kDegrees) + ' ' + point(r.at) + ")\"";
                }
                out += '>' + r.text.toHtmlEscaped().toUtf8() + "</text>\n";
            }
            for (const std::vector<P2>& s : runs.strokes) {
                out += "<path fill=\"none\" stroke=\"black\" stroke-linecap=\"round\" stroke-linejoin=\"round\" stroke-width=\"" +
                       number(kSymbolStroke * l->height) + "\" d=\"";
                for (size_t i = 0; i < s.size(); ++i) {
                    out += (i ? 'L' : 'M') + point(s[i]);
                }
                out += "\"/>\n";
            }
        } else {
            out += "<path fill=\"black\" d=\"";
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
    void entity(const char* type, const QByteArray& owner, const char* layer, const char* subclass) {
        group(0, type);
        group(5, next());
        group(330, owner);
        group(100, "AcDbEntity");
        group(8, layer);
        if (subclass) {
            group(100, subclass);
        }
    }

private:
    QByteArray m_out;
    int m_handle = 0x100; // below: the fixed ones
};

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

QByteArray dxfOf(const Display& sheet) {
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
    pair(12, 0.5 * sheet.width, 0.5 * sheet.height);
    pair(13, 0, 0);
    pair(14, 10, 10);
    pair(15, 10, 10);
    pair(16, 0, 0);
    body.real(36, 1.0); // looking down
    body.point({0, 0}, 17);
    body.real(40, 1.05 * sheet.height);
    body.real(41, sheet.width / std::max(sheet.height, 1.0));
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

    body.table("LAYER", layers, kLayers + 1);
    const auto layer = [&](const char* name, const char* type, int width, const QByteArray& handle = {}) {
        body.record("LAYER", layers, "AcDbLayerTableRecord", handle);
        body.group(2, name);
        body.group(70, 0);
        body.group(62, 7);
        body.group(6, type);
        body.group(370, width); // hundredths of a millimetre
        body.group(390, "F");
    };
    layer("0", "Continuous", -3, "10");
    for (int i = 0; i < kLayers; ++i) {
        const Layer l = static_cast<Layer>(i);
        const LayerStyle& style = styleOf(l);
        layer(style.name, l == Layer::Hidden ? "BL_HIDDEN" : l == Layer::Centre ? "BL_CENTRE" : "Continuous",
              static_cast<int>(std::lround(100.0 * style.width)));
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
    for (const Item& item : sheet.items) {
        const char* name = styleOf(item.layer).name;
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
        body.real(44, sheet.width);
        body.real(45, sheet.height);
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
        pair(10, 0, 0);
        pair(11, sheet.width, sheet.height);
        body.point({0, 0}, 12);
        body.point({0, 0}, 14);
        body.point({sheet.width, sheet.height}, 15);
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
    head.point({0, 0});
    variable("$EXTMAX");
    head.point({sheet.width, sheet.height});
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

// --- Files -------------------------------------------------------------------------------------------------

QStringList exportSheets(const DrawingModel& model, const QString& title, const QString& path, QString* error) {
    const QFileInfo info(path);
    const QString format = info.suffix().toLower();
    QStringList written;
    const auto fail = [error](const QString& why) {
        if (error) {
            *error = why;
        }
    };
    if (format == QLatin1String("pdf")) {
        std::vector<Display> sheets;
        for (const Sheet& s : model.sheets) {
            sheets.push_back(displayOf(model, s, title));
        }
        if (writePdf(sheets, path, title, error)) {
            written << path;
        }
        return written;
    }
    if (format != QLatin1String("dxf") && format != QLatin1String("svg") && format != QLatin1String("png")) {
        fail(QObject::tr("Drawings are exported as PDF, DXF, SVG or PNG."));
        return written;
    }
    for (const Sheet& s : model.sheets) {
        QString to = path;
        if (model.sheets.size() > 1) {
            QString name = s.name;
            static const QRegularExpression notInNames(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])"));
            name.replace(notInNames, QStringLiteral("_"));
            to = info.absoluteDir().filePath(info.completeBaseName() + QLatin1Char('-') + name);
            for (int i = 2; written.contains(to + QLatin1Char('.') + format, Qt::CaseInsensitive); ++i) { // two of one name
                to = info.absoluteDir().filePath(QStringLiteral("%1-%2 (%3)").arg(info.completeBaseName(), name).arg(i));
            }
            to += QLatin1Char('.') + format;
        }
        const Display sheet = displayOf(model, s, title);
        QByteArray data;
        if (format == QLatin1String("dxf")) {
            data = dxfOf(sheet);
        } else if (format == QLatin1String("svg")) {
            data = svgOf(sheet, title);
        } else {
            // 300 dpi; large sheets a little less, to stay below 80 million pixels.
            const double dpi = std::min(300.0, 25.4 * std::sqrt(8e7 / (sheet.width * sheet.height)));
            QBuffer buffer(&data);
            buffer.open(QIODevice::WriteOnly);
            imageOf(sheet, dpi).save(&buffer, "PNG");
        }
        QSaveFile file(to);
        if (data.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
            fail(QObject::tr("Cannot write %1: %2").arg(to, file.errorString()));
            return written;
        }
        written << to;
    }
    return written;
}

} // namespace bl::drawing
