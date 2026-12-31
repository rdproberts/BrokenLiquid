#include "assembly/Plug.h"

#include <Precision.hxx>
#include <gp_Vec.hxx>

#include <QObject>
#include <QSet>
#include <algorithm>
#include <stdexcept>

namespace bl::assembly {
namespace {

using doc::BuiltConnection;

// How far a pin may be beside its contact, in mm. Models of parts are rounded, some to inches, and pins found in their
// shapes more so. Our own choice: well under half the finest pitch of connectors, so no pin meets its neighbour's contact.
constexpr double kBeside = 0.1;

void require(bool ok, const QString& why) {
    if (!ok)
        throw std::runtime_error(why.toStdString());
}

const BuiltConnection& pinsOf(const Component* c) {
    require(c && c->part && !c->assembly, QObject::tr("Choose a loaded connector part."));
    const auto point = c->part->electrical.point;
    const BuiltConnection* found = nullptr;
    for (const auto& group : c->part->connections) {
        if (group.kind != doc::ConnectionKind::Pins || (!point.isNull() && point != group.id))
            continue;
        require(!found, QObject::tr("Select the mating pin group in Electrical Data for %1.").arg(c->name));
        found = &group;
    }
    require(found && !found->pins.empty(),
            QObject::tr("Add a connection point with pins to %1.").arg(c->name));
    QSet<QString> numbers;
    for (const auto& pin : found->pins) {
        require(!pin.number.isEmpty() && !numbers.contains(pin.number),
                QObject::tr("Each pin of %1 needs a different number.").arg(c->name));
        numbers.insert(pin.number);
    }
    return *found;
}

void checkPair(const Component& plug, const Component& socket) {
    const auto &a = plug.part->electrical, &b = socket.part->electrical;
    const auto same = [](const QString& one, const QString& other) { return one.compare(other, Qt::CaseInsensitive) == 0; };
    require(a.spec.kind == "plug" && b.spec.kind == "socket",
            QObject::tr("Choose a plug first and a socket second."));
    require(a.spec.series.isEmpty() || b.spec.series.isEmpty() || same(a.spec.series, b.spec.series),
            QObject::tr("These connectors belong to different series: %1 and %2.").arg(a.spec.series, b.spec.series));
    for (const auto& [own, other] : {std::pair{&plug, &socket}, std::pair{&socket, &plug}}) {
        const auto& wanted = own->part->electrical.spec.matingNumber;
        require(wanted.isEmpty() || same(wanted, other->part->electrical.number),
                QObject::tr("The other half of %1 is %2.").arg(own->name, wanted));
    }
}

gp_Ax3 centred(const BuiltConnection& group) {
    gp_XYZ sum(0, 0, 0);
    for (const auto& p : group.pins)
        sum += p.at.XYZ();
    auto axes = group.axes;
    axes.SetLocation(gp_Pnt(sum / double(group.pins.size())));
    return axes;
}

// Facing connectors have opposite exit directions. Try keeping the row
// direction, then keeping up. Prefer the orientation preserving more numbers.
// The contacts themselves follow the metal, even on a reversed row. How deep each pin is does not matter: a contact is a
// place across the direction they are put together in.
Mate fit(const Component& moving, const Component& socket) {
    const auto& a = pinsOf(&moving);
    const auto& b = pinsOf(&socket);
    checkPair(moving, socket);
    require(a.pins.size() == b.pins.size(),
            QObject::tr("The plug has %1 pins and the socket has %2.").arg(a.pins.size()).arg(b.pins.size()));
    Mate best;
    best.type = MateType::Lock;
    best.refs[0] = {.kind = MateRef::Kind::Datum, .component = socket.id, .datum = {b.id, "origin"}};
    best.refs[1] = {.kind = MateRef::Kind::Datum, .component = moving.id, .datum = {a.id, "origin"}};
    const auto target = centred(b), from = centred(a);
    int high = -1;
    for (bool reverse : {false, true}) {
        auto x = target.XDirection();
        if (reverse)
            x.Reverse();
        gp_Trsf relative;
        relative.SetDisplacement(from, gp_Ax3(target.Location(), target.Direction().Reversed(), x));
        decltype(best.contacts) pairs;
        QSet<QString> taken;
        int score = 0;
        for (const auto& pin : a.pins) {
            const auto at = pin.at.Transformed(relative);
            const doc::BuiltPin* contact = nullptr;
            for (const auto& other : b.pins) {
                if (gp_Vec(other.at, at).Crossed(gp_Vec(target.Direction())).Magnitude() > kBeside)
                    continue;
                require(!contact, QObject::tr("Two socket pins occupy the same place."));
                contact = &other;
            }
            if (!contact || taken.contains(contact->number))
                break;
            taken.insert(contact->number);
            pairs.emplace_back(contact->number, pin.number);
            if (contact->number == pin.number)
                ++score;
        }
        if (pairs.size() == a.pins.size() && score > high) {
            best.lock = Placement::of(relative);
            best.contacts = std::move(pairs);
            high = score;
        }
    }
    require(high >= 0,
            QObject::tr("The pin positions do not match. Check pitch, rows and the up directions."));
    return best;
}

} // namespace

QUuid plug(AssemblyModel& model, QUuid moving, QUuid socket) {
    auto* a = model.component(moving);
    const auto* b = model.component(socket);
    require(a && b && a != b, QObject::tr("Choose two different components."));
    require(!a->fixed && !a->isCopy(),
            QObject::tr("Choose a free plug, not a fixed part or a pattern copy."));
    require(!a->suppressed && !b->suppressed, QObject::tr("Unsuppress both connectors first."));
    for (const auto& m : model.mates) {
        if (m.suppressed || m.contacts.empty())
            continue;
        for (const auto& ref : m.refs)
            require(ref.component != moving && ref.component != socket,
                    QObject::tr("One half is already connected. Unplug it first."));
    }
    auto mate = fit(*a, *b);
    mate.name = mateName(model, mate.type);
    const auto id = mate.id;
    const auto placement = Placement::of(b->placement.trsf() * mate.lock.trsf());
    model.mates.push_back(std::move(mate));
    a->placement = placement;
    return id;
}

void unplug(AssemblyModel& model, QUuid component) {
    for (const auto& mate : model.mates) {
        if (!mate.contacts.empty() && !mate.suppressed &&
            (mate.refs[0].component == component || mate.refs[1].component == component)) {
            deleteMates(model, {mate.id});
            return;
        }
    }
    throw std::runtime_error(QObject::tr("This component has no plug mate.").toStdString());
}

QString plugProblem(const AssemblyModel& model, const Mate& mate) {
    const auto* a = model.component(mate.refs[1].component);
    const auto* b = model.component(mate.refs[0].component);
    if (!a || !b || a->suppressed || b->suppressed)
        return {}; // ordinary mate diagnostics
    try {
        const auto now = fit(*a, *b);
        const auto same = [&](const gp_Pnt& p) {
            return p.Transformed(now.lock.trsf())
                .IsEqual(p.Transformed(mate.lock.trsf()), Precision::Confusion());
        };
        if (now.contacts != mate.contacts || now.refs != mate.refs || !same({0, 0, 0}) || !same({1, 0, 0}) ||
            !same({0, 1, 0}))
            return QObject::tr("The pin layout changed. Unplug and reconnect the pair.");
    } catch (const std::exception& e) {
        return QString::fromUtf8(e.what());
    }
    return {};
}

} // namespace bl::assembly
