#include "drawing/DrawingModel.h"

#include "doc/Equations.h"
#include "drawing/Annotations.h"

#include <QFileInfo>
#include <QLocale>
#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <set>

namespace bl::drawing {
namespace {

bool same(P2 a, P2 b) { return a.x == b.x && a.y == b.y; }
bool same(const Box2& a, const Box2& b) { return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1; }

bool same(const Curve2& a, const Curve2& b) {
    return a.type == b.type && same(a.a, b.a) && same(a.b, b.b) && same(a.center, b.center) && a.radius == b.radius &&
           a.start == b.start && a.sweep == b.sweep &&
           std::equal(a.points.begin(), a.points.end(), b.points.begin(), b.points.end(), [](P2 x, P2 y) { return same(x, y); });
}

bool same(const View& a, const View& b) {
    const bool file = !a.hasSource() ||
                      (a.file == b.file && a.fileId == b.fileId && a.exploded == b.exploded &&
                       a.configuration == b.configuration);
    return a.id == b.id && a.name == b.name && a.kind == b.kind && a.parent == b.parent && file &&
           a.orientation == b.orientation && a.turns == b.turns && a.side == b.side && same(a.at, b.at) &&
           a.harness == b.harness && a.scale == b.scale && a.aligned == b.aligned && a.hiddenLines == b.hiddenLines &&
           a.flatPattern == b.flatPattern && a.bendTable == b.bendTable && a.cutAll == b.cutAll &&
           a.tangentLines == b.tangentLines && same(a.from, b.from) && same(a.to, b.to) && same(a.center, b.center) &&
           a.radius == b.radius && a.label == b.label;
}

bool same(const Annotation& a, const Annotation& b) {
    const bool measures = a.type != AnnotationType::Dimension || a.dimension == b.dimension;
    return a.id == b.id && a.type == b.type && a.view == b.view && a.anchors == b.anchors && same(a.place, b.place) &&
           measures && a.tolerance == b.tolerance && a.decimals == b.decimals && a.prefix == b.prefix &&
           a.suffix == b.suffix && a.text == b.text && a.textHeight == b.textHeight && a.count == b.count &&
           a.component == b.component && a.bom == b.bom && a.bomKind == b.bomKind && a.holes == b.holes &&
           (a.holes || a.cells == b.cells) &&
           a.columns == b.columns && a.style == b.style && a.curves.size() == b.curves.size() &&
           std::equal(a.curves.begin(), a.curves.end(), b.curves.begin(),
                      [](const Curve2& x, const Curve2& y) { return same(x, y); });
}

bool same(const Sheet& a, const Sheet& b);

template <typename T>
bool sameInputs(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](const T& x, const T& y) { return same(x, y); });
}

bool same(const Sheet& a, const Sheet& b) {
    return a.id == b.id && a.name == b.name && a.paper == b.paper && a.portrait == b.portrait && a.scale == b.scale &&
           a.format == b.format && sameInputs(a.views, b.views) && sameInputs(a.annotations, b.annotations);
}

} // namespace

// --- Views ------------------------------------------------------------------------------------------

P2 View::toSheet(P2 p) const {
    return kind == ViewKind::Detail ? (p - center) * drawnScale + at : p * drawnScale + at;
}

P2 View::fromSheet(P2 p) const {
    const P2 q = (p - at) * (1.0 / drawnScale);
    return kind == ViewKind::Detail ? q + center : q;
}

Box2 View::box() const {
    Box2 out;
    if (kind == ViewKind::Detail) {
        const double r = radius * drawnScale;
        out.add(at - P2{r, r});
        out.add(at + P2{r, r});
    } else if (projection) {
        out = projection->box.placed(drawnScale, at);
    }
    return out;
}

// --- Sheets -----------------------------------------------------------------------------------------

const std::vector<PaperSize>& paperSizes() {
    static const std::vector<PaperSize> sizes{
        {Paper::A4, "A4", 297, 210},           {Paper::A3, "A3", 420, 297},
        {Paper::A2, "A2", 594, 420},           {Paper::A1, "A1", 841, 594},
        {Paper::A0, "A0", 1189, 841},          {Paper::AnsiA, "ANSI A", 279.4, 215.9},
        {Paper::AnsiB, "ANSI B", 431.8, 279.4}, {Paper::AnsiC, "ANSI C", 558.8, 431.8},
        {Paper::AnsiD, "ANSI D", 863.6, 558.8}, {Paper::AnsiE, "ANSI E", 1117.6, 863.6},
    };
    return sizes;
}

