#include "fabrication/Gerber.h"

#include "bl/Version.h"

#include <QByteArrayView>
#include <QDateTime>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace bl::fabrication::gerber {
namespace {

// Gerber Layer Format Specification 2026.05, sections 3–5, and Gerber Job
// Format 2020.08, section 2. See https://www.ucamco.com/en/gerber/downloads
using std::string;
using std::to_string;
using Json = nlohmann::json;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

string function(const File& file) {
    const string side = file.side == Side::Top ? "Top" : file.side == Side::Bottom ? "Bot" : "Inr";
    if (file.kind == LayerKind::Copper) {
        require(file.number > 0, "Number copper layers from one.");
        return "Copper,L" + to_string(file.number) + "," + side;
    }
    if (file.kind == LayerKind::Profile) return file.plated ? "Profile,P" : "Profile,NP";
    require(file.side != Side::Inner, "Choose the top or bottom for a surface layer.");
    if (file.kind == LayerKind::Legend) return "Legend," + side;
    if (file.kind == LayerKind::Paste) return "Paste," + side;
    return "Soldermask," + side;
}

string polarity(const File& file) { return file.negative ? "Negative" : "Positive"; }

string apertureAttribute(Use use) {
    static constexpr std::array values{"", "ComponentPad", "SMDPad,CuDef", "SMDPad,SMDef", "ViaPad",
                                       "Conductor", "Profile", "NonConductor"};
    return use == Use::None ? "" : string("%TA.AperFunction,") + values.at(size_t(use)) + "*%\n";
}

void utf8(const string& s) {
    require(QByteArrayView(s.data(), static_cast<qsizetype>(s.size())).isValidUtf8(), "Expected UTF-8 text.");
}

string field(const string& s) {
    utf8(s);
    string result;
    constexpr char hex[] = "0123456789ABCDEF";
    for (const unsigned char c : s) {
        if (c == '%' || c == '*' || c == ',' || c == '\\' || c < 32 || c == 127) {
            result += "\\u00";
            result += hex[c >> 4];
            result += hex[c & 15];
        } else {
            result += static_cast<char>(c);
        }
    }
    return result;
}

void date(const string& value) {
    const auto stamp = QDateTime::fromString(QString::fromStdString(value), Qt::ISODate);
    require(stamp.isValid() && stamp.timeSpec() != Qt::LocalTime && value.size() >= 20 &&
                value[10] == 'T' && value[16] == ':',
            "Use an ISO date and time including the time zone.");
}

string angleText(double degrees) {
    require(std::isfinite(degrees), "Check the flash angle.");
    char digits[384];
    const auto result = std::to_chars(digits, digits + sizeof(digits), degrees, std::chars_format::fixed);
    require(result.ec == std::errc{}, "Invalid flash angle.");
    return {digits, result.ptr};
}

void check(Length n) {
    require(n > -10'000'000'000 && n < 10'000'000'000, "Coordinate exceeds the 4.6 file format.");
}

string mm(Length n) {
    check(n);
    const auto v = std::abs(n);
    return (n < 0 ? "-" : "") + to_string(v / planar::kPerMm) + "." +
           to_string(planar::kPerMm + v % planar::kPerMm).substr(1);
}

string axes(Point p, char x = 'X', char y = 'Y') {
    check(p.x);
    check(p.y);
    return x + to_string(p.x) + y + to_string(p.y);
}

string outline(const planar::Ring& points) {
    string s = "G01*\nG36*\n" + axes(points.front()) + "D02*\n";
    for (size_t i = 1; i <= points.size(); ++i) s += axes(points[i % points.size()]) + "D01*\n";
    return s + "G37*\n";
}

// Return standard modifiers, a macro body, or a block for a polygon beyond
// the outline primitive's 5,000 vertex limit. Names are assigned at first use.
struct Tool {
    enum Kind { Standard, Macro, Block } kind;
    string text;
    auto operator<=>(const Tool&) const = default;
};

Tool tool(Circle c) {
    require(c.diameter >= 0, "Aperture diameter cannot be negative.");
    return {Tool::Standard, "C," + mm(c.diameter)};
}

Tool box(Point size, char shape) {
    require(size.x > 0 && size.y > 0, "Aperture dimensions must be positive.");
    return {Tool::Standard, string(1, shape) + "," + mm(size.x) + "X" + mm(size.y)};
}

Tool tool(Rectangle r) { return box(r.size, 'R'); }
Tool tool(Obround r) { return box(r.size, 'O'); }

Tool tool(Rounded r) {
    if (r.radius == 0) return tool(Rectangle{r.size});
    const auto [w, h] = r.size;
    check(w);
    check(h);
    require(r.radius > 0 && r.radius <= std::min(w, h) / 2, "Corner radius does not fit the pad.");
    const auto d = 2 * r.radius;
    if (d == std::min(w, h)) return tool(Obround{r.size});

    // The two centre lines meet four discs. Leave halves as macro
    // expressions so an odd number of nm is centred without rounding.
    const auto x = w - d, y = h - d;
    string body = "21,1," + mm(x) + "," + mm(h) + ",0,0,0*\n" +
                  "21,1," + mm(w) + "," + mm(y) + ",0,0,0*\n";
    for (const auto i : {-x, x}) {
        for (const auto j : {-y, y}) {
            body += "1,1," + mm(d) + "," + mm(i) + "/2," + mm(j) + "/2,0*\n";
        }
    }
    return {Tool::Macro, body};
}

Tool tool(const Polygon& p) {
    const planar::Area shape(p.vertices);
    require(shape.rings().size() == 1, "Use one simple outline for a polygon pad.");
    const auto& ring = shape.rings().front();
    if (ring.size() > 5000) return {Tool::Block, outline(ring)};
    string body = "4,1," + to_string(ring.size());
    for (size_t i = 0; i <= ring.size(); ++i) {
        const auto v = ring[i % ring.size()];
        body += "," + mm(v.x) + "," + mm(v.y);
    }
    return {Tool::Macro, body + ",0*\n"};
}

class Writer {
public:
    string layer(const Layer& layer);

private:
    std::map<std::pair<Tool, Use>, int> m_tools;
    string m_definitions, m_body;
    string m_attributes; // of the objects that follow: written when they change, not for every object
    int m_selected = 0;
    double m_angle = 0;
    bool m_clear = false;
    Use m_default = Use::None;

