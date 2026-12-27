#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bl::expr {

// A value with its dimension: value × mm^length × rad^angle. Lengths are kept in mm and angles in
// radians whatever unit they were typed in.
struct Quantity {
    double value = 0.0;
    int length = 0;
    int angle = 0;

    bool plain() const { return length == 0 && angle == 0; }
};

// "a plain number", "a length", "an area", "an angle" ... for messages.
std::string describe(const Quantity& q);

struct Node;

// An arithmetic expression for equations and global variables (PLAN.md 6.4):
//   numbers with units:   40mm  2.5in  3"  1.2 m  30deg  30°  0.5rad
//   operators:            + - * / ^ and parentheses
//   functions:            sin cos tan asin acos atan atan2 sqrt abs min max round floor ceil
//   constants:            pi
//   names:                Width, Sketch1.D1, Extrude1.Depth, "Sketch 2".D1 (quoted when not a
//                         plain name)
// Plain numbers are plain numbers: "Width / 2" halves a length. Where a plain number meets a
// length (added, compared, assigned to one) it counts in the document's length unit; where it
// meets an angle it counts in degrees.
class Expression {
public:
    // Empty (valid() false) with `error` set if the text does not parse.
    static Expression parse(std::string_view text, std::string* error = nullptr);

    bool valid() const { return m_root != nullptr; }
    // The names the expression reads, each once, in order of appearance.
    const std::vector<std::string>& references() const { return m_references; }

    // Looks a name up; nullopt (with `error` set) if there is no such name or it has no value.
    using Lookup = std::function<std::optional<Quantity>(const std::string& name, std::string* error)>;
    // `lengthUnit`: mm per document length unit.
    std::optional<Quantity> evaluate(const Lookup& lookup, double lengthUnit, std::string* error = nullptr) const;

private:
    std::shared_ptr<const Node> m_root;
    std::vector<std::string> m_references;
};

// Can `name` be a global variable? Letters (or _) then letters, digits and _, and not a function,
// unit or constant name.
bool isVariableName(std::string_view name);

// Writes `name` the way an expression can read it: as is if it is a plain name or a plain name
// followed by ".Value" parts, quoted ("Sketch 2".D1) otherwise.
std::string quoteName(std::string_view owner, std::string_view rest = {});

// What has another name: a variable, which is referred to by the name itself, or a feature or sketch, whose
// values are ("oldName.Something"). One of each may have the same name.
enum class Named { Variable, Feature };

// `text` with every reference to `oldName` renamed to `newName`. Text that does not parse comes back
// unchanged.
std::string renameReferences(std::string_view text, std::string_view oldName, std::string_view newName, Named what);

// A result as the value it sets. Lengths: mm (plain numbers in the document unit); angles:
// radians (plain numbers in degrees); numbers: plain only. nullopt with `error` if the dimensions
// do not fit.
std::optional<double> asLength(const Quantity& q, double lengthUnit, std::string* error = nullptr);
std::optional<double> asAngle(const Quantity& q, std::string* error = nullptr);
std::optional<double> asNumber(const Quantity& q, std::string* error = nullptr);

} // namespace bl::expr