const PaperSize& sizeOf(Paper paper) {
    for (const PaperSize& s : paperSizes()) {
        if (s.paper == paper) {
            return s;
        }
    }
    return paperSizes().front();
}

bool FormatLine::operator==(const FormatLine& o) const { return same(a, o.a) && same(b, o.b) && thick == o.thick; }

bool FormatText::operator==(const FormatText& o) const {
    return same(at, o.at) && text == o.text && height == o.height && align == o.align && width == o.width;
}

bool SheetFormat::operator==(const SheetFormat& o) const {
    return lines == o.lines && texts == o.texts && same(area, o.area) && same(title, o.title);
}

double Sheet::width() const { return portrait ? sizeOf(paper).height : sizeOf(paper).width; }
double Sheet::height() const { return portrait ? sizeOf(paper).width : sizeOf(paper).height; }

View* Sheet::view(const QUuid& wanted) {
    const auto it = std::find_if(views.begin(), views.end(), [&wanted](const View& v) { return v.id == wanted; });
    return it == views.end() ? nullptr : &*it;
}
const View* Sheet::view(const QUuid& wanted) const { return const_cast<Sheet*>(this)->view(wanted); }

Annotation* Sheet::annotation(const QUuid& wanted) {
    const auto it =
        std::find_if(annotations.begin(), annotations.end(), [&wanted](const Annotation& a) { return a.id == wanted; });
    return it == annotations.end() ? nullptr : &*it;
}
const Annotation* Sheet::annotation(const QUuid& wanted) const {
    return const_cast<Sheet*>(this)->annotation(wanted);
}