    Use role(Use use) const { return use == Use::Automatic ? m_default : use; }

    void select(Tool tool, Use use);
    void transform(bool clear, double angle);
    void attributes(string now);
    void object(const Flash& flash);
    void object(const Stroke& stroke);
    void object(const Region& region);
};

void Writer::select(Tool tool, Use use) {
    const auto [it, added] = m_tools.try_emplace(std::pair{std::move(tool), use}, int(m_tools.size()) + 10);
    const auto number = it->second;
    if (added) {
        const auto& item = it->first.first;
        const auto code = to_string(number);
        const auto macro = "M" + code;
        if (item.kind == Tool::Macro) m_definitions += "%AM" + macro + "*\n" + item.text + "%\n";
        m_definitions += apertureAttribute(use);
        if (item.kind == Tool::Block) {
            m_definitions += "%ABD" + code + "*%\n" + item.text + "%AB*%\n";
        } else {
            m_definitions += "%ADD" + code + (item.kind == Tool::Macro ? macro : item.text) + "*%\n";
        }
        if (use != Use::None) m_definitions += "%TD*%\n";
    }
    if (m_selected != number) {
        m_body += "D" + to_string(number) + "*\n";
        m_selected = number;
    }
}

void Writer::transform(bool clear, double angle) {
    if (clear != m_clear) {
        m_body += clear ? "%LPC*%\n" : "%LPD*%\n";
        m_clear = clear;
    }
    if (angle != m_angle) {
        m_body += "%LR" + angleText(angle) + "*%\n";
        m_angle = angle;
    }
}

void Writer::attributes(string now) {
    if (now == m_attributes) return;
    if (!m_attributes.empty()) m_body += "%TD*%\n";
    m_body += now;
    m_attributes = std::move(now);
}

void Writer::object(const Flash& f) {
    select(std::visit([](const auto& shape) { return tool(shape); }, f.shape), role(f.attributes.use));
    transform(f.attributes.clear, f.angle);
    m_body += axes(f.at) + "D03*\n";
}

void Writer::object(const Stroke& s) {
    select(tool(Circle{s.width}), role(s.attributes.use));
    transform(s.attributes.clear, 0);
    m_body += axes(s.start) + "D02*\n";
    if (!s.centre) {
        m_body += "G01*\n" + axes(s.end) + "D01*\n";
    } else {
        const auto end = axes(s.end);
        check(s.centre->x);
        check(s.centre->y);
        const Point offset = *s.centre - s.start, tail = *s.centre - s.end;
        const auto radius = [](Point v) { return std::hypot(double(v.x), double(v.y)); };
        // Allow the two endpoints to have been rounded independently to the nm grid.
        require(offset != Point{} && tail != Point{} && std::abs(radius(offset) - radius(tail)) <= 2,
                "Arc endpoints need the same radius within two nanometres.");
        m_body += s.clockwise ? "G02*\n" : "G03*\n";
        m_body += end + axes(offset, 'I', 'J') + "D01*\n";
    }
}

void Writer::object(const Region& region) {
    for (const auto& ring : region.area.rings()) {
        // Canonical contours start at the least point. Its turn gives
        // winding without summing products over an arbitrarily long ring.
        const auto a = ring.front() - ring.back(), b = ring[1] - ring.front();
        const bool hole = a.x * b.y < a.y * b.x;
        transform(region.attributes.clear != hole, 0);
        m_body += outline(ring);
    }
}

string Writer::layer(const Layer& layer) {
    static constexpr std::array parts{"Single", "Array", "FabricationPanel", "Coupon"};
    string header = "%TF.GenerationSoftware," + string(kOrgName) + "," + kAppName + "," + kVersion + "*%\n" +
                    "%TF.Part," + string(parts.at(size_t(layer.part))) + "*%\n" +
                    "%TF.FileFunction," + function(layer.file) + "*%\n" +
                    "%TF.FilePolarity," + polarity(layer.file) + "*%\n%TF.SameCoordinates*%\n";
    if (!layer.creationDate.empty()) {
        date(layer.creationDate);
        header += "%TF.CreationDate," + field(layer.creationDate) + "*%\n";
    }
    header += "%FSLAX46Y46*%\n%MOMM*%\n";
    if (layer.file.kind == LayerKind::Copper) m_default = Use::Conductor;
    if (layer.file.kind == LayerKind::Profile) m_default = Use::Profile;
    for (const auto& entry : layer.objects) {
        const auto& a = std::visit([](const auto& item) -> const Attributes& { return item.attributes; }, entry);
        require(a.pin || a.pinFunction.empty(), "A pin function needs a pin.");
        require((!a.net && !a.pin) || layer.file.kind == LayerKind::Copper,
                "Use net and pin attributes on copper.");
        string text;
        if (a.net) text += "%TO.N," + field(*a.net) + "*%\n";
        if (a.pin) {
            require(!a.component.empty(), "A pin needs a component reference.");
            text += "%TO.P," + field(a.component) + "," + field(*a.pin);
            if (!a.pinFunction.empty()) text += "," + field(a.pinFunction);
            text += "*%\n";
        } else if (!a.component.empty()) {
            text += "%TO.C," + field(a.component) + "*%\n";
        }
        // A region has no aperture that could say what it is for.
        if (std::holds_alternative<Region>(entry)) text += apertureAttribute(role(a.use));
        attributes(std::move(text));
        std::visit([&](const auto& item) { object(item); }, entry);
    }
    attributes({});
    return header + m_definitions + "G75*\n" + m_body + "M02*\n";
}

} // namespace

