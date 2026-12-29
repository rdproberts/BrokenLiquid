#pragma once

// The benchmark assemblies of PLAN.md section 12 (a hinge, a shaft in bearings with pulleys, a bench
// vice) and a large assembly for the open-time metric (PLAN.md 11.2). Each writes its part files to
// a folder and returns the assembly made of them, with its mates set as a user would set them: the
// components roughly where they go, each mate taking the alignment that moves them least.

#include "assembly/AssemblyModel.h"
#include "assembly/AssemblyRebuild.h"

#include <QString>
#include <QStringList>

#include <string>
#include <vector>

namespace bl::bench {

struct BenchAssembly {
    assembly::AssemblyModel model; // its components' files are in the folder; not rebuilt
    std::vector<std::string> problems; // a part that did not build, a face that was not found
};

// A stack of ten plates. Each sketch is projected from the plate immediately below it.
BenchAssembly linkedPlates(const QString& folder);
BenchAssembly returningPlates(const QString& folder, int count);
bool raiseStack(assembly::AssemblyModel& model, assembly::PartCache& cache);
bool changeFirstPlate(assembly::AssemblyModel& m, assembly::PartCache& cache, double width);

// Two leaves (one part file, used twice) turning on a pin: each moving part keeps one freedom.
BenchAssembly hingeAssembly(const QString& folder);
// A frame holding a shaft in two bearings, with a pulley at each end: everything turns in place.
BenchAssembly shaftAssembly(const QString& folder);
// A bench vice: base with a fixed jaw, a sliding jaw, the screw and its handle with knobs, jaw
// plates and cap screws; ten components.
BenchAssembly viceAssembly(const QString& folder);
// The vice with a screw mate (M12, 1.75 mm a turn) between its screw and the sliding jaw's bore:
// turning the handle moves the jaw.
BenchAssembly screwVice(const QString& folder);
// Three gears (pitch diameters 20, 40 and 30) on shafts in a plate, each meshing with the next, and
// a rack along X driven by the last: turning the first turns them all and moves the rack.
BenchAssembly gearTrain(const QString& folder);
// A cam and its follower on a plate: the cam (a 40 mm wide stadium, its round ends 10 apart, one on
// the shaft) turns on a shaft at the origin; the follower's 6 mm pin slides in a slot along Y (centres
// at y 20 and 45) and its 10 mm roller rides on the cam. Turning the cam lifts the follower 10 mm.
BenchAssembly camFollower(const QString& folder);
// Drive the cam from the gear train and record one revolution.
BenchAssembly drivenCam(const QString& folder);
// The vice taken apart in an exploded view, shown: the screw with its handle out to the left, the
// sliding jaw and its plate to the right, the fixed jaw's plate and cap screws up, and the cap screws
// out of the plate. Eleven explode lines.
BenchAssembly explodedVice(const QString& folder);
// Not a benchmark: two parts for the app's tutorials, a plate (80 x 50 x 10 mm, with a 12 mm hole) and a
// pin with a head that fits it. Files that are there already stay. Returns their paths; empty if one
// cannot be written.
QStringList tutorialParts(const QString& folder);
// `count` components of a few part files, in rows of pins standing in plates, all mated.
BenchAssembly largeAssembly(const QString& folder, int count);

} // namespace bl::bench
