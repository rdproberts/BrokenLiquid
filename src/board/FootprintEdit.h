#pragma once

#include "board/Component.h"

#include <functional>
#include <memory>
#include <optional>

namespace bl::sketch {
class Sketch;
}

namespace bl::board {

struct Footing;

// Edits are to a working copy. A package still describes the body after an edit,
// but no longer drives the pads. Undo restores that link as well as the drawing.
struct FootprintWork {
    Footprint drawing;
    std::optional<Package> package;
    bool detached = false;
    QString symbol;      // what its pads are compared with
    QList<PinPads> pins; // of the component it came from: pins on pads with other numbers
    QByteArray model; // copy for the library or board, shared across edits

    bool operator==(const FootprintWork&) const = default;
};

struct PadPattern {
    int columns = 1, rows = 1;
    Point pitch;
    std::optional<Point> centre; // circular, starting with the given pad
    double sweep = 360.0;
    QString prefix;
    int start = 1, step = 1;
    bool snake = false;
};

class FootprintEdit {
public:
    explicit FootprintEdit(QString name);
    const FootprintWork& work() const { return m_now; }
    const Footprint& drawing() const { return m_now.drawing; }
    const Pad& pad(int index) const;
    // Looked at before the ones that come with the program.
    void use(std::shared_ptr<const electrical::SymbolSet> symbols) { m_symbols = std::move(symbols); }
    const electrical::Symbol* symbol() const; // null: none, or it is not there
    QStringList problems() const;
    const Footing* footing() const;
    void set(FootprintWork work);
    void generate(const Package& package);
    void change(const std::function<void(Footprint&)>& edit);
    void pattern(Pad first, const PadPattern& pattern);
    // Pads and prints by their places in the lists. The mark of pin 1 is a dot of print: what happens to it happens to the
    // place it marks.
    void move(const QList<int>& pads, const QList<int>& prints, Point by);
    void remove(const QList<int>& pads, const QList<int>& prints);
    void markPinOne(Point at, bool bottom, Length width); // in place of the mark there was
    void number(const QList<int>& indices, const QString& prefix, int start, int step);
    void copy(const QList<int>& indices, Point by, bool mirrorX, bool mirrorY);
    double measure(int first, int second) const;
    void dimension(int first, int second, double distance);
    bool undo();
    bool redo();
    void save(const QString& path) const;
    void open(const QString& path);

private:
    FootprintWork m_now;
    QList<FootprintWork> m_before, m_after;
    std::shared_ptr<const electrical::SymbolSet> m_symbols;
    // How the body stands, and what it was worked out from: hundreds of balls take a while.
    mutable std::shared_ptr<const Footing> m_footing;
    mutable std::optional<Package> m_footingOf;
    mutable FootprintBody m_footingAt;
};

QList<Point> padOutline(const sketch::Sketch& sketch);
planar::Area padOpening(const Pad& pad, LayerKind layer);
} // namespace bl::board