SheetFormat standardFormat(DraftingStandard standard, double width, double height, bool circuit) {
    SheetFormat f;
    // ISO 5457: 20 mm on the binding side, 10 mm elsewhere. ANSI: half an inch all round.
    const double left = standard == DraftingStandard::Iso ? 20.0 : 12.7, other = standard == DraftingStandard::Iso ? 10.0 : 12.7;
    f.area.add(P2{left, other});
    f.area.add(P2{width - other, height - other});
    const auto line = [&f](double x0, double y0, double x1, double y1, bool thick) {
        f.lines.push_back({{x0, y0}, {x1, y1}, thick});
    };
    const auto rectangle = [&line](const Box2& b, bool thick) {
        line(b.x0, b.y0, b.x1, b.y0, thick);
        line(b.x1, b.y0, b.x1, b.y1, thick);
        line(b.x1, b.y1, b.x0, b.y1, thick);
        line(b.x0, b.y1, b.x0, b.y0, thick);
    };
    rectangle(f.area, true);

    // Centring marks, and from A3 on the zones: letters down the sides, numbers along the top and
    // bottom, counted from the top left corner.
    const double cx = 0.5 * width, cy = 0.5 * height, strip = 5.0;
    line(cx, f.area.y1, cx, f.area.y1 + strip, true);
    line(cx, f.area.y0, cx, f.area.y0 - strip, true);
    line(f.area.x0, cy, f.area.x0 - strip, cy, true);
    line(f.area.x1, cy, f.area.x1 + strip, cy, true);
    if (width * height > 100000.0) {
        const auto zones = [&](bool across) {
            const double from = across ? f.area.x0 : f.area.y0, to = across ? f.area.x1 : f.area.y1;
            const double size = across ? width : height;
            const int count = 2 * std::max(1, static_cast<int>(std::lround(0.5 * size / 50.0)));
            const double step = size / count;
            for (int i = 0; i < count; ++i) {
                const double a = std::max(i * step, from), b = std::min((i + 1) * step, to);
                const double middle = 0.5 * (a + b);
                if (across) {
                    if (i > 0 && 2 * i != count) {
                        line(i * step, f.area.y0, i * step, f.area.y0 - strip, false);
                        line(i * step, f.area.y1, i * step, f.area.y1 + strip, false);
                    }
                    const QString number = QString::number(i + 1);
                    f.texts.push_back({{middle, f.area.y0 - 3.7}, number, 2.5, TextAlign::Centre, 0.0});
                    f.texts.push_back({{middle, f.area.y1 + 1.2}, number, 2.5, TextAlign::Centre, 0.0});
                } else {
                    if (i > 0 && 2 * i != count) {
                        line(f.area.x0, i * step, f.area.x0 - strip, i * step, false);
                        line(f.area.x1, i * step, f.area.x1 + strip, i * step, false);
                    }
                    int letter = count - 1 - i; // from the top; no I and no O
                    letter += letter >= 8 ? 1 : 0;
                    letter += letter >= 14 ? 1 : 0;
                    const QString name(QChar(u'A' + letter));
                    f.texts.push_back({{f.area.x0 - 2.5, middle - 1.25}, name, 2.5, TextAlign::Centre, 0.0});
                    f.texts.push_back({{f.area.x1 + 2.5, middle - 1.25}, name, 2.5, TextAlign::Centre, 0.0});
                }
            }
        };
        zones(true);
        zones(false);
    }

    // The title block, in the lower right corner.
    constexpr double w = 180.0, h = 45.0;
    const double x = f.area.x1 - std::min(w, f.area.width()), y = f.area.y0;
    f.title.add(P2{x, y});
    f.title.add(P2{f.area.x1, y + h});
    rectangle(f.title, true);
    const auto cell = [&](double x0, double y0, double x1, double y1, const QString& label, const QString& text,
                          double size = 3.0) {
        if (x1 < w) {
            line(x + x1, y + y0, x + x1, y + y1, false);
        }
        if (y1 < h) {
            line(x + x0, y + y1, x + x1, y + y1, false);
        }
        f.texts.push_back({{x + x0 + 1.2, y + y1 - 3.0}, label, 1.8, TextAlign::Left, 0.0});
        f.texts.push_back({{x + x0 + 1.5, y + y0 + std::max(2.2, 0.5 * (y1 - y0 - 4.0 - size))}, text, size,
                           TextAlign::Left, x1 - x0 - 3.0});
    };
    cell(0, 30, 70, 45, QObject::tr("Company"), QStringLiteral("{Company}"), 3.5);
    cell(70, 30, 180, 45, QObject::tr("Title"), QStringLiteral("{Title}"), 5.0);
    cell(0, 15, 40, 30, QObject::tr("Drawn by"), QStringLiteral("{DrawnBy}"));
    cell(40, 15, 70, 30, QObject::tr("Date"), QStringLiteral("{Date}"));
    cell(70, 15, 155, 30, QObject::tr("Part number"), QStringLiteral("{PartNumber}"), 5.0);
    cell(155, 15, 180, 30, QObject::tr("Revision"), QStringLiteral("{Revision}"), 3.5);
    if (circuit) {
        cell(0, 0, 70, 15, QObject::tr("Page"), QStringLiteral("{SheetName}"), 3.5);
        cell(70, 0, 92, 15, QObject::tr("Size"), QStringLiteral("{Size}"), 3.5);
        cell(92, 0, 115, 15, QObject::tr("Sheet"), QStringLiteral("{Sheet} / {Sheets}"), 3.5);
        cell(115, 0, 180, 15, QObject::tr("File"), QStringLiteral("{FileName}"));
        return f;
    }
    cell(0, 0, 40, 15, QObject::tr("Material"), QStringLiteral("{Material}"));
    cell(40, 0, 70, 15, QObject::tr("Mass"), QStringLiteral("{Mass}"));
    cell(70, 0, 92, 15, QObject::tr("Scale"), QStringLiteral("{Scale}"), 3.5);
    cell(92, 0, 112, 15, QObject::tr("Size"), QStringLiteral("{Size}"), 3.5);
    cell(112, 0, 132, 15, QObject::tr("Sheet"), QStringLiteral("{Sheet} / {Sheets}"), 3.5);
    cell(132, 0, 152, 15, QObject::tr("Units"), QStringLiteral("{Units}"), 3.5);
    cell(152, 0, 180, 15, QObject::tr("Projection"), QStringLiteral("{ProjectionSymbol}"));
    return f;
}

