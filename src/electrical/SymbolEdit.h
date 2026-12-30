#pragma once

#include "electrical/Symbol.h"

namespace bl::electrical {

// The pins of a chip as people copy them from a data sheet: one row for each, and which column is what.
struct PinTable {
    QList<QStringList> rows;
    int number = 0, name = 1, kind = -1, unit = -1;
    bool heading = false;
    bool supplyApart = false; // supply and ground pins get a unit of their own, unless the table names one
};

PinTable pinTable(const QString& text);                // guesses the columns. Throws std::invalid_argument with the reason
QString busOf(const QString& name);                    // "D" for "D7" and "D[7]"
std::optional<PinKind> tableKind(const QString& text); // "in", "I", "pwr"
// A box with the pins around it: supplies on top, grounds below, inputs left, outputs right, buses together. Throws as above.
Symbol fromPins(const QString& name, const PinTable& table, const QString& prefix = "U");

enum class Element { Shape, Pin, Field };
struct Pick { // the shape, pin or field with this number in its list
    Element type;
    int index;
    bool operator==(const Pick&) const = default;
};
enum class Edit { Move, Copy, Turn, Mirror, AlignX, AlignY, Delete };

// A supply or ground symbol, or not any more. One needs a pin at the origin, where its wire ends, and a field that shows the name of
// its net: what is missing is added, and a pin that is elsewhere is brought there with all that is drawn.
Symbol asSupply(Symbol symbol, bool on);

// The lines of a DXF or SVG file, brought to the grid. Throws std::invalid_argument.
std::vector<SymbolShape> outlines(const QByteArray& data, bool svg);

// A move preview edits a copy. A finished drag or a pin table replaces the symbol in one step.
struct SymbolEdit {
    Symbol value;
    int unit = 0;
    SymbolStyle style = SymbolStyle::Iec;

    void apply(Symbol next);
    bool undo();
    bool redo();
    Symbol changed(QList<Pick> picks, Edit edit, Point by = {}) const;
    void transform(const QList<Pick>& picks, Edit edit, Point by = {});
    QList<Pick> group(Pick pin) const; // all pins of its bus on its side
    std::vector<SymbolShape>& shapes(Symbol& symbol) const; // of the unit and style shown

private:
    QList<Symbol> past, future;
};

} // namespace bl::electrical
