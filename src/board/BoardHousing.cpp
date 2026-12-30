#include "board/BoardHousing.h"

#include "assembly/Context.h"
#include "doc/BoardShape.h"

#include <QObject>
#include <algorithm>
#include <set>

namespace bl::board {

QString fitHousing(doc::Document& housing, const assembly::AssemblyModel& a, QUuid source, QUuid board,
                   doc::Feature f, bool replace) {
    const auto* part = a.component(source);
    if (!part || !part->part || part->suppressed) return QObject::tr("Choose a loaded board component.");
    const doc::Feature* target = nullptr;
    const assembly::Component* owner = nullptr;
    for (const auto& c : a.components) {
        if (c.fileId != housing.model().fileId || c.suppressed || c.isCopy()) continue;
        if (owner) return QObject::tr("Use a housing placed once in this assembly.");
        owner = &c;
    }
    if (!owner) return QObject::tr("Insert the housing in the same assembly as the board.");
    for (const auto& candidate : part->part->features) {
        if (!candidate.board || (!board.isNull() && candidate.id != board)) continue;
        if (target) return QObject::tr("Choose a single Board feature.");
        target = &candidate;
    }
    if (!target || !f.boardFit) return QObject::tr("Choose a board with mechanical data.");
    const bool bosses = f.type == doc::FeatureType::Plastic;
    auto settings = std::make_shared<doc::BoardFit>(*f.boardFit);
    if (bosses) {
        f.plastic.kind = doc::PlasticKind::Boss;
        if (settings->places.empty()) {
            for (const auto& h : target->board->holes) {
                if (h.owner.empty()) settings->places.emplace_back().label = h.name;
            }
        }
    }
    std::set<std::string> labels;
    for (const auto& p : settings->places)
        if (!labels.insert(p.label).second) return QObject::tr("Choose each place only once.");
    if (labels.empty()) return QObject::tr("Choose at least one connector or mounting hole.");
    f.boardFit = settings;
    QString why;
    const auto changed = housing.transact(bosses ? QObject::tr("Bosses on Board Holes") : QObject::tr("Connector Openings"),
        [&](doc::PartModel& m) {
            if (replace) {
                auto* old = m.feature(f.id);
                if (!old || !old->boardFit || old->type != f.type) {
                    why = QObject::tr("Choose a matching housing feature to edit.");
                    return false;
                }
                // A lost item can still be switched between kept and omitted.
                // Carry its snapshot only when editing this same board link.
                for (const auto& link : m.external) {
                    if (link.feature != f.id || link.source != source || link.datum.feature != target->id) continue;
                    for (auto& place : settings->places) {
                        if (!place.key.empty()) continue;
                        auto saved = std::ranges::find(old->boardFit->places, place.label, &doc::BoardFit::Place::label);
                        if (saved != old->boardFit->places.end() && saved->missing) place = *saved;
                    }
                }
                f.name = old->name;
                *old = f;
            } else {
                if (bosses) {
                    int& count = m.plasticCounts[static_cast<size_t>(doc::PlasticKind::Boss)];
                    f.name = QStringLiteral("MountingBoss%1").arg(++count);
                } else {
                    f.name = QStringLiteral("ConnectorOpenings%1").arg(++m.openingsCount);
                }
                if (m.rollback >= 0 && m.rollback <= int(m.features.size()))
                    m.features.insert(m.features.begin() + m.rollback++, f);
                else m.features.push_back(f);
            }
            doc::ExternalReference link;
            link.kind = doc::ExternalReference::Kind::BoardFit;
            link.source = source;
            link.feature = f.id;
            link.datum.feature = target->id;
            why = assembly::addReference(a, *owner, m, link);
            return why.isEmpty();
        }, [&](const doc::PartModel& m) {
            const auto* built = m.feature(f.id);
            if (built && (built->state == doc::FeatureState::Ok || built->state == doc::FeatureState::Warning))
                return true;
            why = built && !built->message.isEmpty() ? built->message : QObject::tr("The feature did not build.");
            return false;
        });
    if (!changed && why.isEmpty()) why = housing.editError();
    return why;
}

} // namespace bl::board
