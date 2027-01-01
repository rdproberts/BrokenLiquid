#pragma once

// Symbols of parts: what is drawn for a resistor or a gate, and where its pins are. Each is a small JSON file, so that
// people can share them and see in version control what has changed.
//
// Files give millimetres. In symbols for circuits every pin ends on the grid of 2.54 mm (kGrid), so that a wire
// drawn on it meets the pins of any symbol; what is drawn between them is free.

#include "drawing/Display.h"
#include "electrical/Page.h"

#include <QHash>

#include <map>
#include <memory>

namespace bl::electrical {

enum class SymbolStyle { Iec, Ansi };

struct SymbolShape {
    std::variant<drawing::Curve2, drawing::Label, std::vector<drawing::P2>> shape; // a filled polygon last
    bool dashed = false; // what is moved together, by a coil for example
};

// Where a text of the part goes: "reference", "value", or the name of one of its own fields. It stays level when the
// symbol is turned.
struct SymbolField {
    QString name;
    drawing::P2 at; // baseline
    drawing::TextAlign align = drawing::TextAlign::Centre;
    double height = 1.8;
};

struct SymbolUnit {
    QString name;
    QList<Pin> pins;
    bool pinNumbers = true, pinNames = true; // whether they are drawn
    std::vector<SymbolShape> iec, ansi;      // one may be missing: then the other serves for both styles
    QList<SymbolField> fields;

    const std::vector<SymbolShape>& drawing(SymbolStyle style) const;
};

struct Symbol {
    QString name;  // of the file: "resistor"
    QString title; // "Resistor"
    QString prefix; // of the references: "R"
    QStringList words; // to find it by, besides the title
    bool supply = false; // its value is the name of a net
    QList<SymbolUnit> units; // the parts it is drawn in, one at least
};

inline constexpr double kPinText = 1.27;                     // height of numbers and names
inline constexpr std::int64_t kSymbolLimit = 200 * planar::kPerMm; // the furthest anything is from the origin

// One unit as it is drawn on a page. `texts`: what stands for "reference", "value" and other fields; parts with
// several units get the unit's letter after the reference. With `moved` these texts are things of their own on the page
// (see textId), and those named in it are where it says.
std::vector<drawing::Item> itemsOf(const Symbol& symbol, int unit, SymbolStyle style, const Pose& pose,
                                   const QHash<QString, QString>& texts, const QUuid& owner = {},
                                   const QList<MovedText>* moved = nullptr);
QUuid textId(const QUuid& symbol, const QString& field); // the same every time, so that nobody has to store it
// How to keep a text of a unit where it is shown now.
MovedText movedText(const SymbolUnit& unit, SymbolStyle style, const Pose& pose, const QString& field, const drawing::Label& now);
// What the drawing and the pins of a unit take up, texts left out.
drawing::Box2 boxOf(const SymbolUnit& unit, SymbolStyle style);
QString unitLetters(int unit); // A, B, ..., Z, AA, ...

// What is wrong with a symbol, in plain words: pins off the grid, doubled numbers, pins that do not reach the drawing or
// are drawn over, texts across lines or each other.
QStringList faultsOf(const Symbol& symbol);
// Texts of a drawn unit that touch a line or another text.
QStringList clashesOf(const std::vector<drawing::Item>& items);

inline constexpr int kSymbolSchema = 1;
nlohmann::json toJson(const Symbol& symbol);
Symbol symbolFrom(const nlohmann::json& j); // throws std::runtime_error with the reason
QByteArray fileOf(const Symbol& symbol);    // JSON with a line for each pin and shape
Symbol loadSymbol(const QString& path);     // throws std::runtime_error with the file's name and the reason

// Symbols by name.
class SymbolSet : public PinSource {
public:
    void add(Symbol symbol); // in place of one with its name
    void remove(const QString& name) { m_symbols.erase(name); }
    const Symbol* find(const QString& name) const;
    QStringList names() const; // in the alphabet's order
    std::span<const Pin> pins(const QString& symbol, int unit) const override;

private:
    std::map<QString, std::shared_ptr<const Symbol>> m_symbols;
};
// The ones that come with the program (resources/electrical/symbols), all drawn by us.
const SymbolSet& standardSymbols();

} // namespace bl::electrical
