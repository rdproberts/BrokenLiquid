#include "doc/Fitting.h"

#include "doc/Materials.h"
#include "doc/Rebuild.h"

#include <QObject>

#include <algorithm>

namespace bl::doc {
namespace {

using Sizes = QMap<QString, double>;

// Selected catalogue dimensions in mm, conductor areas in mm². A layout aid only.
// Each source says which fields it supplies. Other fields and the choice of counts,
// colours and materials are editable estimates for a single, simplified solid.
Fitting size(QString kind, QString source, Sizes sizes, int count = 1, int rows = 1) {
    return {kind, source, rows, count, false, sizes};
}

Fitting strip(bool socket, int count, int rows) {
    // These mate with contacts. Wire range is for the example crimp contact, not the board pins.
    return size(socket ? "socket" : "header",
                (socket ? QStringLiteral("Samtec SSW, pitch and body height")
                        : QStringLiteral("Samtec TSW-110-23-T-D, pitch and post height")) +
                    QStringLiteral(". TE 440134-1, example contact width and wire range"),
                {{"Pitch", 2.54}, {"Height", socket ? 8.51 : 5.842}, {"Tail", 3.0}, {"Pin", .64},
                 {socket ? "Wall" : "Body", socket ? .45 : 2.54}, {"WireMin", .079}, {"WireMax", .38}}, count, rows);
}

Fitting tongue(QString kind, QString number, double length, double width, double hole, double thinnest, double thickest) {
    Sizes sizes{{"Length", length}, {"Width", width}, {"Thickness", .8}, {"Barrel", 4.0}, {"Bore", 2.1},
                {"Grip", 8}, {"WireMin", thinnest}, {"WireMax", thickest}};
    if (hole) sizes["Hole"] = hole;
    return size(kind, QStringLiteral("TE %1, length, wire range and %2").arg(number, hole ? "hole" : "tab width"), sizes);
}

Fitting block(int count) {
    return size("block", "Phoenix Contact 1868733, pitch, depth, height, tail, pin and flexible wire range",
                {{"Pitch", 5.08}, {"Depth", 11.6}, {"Height", 13.8}, {"Tail", 3.5}, {"Pin", .9},
                 {"Entry", 3.4}, {"Screw", 3.8}, {"WireMin", .14}, {"WireMax", 1.5}}, count);
}

} // namespace

const std::vector<FittingFamily>& fittingFamilies() {
    static const QColor black("#343943"), brass("#d1a557"), grey("#969ca2"), tin("#c6ccd0");
    static const std::vector<FittingFamily> families{
        {"header", QObject::tr("Pin header"), "Nylon 6/6", black, {strip(false, 2, 1), strip(false, 20, 2)}},
        {"socket", QObject::tr("Socket strip"), "Nylon 6/6", black, {strip(true, 2, 1), strip(true, 20, 2)}},
        {"ring", QObject::tr("Ring terminal"), "Copper", tin,
         {tongue("ring", "320554", 20.24, 8, 4.17, .3, 1.42), tongue("ring", "130061", 27.5, 11, 6.35, .3, 1.42)}},
        {"fork", QObject::tr("Fork terminal"), "Copper", tin,
         {tongue("fork", "52928", 20.3, 7, 3.18, .3, 1.42), tongue("fork", "130517", 20.8, 8, 4.3, .26, 1.65)}},
        {"spade", QObject::tr("Spade terminal"), "Brass", brass,
         {tongue("spade", "2-521361-2", 20.14, 4.75, 0, .32, .82), tongue("spade", "626377-2", 19.3, 6.35, 0, .32, .82)}},
        {"ferrule", QObject::tr("Ferrule"), "Copper", tin,
         {size("ferrule", "Phoenix Contact 1208966, sleeve length, bore, collar bore and wire",
               {{"Length", 8}, {"Bore", 1.1}, {"Wall", .15}, {"Collar", 2.1}, {"Grip", 5}, {"Wire", .5}}),
          size("ferrule", "Phoenix Contact 3202892, sleeve length, bore, collar bore and wire",
               {{"Length", 8}, {"Bore", 1.8}, {"Wall", .15}, {"Collar", 3.7}, {"Grip", 6}, {"Wire", 1.5}})}},
        {"contact", QObject::tr("Crimp contact"), "Brass", brass,
         {size("contact", "TE 66728-2, pin contact wire range",
               {{"Length", 13}, {"Pin", .64}, {"Barrel", 2}, {"Bore", 1.2}, {"Grip", 5}, {"WireMin", .08}, {"WireMax", .34}}),
          size("contact", "TE 440134-1, mating post and wire range",
               {{"Length", 16}, {"Pin", .64}, {"Barrel", 2.3}, {"Bore", 1.4}, {"Grip", 6}, {"WireMin", .079}, {"WireMax", .38}})}},
        {"tie", QObject::tr("Cable tie"), "Nylon 6/6", black,
         {size("tie", "HellermannTyton T18R, width and maximum diameter",
               {{"Diameter", 22}, {"Width", 2.5}, {"Wall", 1}, {"Head", 4}}),
          size("tie", "HellermannTyton T50R, width and maximum diameter",
               {{"Diameter", 50}, {"Width", 4.6}, {"Wall", 1.3}, {"Head", 7}})}},
        {"pclip", QObject::tr("P-clip"), "Nylon 6/6", black,
         {size("pclip", "HellermannTyton H6P, diameter, width, wall, hole and centres",
               {{"Diameter", 11}, {"Width", 10}, {"Wall", 1.2}, {"Hole", 4.2}, {"Centres", 13}}),
          size("pclip", "HellermannTyton H8P, diameter, width, wall, hole and centres",
               {{"Diameter", 14}, {"Width", 10}, {"Wall", 1.5}, {"Hole", 4.2}, {"Centres", 15}})}},
        {"adhesive", QObject::tr("Adhesive clip"), "Nylon 6/6", grey,
         {size("adhesive", "HellermannTyton RA13, minimum diameter and strap width",
               {{"Diameter", 3}, {"Width", 10}, {"Wall", 1}, {"Base", 24.1}, {"Depth", 23.5}, {"Pad", 2.3}}),
          size("adhesive", "HellermannTyton RA13, maximum diameter, strap width, base, depth and pad",
               {{"Diameter", 13}, {"Width", 10}, {"Wall", 1}, {"Base", 24.1}, {"Depth", 23.5}, {"Pad", 2.3}})}},
        {"gland", QObject::tr("Cable gland"), "Nylon 6/6", grey,
         {size("gland", "LAPP DB53111000EN ST-M M12, cable range, flats, thread, body and tail",
               {{"Diameter", 7}, {"Minimum", 3.5}, {"Flats", 15}, {"Thread", 12}, {"Height", 26.5}, {"Tail", 8}}),
          size("gland", "LAPP DB53111000EN ST-M M20, cable range, flats, thread, body and tail",
               {{"Diameter", 13}, {"Minimum", 6}, {"Flats", 25}, {"Thread", 20}, {"Height", 34}, {"Tail", 9}})}},
        {"grommet", QObject::tr("Grommet"), "Polypropylene", black,
         {size("grommet", "Heyco G1004, bore, flange, mounting hole, panel and height",
               {{"Diameter", 3.2}, {"Flange", 8.7}, {"Mount", 6.4}, {"Panel", 1.6}, {"Height", 4.8}}),
          size("grommet", "Heyco G1089, bore, flange, mounting hole, panel and height",
               {{"Diameter", 9.5}, {"Flange", 15.9}, {"Mount", 12.7}, {"Panel", 1.6}, {"Height", 6.4}})}},
        {"block", QObject::tr("Terminal block"), "Nylon 6/6", QColor("#29905e"), {block(2), block(12)}}};
    return families;
}

const FittingFamily* fittingFamily(const QString& kind) {
    const auto& all = fittingFamilies();
    auto it = std::ranges::find(all, kind, &FittingFamily::kind);
    return it == all.end() ? nullptr : &*it;
}

QString fittingDescription(const Fitting& p) {
    const auto* family = fittingFamily(p.kind);
    if (!family) return {};
    const auto& s = p.sizes;
    if (s.contains("Pitch")) {
        return QObject::tr("%1 %2 x %3, %4 mm pitch").arg(family->name).arg(p.rows).arg(p.count)
                   .arg(s["Pitch"]) + (p.angled ? QObject::tr(", right angle") : QString());
    }
    if (s.contains("Diameter")) return QObject::tr("%1, %2 mm cable").arg(family->name).arg(s["Diameter"]);
    if (p.kind == "ferrule") return QObject::tr("%1 %2 mm² x %3 mm").arg(family->name).arg(s["Wire"]).arg(s["Length"]);
    return QObject::tr("%1 %2 mm, %3 to %4 mm²").arg(family->name).arg(s.value("Hole", s.value("Width", s["Pin"])))
        .arg(s["WireMin"]).arg(s["WireMax"]);
}

QString fittingName(const Fitting& p) {
    // Two parts with the same nominal size may have different typed dimensions.
    QStringList key{p.kind, QString::number(p.rows), QString::number(p.count), QString::number(p.angled)};
    for (auto it = p.sizes.begin(); it != p.sizes.end(); ++it) {
        key << it.key() << QString::number(it.value(), 'g', 17);
    }
    return fittingDescription(p) + " " + QUuid::createUuidV5(QUuid(), key.join('/').toUtf8())
                                            .toString(QUuid::WithoutBraces).left(12);
}

namespace {

std::vector<CustomProperty> propertiesOf(const Fitting& p) {
    std::vector<CustomProperty> all{{"Part number", fittingName(p)}, {"Description", fittingDescription(p)},
                                    {"Dimensions from", p.source}};
    const auto& s = p.sizes;
    if (s.contains("WireMin")) all.push_back({"Wire size", QObject::tr("%1 to %2 mm²").arg(s["WireMin"]).arg(s["WireMax"])});
    if (s.contains("Wire")) all.push_back({"Wire size", QObject::tr("%1 mm²").arg(s["Wire"])});
    if (s.contains("Diameter")) all.push_back({"Cable diameter", QObject::tr("%1 mm").arg(s["Diameter"])});
    return all;
}

} // namespace

void updateFittingProperties(PartModel& m, const Feature& f, const PartModel* previous) {
    const auto* old = previous ? previous->feature(f.id) : nullptr;
    if (!f.fitting || !old || !old->fitting || *old->fitting == *f.fitting) return;
    const auto before = propertiesOf(*old->fitting), now = propertiesOf(*f.fitting);
    for (size_t i = 0; i < now.size() && i < before.size(); ++i) {
        const auto it = std::ranges::find(m.properties, before[i]); // one the user changed or deleted stays that way
        if (it != m.properties.end()) it->value = now[i].value;
    }
}

std::optional<PartModel> fittingPart(const Fitting& p, QString* error) {
    const auto* family = fittingFamily(p.kind);
    if (!family) {
        if (error) *error = QObject::tr("Choose an electrical part from the list.");
        return {};
    }
    PartModel m;
    QString why;
    const auto material = materialNamed(family->material, &why);
    if (!material) {
        if (error) *error = why;
        return {};
    }
    m.material = *material;
    m.color = family->colour;
    auto& feature = m.features.emplace_back();
    feature.name = QStringLiteral("Fitting");
    feature.type = FeatureType::Fitting;
    feature.body = QUuid::createUuid();
    feature.fitting = p;
    m.properties = propertiesOf(p);
    rebuild(m);
    if (m.bodies.empty() || m.connections.empty()) {
        if (error) *error = m.features.front().message;
        return {};
    }
    return m;
}

} // namespace bl::doc