SheetFormat formatOf(const DrawingModel& model, const Sheet& sheet) {
    return sheet.format ? *sheet.format : standardFormat(model.standard, sheet.width(), sheet.height());
}

// --- The model -----------------------------------------------------------------------------------------

Sheet* DrawingModel::sheetOf(const QUuid& id) {
    for (Sheet& s : sheets) {
        if (s.view(id) || s.annotation(id)) {
            return &s;
        }
    }
    return nullptr;
}
const Sheet* DrawingModel::sheetOf(const QUuid& id) const { return const_cast<DrawingModel*>(this)->sheetOf(id); }

bool sameInput(const DrawingModel& a, const DrawingModel& b) {
    return a.fileId == b.fileId && a.standard == b.standard && a.firstAngle == b.firstAngle && a.units == b.units &&
           sameInputs(a.sheets, b.sheets) && a.properties == b.properties && a.viewCount == b.viewCount &&
           a.sheetCount == b.sheetCount && a.addonData == b.addonData && a.addonFiles == b.addonFiles;
}

const std::vector<double>& preferredScales(DraftingStandard standard) {
    static const std::vector<double> iso{50,      20,      10,       5,        2,        1,         1.0 / 2,
                                         1.0 / 5, 1.0 / 10, 1.0 / 20, 1.0 / 50, 1.0 / 100, 1.0 / 200, 1.0 / 500, 1.0 / 1000};
    static const std::vector<double> ansi{40,      20,      10,       8,        4,        2,        1,
                                          1.0 / 2, 1.0 / 4, 1.0 / 8,  1.0 / 10, 1.0 / 16, 1.0 / 20, 1.0 / 40,
                                          1.0 / 100, 1.0 / 200, 1.0 / 500};
    return standard == DraftingStandard::Iso ? iso : ansi;
}

QString scaleText(double scale) {
    const auto number = [](double v) {
        const double whole = std::round(v);
        return std::abs(v - whole) < 1e-6 * v ? QString::number(static_cast<long long>(whole)) : QString::number(v, 'g', 4);
    };
    return scale >= 1.0 ? QStringLiteral("%1:1").arg(number(scale)) : QStringLiteral("1:%1").arg(number(1.0 / scale));
}

std::optional<double> scaleFrom(const QString& text) {
    static const QRegularExpression ratio(QStringLiteral(R"(^\s*([0-9]*[.,]?[0-9]+)\s*(?:[:/]\s*([0-9]*[.,]?[0-9]+))?\s*$)"));
    const QRegularExpressionMatch m = ratio.match(text);
    if (!m.hasMatch()) {
        return std::nullopt;
    }
    const auto number = [](QString s) { return s.replace(QLatin1Char(','), QLatin1Char('.')).toDouble(); };
    const double a = number(m.captured(1)), b = m.captured(2).isEmpty() ? 1.0 : number(m.captured(2));
    const double scale = b > 0.0 ? a / b : 0.0;
    return scale >= 1e-5 && scale <= 1e4 ? std::optional(scale) : std::nullopt;
}

QString nextLabel(const DrawingModel& model) {
    std::set<QString> used;
    for (const Sheet& s : model.sheets) {
        for (const View& v : s.views) {
            used.insert(v.label);
        }
    }
    static const QString letters = QStringLiteral("ABCDEFGHJKLMNPRSTUVWXYZ");
    for (int round = 0; round < 100; ++round) {
        for (const QChar c : letters) {
            const QString label = round == 0 ? QString(c) : c + QString::number(round);
            if (!used.contains(label)) {
                return label;
            }
        }
    }
    return QStringLiteral("A");
}

QUuid addView(DrawingModel& model, Sheet& sheet, View view) {
    view.name = QObject::tr("Drawing View%1").arg(++model.viewCount);
    sheet.views.push_back(std::move(view));
    return sheet.views.back().id;
}

