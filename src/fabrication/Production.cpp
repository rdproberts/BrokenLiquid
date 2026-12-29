#include "fabrication/Production.h"

#include "bl/Version.h"

#include <QByteArrayView>

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace bl::fabrication {
namespace {
using std::string;
using std::to_string;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

void check(Point p) {
    constexpr auto limit = planar::kLimit;
    require(-limit <= p.x && p.x <= limit && -limit <= p.y && p.y <= limit,
            "Keep board coordinates within 1000 mm of the origin.");
}

string digits(Length n, size_t places) {
    string value = to_string(n);
    require(n >= 0 && value.size() <= places, "The number will not fit in the file.");
    return string(places - value.size(), '0') + value;
}

// At least three places. Keep any finer part of the original nanometre value.
string decimal(Length n) {
    const auto positive = n < 0 ? -n : n;
    auto tail = digits(positive % planar::kPerMm, 6);
    while (tail.size() > 3 && tail.back() == '0') tail.pop_back();
    return (n < 0 ? "-" : "") + to_string(positive / planar::kPerMm) + "." + tail;
}

Length angleOf(double degrees, int scale) {
    require(std::isfinite(degrees), "Give a finite angle in degrees.");
    const auto rounded = std::llround(std::fmod(degrees, 360.0) * scale);
    const auto turn = 360LL * scale;
    return (rounded + turn) % turn;
}

// XNC Format Specification 2021.11, sections 3 and 4. Plating belongs to the file.
// https://www.ucamco.com/en/gerber/downloads
using Tools = std::map<Length, std::vector<const DrillHit*>>;

string position(Point p) { return "X" + decimal(p.x) + "Y" + decimal(p.y) + "\n"; }

string drillFile(const Tools& tools, bool plated, int layers) {
    if (tools.empty()) return {};
    require(tools.size() <= 99, "XNC allows at most 99 tool sizes per file.");
    string out = "M48\n; #@! TF.FileFunction,";
    out += plated ? "Plated,1," : "NonPlated,1,";
    out += to_string(layers) + (plated ? ",PTH\n" : ",NPTH\n");
    out += "; #@! TF.SameCoordinates\n; #@! TF.GenerationSoftware," + string(kOrgName) + "," + kAppName +
           "," + kVersion + "\nMETRIC\n";
    int index = 0;
    for (const auto& tool : tools) out += "T" + digits(++index, 2) + "C" + decimal(tool.first) + "\n";
    out += "%\nG05\n";
    index = 0;
    for (const auto& tool : tools) {
        out += "T" + digits(++index, 2) + "\n";
        for (const auto* hit : tool.second) {
            if (hit->end) {
                out += "G00" + position(hit->start) + "M15\nG01" + position(*hit->end) + "M16\nG05\n";
            } else {
                out += position(hit->start);
            }
        }
    }
    return out + "M30\n";
}

string csv(const string& s) {
    require(s.find('\0') == string::npos && QByteArrayView(s.data(), qsizetype(s.size())).isValidUtf8(),
            "Use UTF-8 text in the placement table.");
    if (s.find_first_of(",\"\r\n") == string::npos) return s;
    string result = "\"";
    for (char c : s) {
        if (c == '"') result += '"';
        result += c;
    }
    return result + '"';
}

string cell(const Placement& part, const PlacementTable& format, Field field) {
    switch (field) {
    case Field::Reference: return part.reference;
    case Field::Value: return part.value;
    case Field::Package: return part.package;
    case Field::X: return decimal(part.at.x - format.origin.x);
    case Field::Y: return decimal(part.at.y - format.origin.y);
    case Field::Angle: {
        const bool reverse = part.bottom && format.bottom == BottomAngle::FaceOn;
        return decimal(angleOf(reverse ? -part.angle : part.angle, 1'000'000));
    }
    case Field::Side: return part.bottom ? format.bottomName : format.topName;
    }
    throw std::invalid_argument("Unknown placement column.");
}

// IPC-D-356A Netlist Format, header parameters and standard electrical test records.
// https://www.scribd.com/document/453923049/ipc-356a-net-list
string padded(const string& text, size_t width) {
    if (text.size() > width) {
        throw std::invalid_argument(text + " is too long for the test file: it has room for " + to_string(width) + " characters.");
    }
    return text + string(width - text.size(), ' ');
}

bool printable(unsigned char c) { return c >= 33 && c <= 126; }

void identifier(const string& s) {
    if (s.empty() || !std::ranges::all_of(s, printable)) {
        throw std::invalid_argument("The test file takes letters, digits and signs of ASCII without spaces, not \"" + s + "\".");
    }
}

// The name in full beside its alias, for people. The records use the alias.
string readable(const string& net) {
    string result;
    for (const unsigned char c : net) {
        if ((c & 0xC0) == 0x80) continue; // the rest of a character of several bytes
        result += printable(c) ? char(c) : '_';
    }
    return result.substr(0, 58);
}

Length microns(Length length) {
    return length < 0 ? -((-length + 500) / 1000) : (length + 500) / 1000;
}

// Four digits of micrometres. A wider pad is given as wide as can be said: the probe meets its middle.
string dimension(Length length) {
    require(length >= 0 && length <= planar::kLimit && (!length || microns(length)),
            "Check the feature size. The test file uses whole micrometres.");
    return digits(std::min(microns(length), Length(9999)), 4);
}

string coordinate(Length length) {
    const auto value = microns(length);
    return value < 0 ? "-" + digits(-value, 6) : "+" + digits(value, 6);
}

string record(const TestPoint& p, const string& net, int layers) {
    check(p.at);
    require(p.size.x > 0 && p.size.y >= 0, "Give the test pad a size.");
    require(p.hole || (p.plated && p.access != Access::Both), "Give a surface pad its side.");
    require(!p.via || (p.hole && p.plated && p.reference.empty() && p.pin.empty()),
            "A through via needs a plated hole and has no component or pin.");
    if (!p.via) {
        identifier(p.reference);
        identifier(p.pin);
    }
    string line = !p.plated ? "367" : p.hole ? "317" : "327";
    line += padded(net, 14) + "   ";
    line += p.via ? "VIA        M" : padded(p.reference, 6) + "-" + padded(p.pin, 4) + " ";
    line += p.hole ? "D" + dimension(p.hole) + (p.plated ? "P" : "U") : "      ";
    line += "A" + digits(p.access == Access::Both ? 0 : p.access == Access::Top ? 1 : layers, 2);
    line += "X" + coordinate(p.at.x) + "Y" + coordinate(p.at.y);
    line += "X" + dimension(p.size.x) + "Y" + dimension(p.size.y) + "R" + digits(angleOf(p.angle, 1), 3);
    line += " S" + to_string(int(p.topMask) + 2 * int(p.bottomMask));
    return line;
}

} // namespace

DrillFiles writeDrills(std::span<const DrillHit> holes, int copperLayers) {
    require(copperLayers > 0, "Give the number of copper layers.");
    Tools plated, unplated;
    for (const auto& hole : holes) {
        check(hole.start);
        require(0 < hole.diameter && hole.diameter <= planar::kLimit, "Check the drill diameter.");
        if (hole.end) {
            check(*hole.end);
            require(hole.start != *hole.end, "Give the slot two different ends.");
        }
        (hole.plated ? plated : unplated)[hole.diameter].push_back(&hole);
    }
    return {drillFile(plated, true, copperLayers), drillFile(unplated, false, copperLayers)};
}

PlacementTable referenceValuePackage() {
    using enum Field;
    return {{{Reference, "Reference"}, {Value, "Value"}, {Package, "Package"}, {X, "X"}, {Y, "Y"},
             {Angle, "Angle"}, {Side, "Side"}}};
}

PlacementTable designatorMidLayer() {
    using enum Field;
    return {{{Reference, "Designator"}, {X, "Mid X"}, {Y, "Mid Y"}, {Side, "Layer"}, {Angle, "Rotation"}}};
}

string writePlacements(std::span<const Placement> parts, const PlacementTable& format) {
    require(!format.columns.empty(), "Choose at least one placement column.");
    check(format.origin);
    string out;
    const auto row = [&](const Placement* part) {
        bool first = true;
        for (const auto& column : format.columns) {
            if (!first) out += ',';
            out += csv(part ? cell(*part, format, column.field) : column.heading);
            first = false;
        }
        out += "\r\n";
    };
    row(nullptr);
    for (const auto& part : parts) {
        check(part.at);
        row(&part);
    }
    return out;
}

string writeTestNetlist(std::span<const TestPoint> points, int copperLayers) {
    require(copperLayers >= 1 && copperLayers <= 99, "The test file needs 1 to 99 copper layers.");
    string out;
    const auto line = [&](const string& value) { out += padded(value, 80) + "\r\n"; };
    line("P  VER   IPC-D-356A");
    line("P  UNITS CUST 1");
    line("P  IMAGE PRIMARY");

    // An alias is NNAME and five characters, and the records have it in place of the name. A net that is called like
    // an alias, or like the mark for no net, gets one too, so that no two are the same.
    std::map<string, string> aliases;
    for (const auto& p : points) {
        const bool fits = p.net.size() <= 14 && std::ranges::all_of(p.net, printable) && p.net != "N/C" &&
                          !p.net.starts_with("NNAME");
        if (!p.net.empty() && !fits) aliases.try_emplace(p.net);
    }
    int index = 0;
    for (auto& [net, alias] : aliases) {
        alias = "NNAME" + digits(++index, 5);
        line("P  " + alias + " " + readable(net));
    }
    for (const auto& p : points) {
        const auto found = aliases.find(p.net);
        line(record(p, p.net.empty() ? "N/C" : found == aliases.end() ? p.net : found->second, copperLayers));
    }
    line("999");
    return out;
}

} // namespace bl::fabrication
