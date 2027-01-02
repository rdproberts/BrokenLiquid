#include "board/FitCheck.h"

#include "assembly/Interference.h"
#include "board/BodyModel.h"
#include "board/SolidBoard.h"

#include <QFile>
#include <QFileInfo>
#include <cmath>
#include <stdexcept>

namespace bl::board {
namespace {

[[noreturn]] void fail(const QString& message) {
    throw std::runtime_error(message.toStdString());
}

} // namespace

QList<FitIssue> checkFit(BoardDocument& board, double clearance, const QString& housing,
                         const std::function<bool(int done, int total)>& progress) {
    if (!std::isfinite(clearance) || clearance < 0) {
        fail(QObject::tr("Set a clearance of zero or more."));
    }
    const Design& design = board.design();
    const auto solid = solidOf(design);
    assembly::AssemblyModel model, withPlate; // the second: the plate in the housing
    QHash<QUuid, QUuid> placements;
    for (const Placement& p : design.layout.placements) {
        placements.insert(doc::boardPartId(solidFeature(), solidKey(p.path, p.component)), p.id);
    }
    QHash<QUuid, QString> names;
    for (const auto& body : solid->bodies) {
        const bool isPlate = body.id == solidPlate();
        if ((!isPlate && !placements.contains(body.id)) || body.shape.IsNull()) {
            continue;
        }
        auto part = std::make_shared<doc::PartModel>();
        part->bodies.push_back(body);
        auto& c = (isPlate ? withPlate : model).components.emplace_back();
        c.id = isPlate ? solidPlate() : placements.value(body.id);
        c.name = isPlate ? QObject::tr("The board") : body.name;
        c.part = std::move(part);
        names.insert(c.id, c.name);
    }
    QUuid lid;
    if (!housing.isEmpty()) {
        QFile file(housing);
        if (!file.open(QIODevice::ReadOnly)) {
            fail(QObject::tr("Cannot open the housing. %1").arg(file.errorString()));
        }
        auto part = std::make_shared<doc::PartModel>();
        for (const auto& piece : modelPieces(housing, file.readAll())) {
            part->bodies.emplace_back().shape = piece.shape;
        }
        auto& c = model.components.emplace_back();
        c.part = std::move(part);
        lid = c.id;
        withPlate.components.push_back(c);
        names.insert(lid, QObject::tr("Housing (%1)").arg(QFileInfo(housing).fileName()));
    }
    for (const auto& [pair, reason] : design.fits.asKeyValueRange()) {
        model.ignoredFits[assembly::fitPair({pair.first, {}}, {pair.second, {}})] = {reason, true};
    }
    const auto result = assembly::findInterferences(model, {}, progress, true, {.clearance = clearance});
    assembly::InterferenceResult plate;
    if (!lid.isNull() && !result.cancelled) {
        plate = assembly::findInterferences(withPlate, {}, progress);
    }
    if (result.cancelled || plate.cancelled) {
        fail(QObject::tr("The 3D check was stopped."));
    }
    if (result.failed || plate.failed) {
        fail(QObject::tr("The 3D check could not compare all pairs. Check the part models and try again."));
    }
    QList<FitIssue> all;
    QList<Finding> problems;
    const auto append = [&](const assembly::Interference& hit) {
        // A STEP round trip can turn an exact fit into a gap a fraction of a nanometre too small.
        if (hit.gap && std::round(hit.gap->distance * planar::kPerMm) >= std::round(clearance * planar::kPerMm)) {
            return;
        }
        auto a = hit.first, b = hit.second;
        if (a == lid) {
            std::swap(a, b);
        }
        const auto pair = QObject::tr("%1 and %2").arg(names.value(a), names.value(b));
        const auto text = hit.gap ? QObject::tr("%1 have a gap of %2 mm. The clearance is %3 mm.")
                                        .arg(pair)
                                        .arg(hit.gap->distance)
                                        .arg(clearance)
                                  : QObject::tr("%1 overlap by %2 mm³.").arg(pair).arg(hit.volume);
        FitIssue issue{a == solidPlate() ? QUuid{} : a, b == lid ? QUuid{} : b, text, hit.reason, hit.volume, {}};
        if (hit.gap) {
            issue.gap = hit.gap->distance;
        }
        if (hit.reason.isEmpty()) {
            problems.push_back({issue.first, text});
        }
        all.push_back(std::move(issue));
    };
    for (const auto& hit : plate.found)
        append(hit);
    for (const auto& hit : result.found)
        append(hit);
    for (const auto& hit : result.ignored)
        append(hit);
    board.setFitFindings(std::move(problems));
    return all;
}

void allowFit(BoardDocument& board, QUuid first, QUuid second, const QString& reason) {
    if (reason.trimmed().isEmpty())
        fail(QObject::tr("Say why the two parts belong together."));
    const auto& placed = board.design().layout.placements;
    if (first == second || !placed.contains(first) || !placed.contains(second)) {
        fail(QObject::tr("Choose two different parts on the board."));
    }
    board.transact(QObject::tr("Ignore fit"), [&](Design& design) {
        design.fits[std::minmax(first, second)] = reason.trimmed();
        return true;
    });
}

void restoreFit(BoardDocument& board, QUuid first, QUuid second) {
    if (!board.transact(QObject::tr("Check fit again"),
                        [&](Design& design) { return design.fits.remove(std::minmax(first, second)) > 0; })) {
        fail(QObject::tr("Choose a pair that was ignored."));
    }
}

} // namespace bl::board
