#pragma once

#include "bench/LibraryFixture.h"
#include "board/LibraryReview.h"
#include "core/Settings.h"

#include <QTemporaryDir>

namespace bl::bench {

// One library correction affects every copy on the board. The old pad was
// 2 mm further up, with a track ending on it.
struct ReviewFixture {
    QTemporaryDir folder;
    Settings settings;
    Libraries libraries{settings, folder.filePath("Team")};
    Design design;
    QUuid library;
    QString name;

    explicit ReviewFixture(int count = 100) {
        const auto fresh = resistorFamily();
        name = fresh.part.name;
        library = libraries.save(fresh);
        auto old = libraries.entry(library)->library->whole(*libraries.entry(library)->library->find(name));
        old.part.fields[0].value = "5%";
        const auto key = old.part.footprints[0].footprint;
        auto fp = std::make_shared<Footprint>(*old.footprints.value(key));
        fp->pads[0].at.y += 2'000'000;
        old.footprints[key] = fp;
        Page page{.id = QUuid::createUuid(), .name = "Sheet"};
        for (int i = 0; i < count; ++i) {
            const auto c = take(design, old, "10k");
            const Point at{10'000'000 * (i % 10 + 1), 10'000'000 * (i / 10 + 1)};
            page.symbols.append({QUuid::createUuid(), c.id, 1, {at}});
            design.layout.placements.put({.id = QUuid::createUuid(), .component = c.id, .place = {at}});
            const auto tip = fp->pads[0].at + at;
            design.layout.tracks.put(
                {.id = QUuid::createUuid(), .from = tip, .to = tip + Point{0, 3'000'000}});
        }
        design.circuit.pages.append(page);
        settle(design);
    }

    bool matches(const LibraryReview& review) const {
        if (review.changes().size() != 1)
            return false;
        const auto& change = review.changes().first();
        int pads = 0, tracks = 0;
        for (const auto& d : change.differences) {
            pads += d.area == "pad";
            tracks += d.area == "track";
        }
        return change.problem.isEmpty() && pads == 100 && tracks == 100;
    }
};

} // namespace bl::bench
