#pragma once

#include "board/Library.h"
#include "electrical/SymbolEdit.h"

#include <algorithm>

namespace bl::bench {

// Exercise the same files a first visit to each component would open, without
// reusing the already populated program library.
inline int readStarter() {
    const auto library = board::Library::read(QStringLiteral(":/electrical/library"));
    if (!library->faults().empty())
        return 0;
    int complete = 0;
    for (const auto& part : library->parts()) {
        const auto whole = library->whole(*part);
        if (whole.symbol && !whole.footprints.empty() &&
            std::ranges::all_of(part->footprints, [&](const auto& choice) {
                return whole.footprints.contains(choice.footprint) &&
                       (choice.package || whole.models.contains(choice.model));
            }))
            ++complete;
    }
    return complete;
}

// TL07xx, revision W, p. 5. Same eight pins as in Make a component.
inline board::WholePart dualAmplifier() {
    const auto table =
        electrical::pinTable("Number,Name,Kind\n1,1OUT,out\n2,1IN-,in\n3,1IN+,in\n4,VCC-,power\n"
                             "5,2IN+,in\n6,2IN-,in\n7,2OUT,out\n8,VCC+,power");
    const auto package = board::starterPackages().value("SOIC-8");
    return board::withPackage(electrical::fromPins("TL072D", table), package);
}
} // namespace bl::bench
