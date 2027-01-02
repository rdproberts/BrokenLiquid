#include "electrical/BoardDevice.h"

#include "assembly/AssemblyRebuild.h"
#include "doc/PartFile.h"

#include <QCoreApplication>
#include <QFileInfo>

#include <algorithm>
#include <stdexcept>

namespace bl::electrical {
namespace {

[[noreturn]] void refuse(const QString& why) { throw std::runtime_error(why.toStdString()); }

Device& deviceOf(Project& project, const QUuid& id) {
    const auto at = std::ranges::find(project.devices, id, &Device::id);
    if (at == project.devices.end()) {
        refuse(QObject::tr("That device is not in this project."));
    }
    return *at;
}

QHash<QUuid, QStringList> wiresByEnd(const Project& project) {
    QHash<QUuid, QStringList> by;
    for (const Wire& w : project.wires) {
        for (const QUuid& end : {w.from, w.to}) {
            if (!end.isNull()) {
                by[end] << w.number;
            }
        }
    }
    return by;
}

} // namespace

BoardPins readBoardPins(const QString& file) {
    const QString name = QFileInfo(file).fileName();
    if (!QFileInfo(file).isFile()) {
        refuse(QObject::tr("Cannot find the board %1.").arg(file));
    }
    if (const assembly::PartReader* reader = assembly::partReaderFor(file)) {
        if (!reader->boardPins) {
            refuse(QObject::tr("%1 is no circuit board.").arg(name));
        }
        QString error;
        BoardPins pins = reader->boardPins(file, error);
        if (!error.isEmpty()) {
            refuse(error);
        }
        return pins;
    }
    const auto loaded = doc::loadPart(file);
    if (!loaded.ok) {
        refuse(loaded.error);
    }
    BoardPins pins;
    bool any = false;
    for (const doc::Feature& f : loaded.model.features) {
        if (f.type == doc::FeatureType::Board && f.board && !f.suppressed) {
            any = true;
            std::ranges::move(doc::boardPins(*f.board), std::back_inserter(pins));
        }
    }
    if (!any) {
        refuse(QObject::tr("%1 holds no circuit board.").arg(name));
    }
    return pins;
}

QString textOf(const Project& project, const BoardChange& change) {
    const auto device = std::ranges::find(project.devices, change.device, &Device::id);
    const QString pin = (device == project.devices.end() ? QString() : device->tag + QLatin1Char('.')) + change.number;
    const auto named = [](const QString& signal) { return signal.isEmpty() ? QObject::tr("without a signal") : signal; };
    QString text;
    switch (change.kind) {
    case BoardChange::Kind::Gone: text = QObject::tr("%1 (%2) is gone from the board").arg(pin, named(change.before)); break;
    case BoardChange::Kind::Signal: text = QObject::tr("%1 was %2 and is %3 now").arg(pin, named(change.before), named(change.now)); break;
    case BoardChange::Kind::Number: text = QObject::tr("%1 is called %2 now").arg(pin, change.now); break;
    case BoardChange::Kind::Name:
        text = change.now.isEmpty() ? QObject::tr("%1 has no name any more").arg(pin) : QObject::tr("%1 has the name %2 now").arg(pin, change.now);
        break;
    case BoardChange::Kind::New: text = QObject::tr("%1 (%2) is new").arg(pin, named(change.now)); break;
    }
    if (!change.wires.isEmpty()) {
        text += QStringLiteral(": ") + QCoreApplication::translate("QObject", "%n wire(s)", nullptr, static_cast<int>(change.wires.size())) + QLatin1Char(' ') +
                change.wires.join(QStringLiteral(", "));
    }
    return text;
}

QList<BoardChange> boardChanges(const Project& project, const QUuid& device, const BoardPins& now) {
    QList<BoardChange> found;
    const auto at = std::ranges::find(project.devices, device, &Device::id);
    if (at == project.devices.end()) {
        return found;
    }
    using Kind = BoardChange::Kind;
    const QHash<QUuid, QStringList> wires = wiresByEnd(project);
    QHash<QString, const doc::BoardPin*> byKey;
    for (const doc::BoardPin& pin : now) {
        byKey.insert(pin.key, &pin);
    }
    for (const DevicePin& pin : at->pins) {
        if (pin.source.isEmpty()) {
            continue; // one of the project's own
        }
        const doc::BoardPin* is = byKey.take(pin.source);
        const auto tell = [&](Kind kind, const QString& before, const QString& after) {
            found.append({kind, device, pin.id, pin.number, before, after, wires.value(pin.id)});
        };
        if (!is) {
            tell(Kind::Gone, pin.signal, {});
            continue;
        }
        if (is->signal != pin.signal) tell(Kind::Signal, pin.signal, is->signal);
        if (is->number != pin.number) tell(Kind::Number, pin.number, is->number);
        if (is->name != pin.name) tell(Kind::Name, pin.name, is->name);
    }
    for (const doc::BoardPin& pin : now) {
        if (byKey.contains(pin.key)) {
            found.append({Kind::New, device, {}, pin.number, {}, pin.signal, {}});
        }
    }
    const auto weight = [](const BoardChange& c) { return (c.wires.isEmpty() ? 10 : 0) + static_cast<int>(c.kind); };
    std::ranges::stable_sort(found, {}, weight);
    return found;
}

Project addBoard(Project project, const QString& file, const QString& tag) {
    const QUuid id = assembly::partFileId(file);
    if (id.isNull()) {
        refuse(QObject::tr("Choose a saved circuit board, or a part that holds one."));
    }
    const BoardPins pins = readBoardPins(file);
    if (pins.empty()) {
        refuse(QObject::tr("No connectors were found on %1. Say on the board which of its parts are connectors.").arg(QFileInfo(file).fileName()));
    }
    Device device;
    device.tag = tag.trimmed().isEmpty() ? nextTag(project, QStringLiteral("A")) : tag.trimmed();
    device.partNumber = QFileInfo(file).completeBaseName();
    device.board = {id, QFileInfo(file).absoluteFilePath()};
    const QUuid at = device.id;
    return updateBoard(addDevice(std::move(project), std::move(device)), at, pins);
}

Project updateBoard(Project project, const QUuid& device, const BoardPins& now) {
    const QHash<QUuid, QStringList> wires = wiresByEnd(project);
    Device& board = deviceOf(project, device);
    QHash<QString, DevicePin> known;
    QList<DevicePin> pins, left;
    for (const DevicePin& pin : std::as_const(board.pins)) {
        if (pin.source.isEmpty()) {
            left << pin;
        } else {
            known.insert(pin.source, pin);
        }
    }
    QSet<QString> numbers;
    for (const doc::BoardPin& is : now) { // in the order of the board
        DevicePin pin = known.take(is.key);
        pin.source = is.key, pin.number = is.number, pin.name = is.name, pin.signal = is.signal;
        numbers.insert(pin.number);
        pins << pin;
    }
    for (const DevicePin& pin : std::as_const(board.pins)) {
        if (known.contains(pin.source) && wires.contains(pin.id)) {
            left << pin;
        }
    }
    for (DevicePin& pin : left) { // another pin has its number now
        const QString number = pin.number;
        for (int i = 2; numbers.contains(pin.number); ++i) {
            pin.number = i == 2 ? QObject::tr("%1 (old)").arg(number) : QObject::tr("%1 (old %2)").arg(number).arg(i - 1);
        }
        numbers.insert(pin.number);
    }
    board.pins = pins + left;
    return project;
}

} // namespace bl::electrical
