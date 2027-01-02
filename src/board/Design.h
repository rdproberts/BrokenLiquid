#pragma once

// All of a board design as its document and its file have it: the circuit, the layout, and copies of the components, symbols,
// footprints and models it uses, so that it opens the same in ten years and on another computer (ADR 0017). Copies of a design
// share what has not changed.

#include "board/Circuit.h"
#include "board/CircuitRules.h"
#include "board/Form.h"
#include "board/Layout.h"
#include "board/PartsSetup.h"
#include "core/SharedBlocks.h"
#include "core/Units.h"
#include "core/UndoHistory.h"
#include "doc/BoardWay.h"
#include "electrical/PageSheet.h"

#include <QByteArray>
#include <QImage>
#include <QMap>

#include <memory>

namespace bl::board {

struct FootprintChoice;
struct LibraryPart; // Component.h
struct PageMark;    // PageMarks.h
struct Filling;     // Filling.h
using Fillings = QHash<QUuid, std::shared_ptr<const Filling>>; // by the copper area

struct Design {
    Units units;
    QUuid fileId = QUuid::createUuid();
    electrical::Drafting drafting; // of all pages
    Circuit circuit;
    Layout layout;
    Form form; // the outline and the keep-outs, as sketches
    Rules rules = startingRules();
    CircuitRules circuitRules; // of the electrical check
    PartsSetup list; // what the parts list shows
    QMap<std::pair<QUuid, QUuid>, QString> fits; // placement pairs ignored by the 3D check and why
    QMap<QString, doc::BoardWay> connectors; // what somebody has put right about a part being one, by solidKey() (SolidBoard.h)
    std::shared_ptr<const electrical::SymbolSet> symbols = std::make_shared<const electrical::SymbolSet>();
    QMap<QString, std::shared_ptr<const Footprint>> footprints; // by name
    QMap<QString, std::shared_ptr<const LibraryPart>> parts;
    QMap<QString, QByteArray> models; // files with 3D bodies: parts or STEP
    Fillings fillings; // what the copper areas were last filled with: worked out, and no input

    void keep(electrical::Symbol symbol); // in place of one with its name
    void keep(Footprint footprint);
    // Which pin is which pad, for the footprint the part has; null: the numbers are the same.
    const FootprintChoice* choiceOf(const Component& component) const;
};
// Whether they are the same but for the nets, which follow from the rest, and the file's id.
bool sameInput(const Design& a, const Design& b);
bool sameCircuit(const Design& a, const Design& b); // of that, only what the nets follow from

struct Drawn {
    QList<OpenPin> open;
    QHash<QUuid, QUuid> replaced;
    QList<Finding> findings;
    QMultiHash<QUuid, QUuid> wireNets;
    std::vector<DrawnName> names;
    std::vector<BusGap> gaps;
};
// Works out the nets of a changed design (see connect()) and takes them into its circuit. What is on the board stays as it is: it
// holds on to what it had from the circuit (Taken.h), and an update brings it up to date (LayoutUpdate.h). The form is worked out too.
Drawn settle(Design& design);

// Takes a page out, with the components that are drawn nowhere else. False when it is not there, or the last one.
bool deletePage(Circuit& circuit, const QUuid& page);

// The next free one: "R3" after R1 and R2. On a page whose references start with 201, "R203". See Numbering.h.
QString nextReference(const Circuit& circuit, const QString& prefix, const QUuid& page = {});

struct NamedNet {
    QString name;
    int pins = 0;
    QUuid id;
};
QList<NamedNet> netsByName(const Circuit& circuit); // as people sort them: D2 before D10

// What is drawn on a page, in millimetres. The texts of symbols are things of their own: see electrical::textId.
std::vector<drawing::Item> itemsOf(const Design& design, const Page& page, electrical::SymbolStyle style);
// The same on its paper, with border and title block, and with marks where its signals go on (PageMarks.h). `page` counts from 0.
drawing::Display displayOf(const Design& design, int page, const QString& fileName);
drawing::Display displayOf(const Design& design, int page, const QString& fileName, const std::vector<PageMark>& marks); // that are known
// The first page that has something on it, as large as that, its longer side `pixels` long. Null if none has.
QImage pictureOf(const Design& design, int pixels);
QByteArray thumbnailOf(const Design& design); // the same as a small PNG; empty if there is nothing

} // namespace bl::board

namespace bl {

// A step of a board's undo history: it shares the long lists with the step next to it, block by block. Pages are Qt lists, whose
// copies share what was not touched, and the layout's lists share by themselves.
template <>
class Snapshot<board::Design> {
public:
    Snapshot(board::Design design, const Snapshot* like)
        : m_components(design.circuit.components, like ? &like->m_components : nullptr),
          m_nets(design.circuit.nets, like ? &like->m_nets : nullptr) {
        design.circuit.components = QList<board::Component>(); // not `= {}`: that empties the list and keeps its memory
        design.circuit.nets = QList<board::Net>();
        design.fillings = {};
        m_rest = std::move(design);
    }
    board::Design model() const {
        board::Design design = m_rest;
        design.circuit.components = m_components.list();
        design.circuit.nets = m_nets.list();
        return design;
    }

private:
    SharedBlocks<QList<board::Component>> m_components;
    SharedBlocks<QList<board::Net>> m_nets;
    board::Design m_rest;
};

} // namespace bl
