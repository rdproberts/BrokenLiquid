#pragma once

// Bill of materials data (PLAN.md 6.8): what an assembly is made of, for the BOM window, its CSV file
// and, later, the tables of drawings.

#include "assembly/AssemblyModel.h"

#include <QString>
#include <QUuid>

#include <utility>
#include <vector>

namespace bl::assembly {

// Producers supply one record per cut. The key identifies interchangeable stock, not a file.
struct BomLength {
    QString key, description;
    double length; // mm
};

QString supplyError(const BomSupply& supply);
QString lengthPropertyError(const std::vector<doc::CustomProperty>& properties, const Units& units);

struct BomItem {
    int number = 0; // item number, from 1
    QString partNumber;  // the part's "Part Number" property; without one, the file's name
    bool numbered = false; // it is the property
    QString description; // the "Description" property, or what a connector's data say
    QString maker;       // of a connector or a component of a board; also among the properties
    QString material;
    double mass = 0.0; // of one, in grams; 0 without a material (of every part, for a sub-assembly)
    qint64 quantity = 0; // pieces only
    std::vector<double> cuts; // for items ordered by length, in mm
    QString note;
    std::shared_ptr<const kernel::Stock> stock; // one member, for its section and the drawing's balloons
    bool rest = false; // what a part has besides its stock, which has rows of its own (plates in a frame)

    bool byLength() const { return !cuts.empty(); }
    double length() const;
    QString quantityText(const Units& units) const;
    QString cutText(const Units& units) const; // "2 × 420.00 mm, 80.00 mm"
    bool onBoard = false; // what a circuit board is fitted with: the note has its references, and it has no file and no path
    QString file;
    QString configuration; // of a part with several
    bool assembly = false; // a sub-assembly
    std::vector<doc::CustomProperty> properties; // the part's other properties
    std::vector<QUuid> components; // the assembly's own components it is, or is in
    std::vector<std::vector<QUuid>> paths; // of each one counted: the component, after the ones it is inside
};

enum class BomKind {
    TopLevel,  // a sub-assembly is one item
    PartsOnly, // the parts in it are listed instead
    WithBoards, // the same, and after a circuit board what is fitted on it, each kind with its references as the note
};

// The kinds that make a difference for this assembly, with what to call them in a list to choose from. One: there is no choice.
std::vector<std::pair<BomKind, QString>> bomKinds(const AssemblyModel& model);

// One item per file and configuration, in the order the assembly first uses them. Suppressed components are not
// counted; hidden ones are. Without `weigh` every mass is 0: weighing integrates each part's volume,
// which takes long on curved parts and which a drawing's balloons and tables do not need.
std::vector<BomItem> billOfMaterials(const AssemblyModel& model, BomKind kind = BomKind::TopLevel,
                                     bool weigh = true, const std::vector<BomLength>& lengths = {});

// As a CSV table (comma, quotes where needed), with a column for every other property a part has.
QString bomCsv(const std::vector<BomItem>& items, const Units& units);

} // namespace bl::assembly
