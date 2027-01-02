#pragma once

// The board of a design in three dimensions: a part with one Board feature (ADR 0020), so that whatever works with parts works
// with boards. It is worked out from the design, which stays the only place where anything of it is kept. Parts that are alike
// share one body, and after a change only what is different is made again.
//
// Faces keep their names while the board is worked on: "top", "bottom", "H1" for a hole of the outline, and for a part its
// component's id, so that another reference, value or place does not take a mate off it.

#include "board/Component.h"
#include "board/Parts.h"
#include "doc/BoardShape.h"

#include <array>
#include <memory>
#include <optional>

namespace bl::doc {
struct PartModel;
}

namespace bl::board {

// The same in every board: what is joined to one board finds the same places on the next version of it.
const QUuid& solidFeature();
const QUuid& solidPlate();
// How a part is called in face names and Placement::key.
std::string solidKey(const Path& path, const QUuid& component);
// The part that a face belongs to, by what kernel::boardRole() says of its name; on a lead with the number of the pad below it.
// Nothing: it is the plate's.
std::optional<PinRef> partOfFace(const std::string& role);

// The bodies of packages and models, each made once.
class SolidKinds {
public:
    struct Kind {
        std::string name; // in BoardShape::bodies; empty: it has no solid, and a block may stand for it
        std::shared_ptr<const doc::BoardShape::Body> body;
        Point low, high; // of the body as it stands on the board
        Length height = 0;
        QString fault; // why it has no solid although one is given
    };
    // Looks up what a part is on the board, `as` the board took it over. `component`: null when the circuit has it no more. The
    // same footprint and choice give the same kind.
    const Kind& of(const Design& design, const Component* component, const TakenPart& as);
    std::size_t size() const { return m_kinds.size(); }

private:
    struct Source {
        std::optional<Package> package;
        QString model;
        QByteArray content;
        std::array<double, 6> place{};

        bool operator==(const Source&) const = default;
    };
    std::vector<std::pair<Source, std::unique_ptr<const Kind>>> m_kinds;
    // What was looked up before, by the design's own copies, which stay the same while nobody edits them.
    struct Known {
        std::shared_ptr<const LibraryPart> part;
        std::shared_ptr<const Footprint> footprint;
        QByteArray model;
        const Kind* kind = nullptr;
    };
    QHash<std::pair<const void*, const void*>, Known> m_known;
};

class SolidPrint;

class SolidBoard {
public:
    SolidBoard();

    // Takes over how the design is now, whose form must be worked out (settle(), followForm()). False: the part is what it was.
    bool follow(const Design& now);
    const std::shared_ptr<const doc::PartModel>& part() const { return m_part; }
    std::size_t kinds() const { return m_kinds.size(); }

private:
    std::shared_ptr<const doc::BoardShape> shapeOf();
    void printOn(doc::PartModel& part) const;

    Parts m_parts;
    SolidKinds m_kinds;
    std::shared_ptr<SolidPrint> m_print;
    std::shared_ptr<const doc::BoardShape> m_wanted, m_shape; // the second is what could be built of it
    std::optional<std::pair<QList<Component>, QMap<QString, std::shared_ptr<const LibraryPart>>>> m_listed; // what its parts list is of
    std::shared_ptr<const doc::PartModel> m_part;
};

// The part made at once, for who needs it once.
std::shared_ptr<const doc::PartModel> solidOf(const Design& design);
const Design* designOf(const doc::PartModel& part); // its source at the time it was built, if a design
// The plate alone with its vias open. `thickness`: another one than the board's.
std::shared_ptr<const doc::PartModel> drilledPlate(const Design& design, const doc::BoardShape& source, bool plated,
                                                   std::optional<Length> thickness = {});
// As an assembly uses it, with any linked sketches before the solid that follows them.
std::shared_ptr<const doc::PartModel> componentOf(const Design& design);

struct LoadedSolid {
    std::shared_ptr<const doc::PartModel> part; // null: it could not be read
    QString error;
};
LoadedSolid loadSolid(const QString& path); // of a board design file
QUuid designFileId(const QString& path);    // read without anything else of it; null: it is no board design

} // namespace bl::board
