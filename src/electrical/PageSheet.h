#pragma once

// The paper of a page: its border and title block, which are those of drawings (src/drawing).

#include "electrical/Symbol.h"

#include <vector>

namespace bl::electrical {

// How all pages of a design are drawn.
struct Drafting {
    SymbolStyle symbols = SymbolStyle::Iec;
    drawing::DraftingStandard standard = drawing::DraftingStandard::Iso; // of borders and title blocks
    std::vector<doc::CustomProperty> title; // what the title blocks say: "Title", "DrawnBy", ... (drawing::titleFields())

    bool operator==(const Drafting&) const = default;
};
Drafting draftingBy(drawing::DraftingStandard standard); // with the symbols that go with it
drawing::Paper usualPaper(drawing::DraftingStandard standard); // of a new page
drawing::SheetFormat formatOf(const Page& page, drawing::DraftingStandard standard); // its own border and title block, or the standard's

// The page as a sheet of a drawing with nothing on it, one of `pages`: what drawing's dialogs and templates work on.
drawing::DrawingModel sheetsOf(const QList<Page>& pages, const Drafting& drafting, const Units& units);
// Takes back what such a dialog changed of the page with this number, counted from 0, and of all.
void takeSheet(QList<Page>& pages, Drafting& drafting, const drawing::DrawingModel& model, int number);
// The paper of the page with this number, counted from 0, with its border and title block filled in.
drawing::Display paperOf(const QList<Page>& pages, int number, const Drafting& drafting, const Units& units, const QString& fileName);

nlohmann::json toJson(const Drafting& drafting);
Drafting draftingFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::electrical