int removeItems(DrawingModel& model, const std::vector<QUuid>& ids) {
    std::set<QUuid> gone(ids.begin(), ids.end());
    int removed = 0;
    for (Sheet& s : model.sheets) {
        for (const View& v : s.views) { // parents come first
            if (!v.parent.isNull() && gone.contains(v.parent)) {
                gone.insert(v.id);
            }
        }
        removed += static_cast<int>(std::erase_if(s.views, [&gone](const View& v) { return gone.contains(v.id); }));
        removed += static_cast<int>(std::erase_if(
            s.annotations, [&gone](const Annotation& a) { return gone.contains(a.id) || gone.contains(a.view); }));
    }
    return removed;
}

// --- Title block fields ----------------------------------------------------------------------------------

QStringList titleFields() {
    return {QStringLiteral("Title"),   QStringLiteral("PartNumber"), QStringLiteral("Revision"), QStringLiteral("Company"),
            QStringLiteral("DrawnBy"), QStringLiteral("Date"),       QStringLiteral("Material")};
}

namespace {

// "Part Number" and "PartNumber" are the same property.
QString property(const std::vector<doc::CustomProperty>& properties, const QString& name) {
    const auto key = [](QString s) { return s.remove(QLatin1Char(' ')).toLower(); };
    for (const doc::CustomProperty& p : properties) {
        if (key(p.name) == key(name)) {
            return p.value;
        }
    }
    return {};
}

} // namespace

QString withFields(const QString& text, const DrawingModel& model, const Sheet& sheet, const QString& fileName) {
    static const QRegularExpression field(QStringLiteral(R"(\{([^{}]+)\})"));
    const View* shown = nullptr; // what the sheet is about: its first model
    for (const View& v : sheet.views) {
        if (v.hasSource() && !v.file.isEmpty()) {
            shown = &v;
            break;
        }
    }
    const auto valueOf = [&](const QString& name) -> QString {
        if (const QString own = property(model.properties, name); !own.isEmpty()) {
            return own;
        }
        const doc::PartModel* part = shown ? shown->part.get() : nullptr;
        if (part) {
            if (const QString theirs = property(part->properties, name); !theirs.isEmpty()) {
                return theirs;
            }
        }
        if (name == QLatin1String("Title")) {
            const QString about = part ? property(part->properties, QStringLiteral("Description")) : QString();
            return about.isEmpty() && shown ? QFileInfo(shown->file).completeBaseName() : about;
        }
        if (name == QLatin1String("Material")) {
            return part ? part->material.name : QString();
        }
        if (name == QLatin1String("Mass")) {
            return shown && shown->mass > 0.0 ? QString::fromStdString(units::formatMass(shown->mass, model.units)) : QString();
        }
        if (name == QLatin1String("Scale")) {
            return scaleText(sheet.scale);
        }
        if (name == QLatin1String("Size")) {
            return QString::fromLatin1(sizeOf(sheet.paper).name);
        }
        if (name == QLatin1String("Units")) {
            return QString::fromLatin1(units::lengthSymbol(model.units.system));
        }
        if (name == QLatin1String("Projection")) {
            return model.firstAngle ? QObject::tr("First angle") : QObject::tr("Third angle");
        }
        if (name == QLatin1String("FileName")) {
            return fileName;
        }
        if (name == QLatin1String("SheetName")) {
            return sheet.name;
        }
        if (name == QLatin1String("Sheets")) {
            return QString::number(model.sheets.size());
        }
        if (name == QLatin1String("Sheet")) {
            for (size_t i = 0; i < model.sheets.size(); ++i) {
                if (model.sheets[i].id == sheet.id) {
                    return QString::number(i + 1);
                }
            }
        }
        if (part && name.contains(QLatin1Char('.'))) {
            for (const doc::ModelValue& v : doc::modelValues(*part)) {
                if (v.name == name) {
                    return v.kind == doc::ModelValue::Kind::Length  ? lengthText(v.value, model)
                           : v.kind == doc::ModelValue::Kind::Angle ? angleText(v.value, model)
                                                                    : QString::number(v.value);
                }
            }
        }
        if (name.contains(QLatin1Char('.'))) {
            return QStringLiteral("?"); // a value the model does not have (any more)
        }
        return {};
    };
    QString out;
    qsizetype done = 0;
    for (QRegularExpressionMatchIterator it = field.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += text.mid(done, m.capturedStart() - done) + valueOf(m.captured(1));
        done = m.capturedEnd();
    }
    return out + text.mid(done);
}

} // namespace bl::drawing
