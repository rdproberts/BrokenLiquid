#pragma once

#include "board/FootprintEdit.h"
#include "board/PackageForm.h"
#include "doc/FindPins.h"

namespace bl::board {

struct PinBank {
    QString title;
    QList<int> ends; // indices in the model
    QStringList numbers;
};
struct PinModel {
    QString source, file;
    QByteArray bytes;
    std::vector<TopoDS_Shape> shapes;
    std::vector<doc::PinEnd> ends;
    QList<PinBank> banks;
};
PinModel readPinModel(const QString& path);
PinModel pinModelOf(const doc::PartModel& part);
struct PickedEnd {
    int index;
    QString number;           // corresponding pad, empty for a locating peg
    std::optional<bool> flat; // otherwise infer from the contact face
};

// The first two picks align with the pads of those numbers. With new
// pads the first contact is the origin and the second points along X.
FootprintWork fitModel(const FootprintWork& work, const PinModel& model, const QList<PickedEnd>& picks,
                       bool makePads, Density density = Density::Normal);
// Pads, courtyard and prints for the pins of footprint.seat, where its body stands now.
void drawLands(Footprint& footprint);
planar::Ring envelope(planar::Ring points); // the convex outline round them
struct ModelChange {
    FootprintWork work;
    QStringList notes;
};
ModelChange refreshModel(const FootprintWork& work);

struct SeatCheck {
    Footing footing;
    QStringList problems, spaces;
};
SeatCheck checkSeat(const Footprint& footprint);
void applyModel(Design& design, const FootprintWork& work);
void addModel(WholePart& whole, const FootprintWork& work);
// The footprint in a library, and its model for every component that uses it.
void saveModel(const QString& folder, const FootprintWork& work);

} // namespace bl::board
