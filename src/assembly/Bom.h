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
    QString description; // the "Description" property
    QString material;
    double mass = 0.0; // of one, in grams; 0 without a material
    int quantity = 0;
    QString file;
    std::vector<doc::CustomProperty> properties; // the part's other properties
    std::vector<QUuid> components;
};

// One item per part file, in the order the assembly first uses them. Suppressed components are not
// counted; hidden ones are.
std::vector<BomItem> billOfMaterials(const AssemblyModel& model);

// As a CSV table (comma, quotes where needed), with a column for every other property a part has.
QString bomCsv(const std::vector<BomItem>& items, const Units& units);

} // namespace bl::assembly
