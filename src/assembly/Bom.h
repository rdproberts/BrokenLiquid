#pragma once

// Bill of materials data (PLAN.md 6.8): what an assembly is made of, for the BOM window, its CSV file
// and, later, the tables of drawings.

#include "assembly/AssemblyModel.h"

#include <QString>
#include <QUuid>

#include <vector>

namespace bl::assembly {

struct BomItem {
    int number = 0; // item number, from 1
    QString partNumber;  // the part's "Part Number" property; without one, the file's name
    bool numbered = false; // it is the property
    QString description; // the "Description" property
    QString material;
    double mass = 0.0; // of one, in grams; 0 without a material (of every part, for a sub-assembly)
    int quantity = 0;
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
};

// One item per file and configuration, in the order the assembly first uses them. Suppressed components are not
// counted; hidden ones are. Without `weigh` every mass is 0: weighing integrates each part's volume,
// which takes long on curved parts and which a drawing's balloons and tables do not need.
std::vector<BomItem> billOfMaterials(const AssemblyModel& model, BomKind kind = BomKind::TopLevel, bool weigh = true);

// As a CSV table (comma, quotes where needed), with a column for every other property a part has.
QString bomCsv(const std::vector<BomItem>& items, const Units& units);

} // namespace bl::assembly