std::string write(const Layer& layer) { return Writer{}.layer(layer); }

std::string writeJob(const Job& job) {
    require(job.size.x > 0 && job.size.y > 0 && job.thickness > 0, "Check board size and thickness.");
    Json result;
    result["Header"]["GenerationSoftware"] = {{"Vendor", kOrgName}, {"Application", kAppName}, {"Version", kVersion}};
    if (!job.creationDate.empty()) {
        date(job.creationDate);
        result["Header"]["CreationDate"] = job.creationDate;
    }
    auto& stack = result["MaterialStackup"] = Json::array();
    int copper = 0;
    for (const auto& layer : job.stack) {
        utf8(layer.type);
        utf8(layer.material);
        require(!layer.type.empty(), "A stack layer needs a material type.");
        if (layer.type == "Copper") ++copper;
        Json item{{"Type", layer.type}};
        if (layer.thickness) {
            require(*layer.thickness > 0, "Layer thickness must be positive.");
            item["Thickness"] = planar::toMm(*layer.thickness);
        }
        if (!layer.material.empty()) item["Material"] = layer.material;
        stack.push_back(std::move(item));
    }
    require(copper > 0, "Include the copper layers in the job.");
    auto& general = result["GeneralSpecs"];
    general["Size"] = {{"X", planar::toMm(job.size.x)}, {"Y", planar::toMm(job.size.y)}};
    general["LayerNumber"] = copper;
    general["BoardThickness"] = planar::toMm(job.thickness);
    utf8(job.finish);
    if (!job.finish.empty()) general["Finish"] = job.finish;
    auto& files = result["FilesAttributes"] = Json::array();
    for (const auto& entry : job.files) {
        utf8(entry.path);
        require(!entry.path.empty(), "Give each Gerber layer a file name.");
        require(entry.file.kind != LayerKind::Copper || entry.file.number <= copper,
                "Copper file number exceeds the layer count.");
        files.push_back({{"Path", entry.path}, {"FileFunction", function(entry.file)},
                         {"FilePolarity", polarity(entry.file)}});
    }
    return result.dump(2) + "\n";
}

} // namespace bl::fabrication::gerber
