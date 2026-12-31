#include "electrical/PageSheet.h"

#include "electrical/Json.h"

namespace bl::electrical {

using drawing::DraftingStandard;

Drafting draftingBy(DraftingStandard standard) {
    return {.symbols = standard == DraftingStandard::Ansi ? SymbolStyle::Ansi : SymbolStyle::Iec, .standard = standard};
}

drawing::Paper usualPaper(DraftingStandard standard) {
    return standard == DraftingStandard::Ansi ? drawing::Paper::AnsiB : drawing::Paper::A3;
}

drawing::SheetFormat formatOf(const Page& page, DraftingStandard standard) {
    const drawing::PaperSize& size = drawing::sizeOf(page.paper);
    return page.format.it ? *page.format.it
                          : drawing::standardFormat(standard, page.portrait ? size.height : size.width, page.portrait ? size.width : size.height, true);
}

drawing::DrawingModel sheetsOf(const QList<Page>& pages, const Drafting& drafting, const Units& units) {
    drawing::DrawingModel model;
    model.standard = drafting.standard;
    model.units = units;
    model.properties = drafting.title;
    model.sheets.clear();
    for (const Page& page : pages) {
        drawing::Sheet& sheet = model.sheets.emplace_back();
        sheet.id = page.id;
        sheet.name = page.name;
        sheet.paper = page.paper;
        sheet.portrait = page.portrait;
        if (page.format.it) {
            sheet.format = *page.format.it;
        }
    }
    return model;
}

void takeSheet(QList<Page>& pages, Drafting& drafting, const drawing::DrawingModel& model, int number) {
    const drawing::Sheet& sheet = model.sheets.at(static_cast<std::size_t>(number));
    Page& page = pages[number];
    page.name = sheet.name;
    page.paper = sheet.paper;
    page.portrait = sheet.portrait;
    if (!sheet.format) {
        page.format.it.reset();
    } else if (!page.format.it || *page.format.it != *sheet.format) {
        page.format.it = std::make_shared<const drawing::SheetFormat>(*sheet.format);
    }
    drafting.standard = model.standard;
    drafting.title = model.properties;
}

drawing::Display paperOf(const QList<Page>& pages, int number, const Drafting& drafting, const Units& units, const QString& fileName) {
    drawing::DrawingModel model = sheetsOf(pages, drafting, units);
    drawing::Sheet& sheet = model.sheets.at(static_cast<std::size_t>(number));
    if (!sheet.format) {
        sheet.format = drawing::standardFormat(model.standard, sheet.width(), sheet.height(), true);
    }
    return drawing::displayOf(model, sheet, fileName);
}

nlohmann::json toJson(const Drafting& drafting) {
    using namespace files;
    json title = json::array();
    for (const doc::CustomProperty& p : drafting.title) {
        title.push_back({{"name", text(p.name)}, {"value", text(p.value)}});
    }
    return {{"symbols", drafting.symbols == SymbolStyle::Ansi ? "ansi" : "iec"},
            {"standard", drafting.standard == DraftingStandard::Ansi ? "ansi" : "iso"},
            {"title", std::move(title)}};
}

Drafting draftingFrom(const nlohmann::json& j) {
    using namespace files;
    Drafting drafting;
    drafting.symbols = value<std::string>(j, "symbols", "iec") == "ansi" ? SymbolStyle::Ansi : SymbolStyle::Iec;
    drafting.standard = value<std::string>(j, "standard", "iso") == "ansi" ? DraftingStandard::Ansi : DraftingStandard::Iso;
    each(j, "title", [&](const json& p) { drafting.title.push_back({string(p, "name"), string(p, "value")}); });
    return drafting;
}

} // namespace bl::electrical
