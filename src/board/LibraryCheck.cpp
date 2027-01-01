#include "board/BodyModel.h"
#include "board/FootprintEdit.h"
#include "board/LibraryReview.h"
#include "board/PackageForm.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <QDir>
#include <TopExp_Explorer.hxx>
#include <algorithm>

namespace bl::board {
namespace {

// What can be told of a model: where it stands and how large it is. Which of its solids is a lead, or a mark for
// pin 1, it does not say.
QStringList externalBody(const Footprint& footprint, const QString& file, const QByteArray& bytes) {
    const auto location = TopLoc_Location(poseOf(footprint.body));
    Footing footing;
    double greatest = 0, bottom = 0;
    for (const auto& piece : modelPieces(file, bytes)) {
        for (TopExp_Explorer it(piece.shape, TopAbs_SOLID); it.More(); it.Next()) {
            Bnd_Box box;
            BRepBndLib::AddOptimal(it.Current().Moved(location), box, false, false);
            if (box.IsVoid())
                continue;
            auto a = box.CornerMin(), b = box.CornerMax();
            footing.extent.add({planar::fromMm(a.X()), planar::fromMm(a.Y())});
            footing.extent.add({planar::fromMm(b.X()), planar::fromMm(b.Y())});
            const auto area = (b.X() - a.X()) * (b.Y() - a.Y());
            if (area > greatest) {
                greatest = area;
                bottom = a.Z();
            }
        }
    }
    if (!greatest)
        return {QObject::tr("The model has no solid body.")};
    auto outline = footprint;
    outline.pads.clear(); // the model has no named leads
    QStringList out = faultsOf(outline, footing);
    // Look at the housing. With holes, leads and pegs may go through the board, and be one solid with it.
    if (bottom < -.01 && std::ranges::none_of(footprint.pads, [](const auto& pad) { return pad.hole.has_value(); }))
        out << QObject::tr("The widest solid of the 3D body is %1 mm deep in the board.").arg(-bottom, 0, 'f', 2);
    // Many models are a housing without leads, and so between the pads.
    planar::Bounds pads;
    for (const auto& pad : footprint.pads)
        pads.add(pad.at);
    const auto& body = footing.extent;
    if (!pads.empty() && (body.high.x < pads.low.x || body.low.x > pads.high.x || body.high.y < pads.low.y ||
                          body.low.y > pads.high.y))
        out << QObject::tr("The 3D body is away from its pads.");
    return out;
}

void inspect(LibraryIssues& result, const WholePart& whole, bool drawingOnly = false) {
    const auto& part = whole.part;
    auto add = [&](const QString& area, const QString& item, const QStringList& reasons) {
        for (const auto& reason : reasons)
            result.append(LibraryIssue{part.name, area, item, reason});
    };
    // The component table checks both directions, including deliberately unconnected pads.
    if (!drawingOnly && part.footprints.isEmpty())
        add("component", part.name, faultsOf(whole));
    QSet<QString> reported;
    for (const auto& choice : part.footprints) {
        auto single = whole;
        single.part.footprints = {choice};
        for (const auto& reason : faultsOf(single)) {
            if (!reported.contains(reason))
                add("component", choice.footprint, {reason});
            reported.insert(reason);
        }
    }
    if (whole.symbol)
        add("symbol", part.symbol, electrical::faultsOf(*whole.symbol));
    QSet<QString> seen;
    for (const auto& field : part.fields) {
        if (seen.contains(field.name.toCaseFolded()))
            add("fields", field.name, {QObject::tr("This field name is used twice.")});
        seen.insert(field.name.toCaseFolded());
    }
    seen.clear();
    for (const auto& choice : part.footprints) {
        const auto& name = choice.footprint;
        if (seen.contains(name.toCaseFolded()))
            add("footprint", name, {QObject::tr("This footprint name is used twice.")});
        seen.insert(name.toCaseFolded());
        const auto fp = whole.footprints.value(name);
        if (!fp)
            continue;
        try {
            FootprintEdit edit(name);
            edit.set({.drawing = *fp, .package = choice.package, .detached = true});
            add("footprint", name, edit.problems());
            if (const auto* feet = edit.footing()) {
                // Strips of pins have no mark themselves: there the board says which is the first.
                if ((fp->pads.size() > 2 || choice.package->polarised) && !feet->marked &&
                    choice.package->kind != PackageKind::Header)
                    add("body", name, {QObject::tr("The body has no mark for pin 1.")});
                if (choice.package->polarised && fp->pads.size() <= 2 && !fp->pinOne)
                    add("footprint", name, {QObject::tr("There is no mark for pin 1.")});
                if (feet->sunk)
                    add("body", name, {QObject::tr("The body is sunk into the board.")});
            } else if (whole.models.contains(choice.model)) {
                add("body", name, externalBody(*fp, choice.model, whole.models.value(choice.model)));
            }
        } catch (const std::exception& e) {
            add("footprint", name, {QString::fromUtf8(e.what())});
        }
    }
}

} // namespace

LibraryIssues checkPart(const WholePart& whole) {
    LibraryIssues out;
    inspect(out, whole);
    return out;
}

LibraryIssues checkLibrary(const Library& library) {
    LibraryIssues out;
    auto messages = library.faults();
    if (!library.problem().isEmpty())
        messages << library.problem();
    for (const auto& message : messages)
        out.append(LibraryIssue{{}, "library", library.folder(), message});
    QSet<QString> names;
    for (const auto& part : library.parts()) {
        auto key = part->name.toCaseFolded();
        if (names.contains(key))
            out.append(LibraryIssue{part->name, "component", part->name,
                                    QObject::tr("Another component has this name.")});
        names.insert(key);
        if (!part->partFile.isEmpty() &&
            !QFileInfo::exists(QDir(library.folder()).absoluteFilePath(part->partFile)))
            out.append(LibraryIssue{part->name, "file", part->partFile,
                                    QObject::tr("The mechanical part file is missing.")});
        inspect(out, library.whole(*part), library.readOnly() && part->footprints.empty());
    }
    return out;
}

LibraryIssues checkCopies(const Design& design) {
    LibraryIssues out;
    QSet<QString> footprints, symbols;
    for (const auto& part : design.parts) {
        inspect(out, wholePart(design, *part));
        symbols.insert(part->symbol);
        for (const auto& choice : part->footprints)
            footprints.insert(choice.footprint);
    }
    for (const auto& component : design.circuit.components) {
        if (component.part.isEmpty() && !component.footprint.isEmpty()) {
            if (auto fp = design.footprints.value(component.footprint)) {
                FootprintEdit edit(fp->name);
                edit.use(design.symbols);
                try {
                    edit.set({.drawing = *fp, .symbol = component.symbol});
                    for (const auto& reason : edit.problems())
                        out.append(LibraryIssue{component.reference, "footprint", fp->name, reason});
                    footprints.insert(fp->name);
                } catch (const std::exception& e) {
                    out.append(LibraryIssue{component.reference, "footprint", fp->name,
                                            QString::fromUtf8(e.what())});
                }
            }
        }
        if (!component.part.isEmpty() && !design.parts.contains(component.part))
            out.append(LibraryIssue{component.reference, "component", component.part,
                                    QObject::tr("The design has no copy of this component.")});
        if (!symbols.contains(component.symbol)) {
            const auto* symbol = design.symbols->find(component.symbol);
            if (!symbol)
                out.append(LibraryIssue{component.reference, "symbol", component.symbol,
                                        QObject::tr("The symbol is missing.")});
            else
                for (const auto& reason : electrical::faultsOf(*symbol))
                    out.append(LibraryIssue{component.reference, "symbol", component.symbol, reason});
            symbols.insert(component.symbol);
        }
        if (!component.footprint.isEmpty() && !design.footprints.contains(component.footprint))
            out.append(LibraryIssue{component.reference, "footprint", component.footprint,
                                    QObject::tr("The footprint is missing.")});
    }
    for (const auto& name : design.symbols->names())
        if (!symbols.contains(name))
            for (const auto& reason : electrical::faultsOf(*design.symbols->find(name)))
                out.append(LibraryIssue{{}, "symbol", name, reason});
    for (const auto& fp : design.footprints) {
        if (!footprints.contains(fp->name))
            for (const auto& reason : faultsOf(*fp))
                out.append(LibraryIssue{{}, "footprint", fp->name, reason});
    }
    return out;
}
} // namespace bl::board
