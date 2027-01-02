#pragma once

#include "bench/SolidFixture.h"
#include "board/Filling.h"

#include <QDir>
#include <QFile>

#include <functional>

namespace bl::bench {

// Four layers with an area on each, filled, and about so many pieces of track.
inline Design factoryBoard(int parts = 500, int tracks = 5'000) {
    Design d = solidBoard(parts, tracks);
    d.layout.stack = stackOf(4);
    QRandomGenerator random(181);
    CopperArea area = *d.layout.areas.sorted().front();
    for (const Layer layer : {Layer{}, Layer{LayerKind::Copper, false, 1}, Layer{LayerKind::Copper, false, 2}}) {
        area.id = idOf(random);
        area.layer = layer;
        d.layout.areas.put(area);
    }
    board::takeAll(d);
    board::fillAll(d);
    return d;
}

// Changes some of the files of such a board: a pad and a piece of track are gone, a hole is 0.05 mm off, an opening in the solder mask
// is missing, and one file ends too early.
inline void spoilFactoryFiles(const QString& folder) {
    const auto change = [&](const char* ending, const std::function<void(QList<QByteArray>&)>& how) {
        for (const QFileInfo& info : QDir(folder).entryInfoList(QDir::Files)) {
            if (info.fileName().endsWith(QLatin1String(ending))) {
                QFile file(info.filePath());
                if (file.open(QIODevice::ReadWrite)) {
                    QList<QByteArray> lines = file.readAll().split('\n');
                    how(lines);
                    file.resize(0);
                    file.write(lines.join('\n'));
                }
            }
        }
    };
    const auto without = [](const char* operation, double share) { // the one that far through those of its kind
        return [=](QList<QByteArray>& lines) {
            QList<qsizetype> all;
            for (qsizetype i = 0; i < lines.size(); ++i) {
                if (lines[i].trimmed().endsWith(operation)) all << i;
            }
            if (!all.isEmpty()) lines.removeAt(all[static_cast<qsizetype>(share * static_cast<double>(all.size() - 1))]);
        };
    };
    change("-copper-top.gbr", without("D03*", 0.4));
    change("-copper-bottom.gbr", without("D01*", 0.97));
    change("-mask-top.gbr", without("D03*", 0.6));
    change("-holes-plated.drl", [](QList<QByteArray>& lines) {
        for (QByteArray& line : lines) {
            if (line.startsWith('X')) {
                const qsizetype y = line.indexOf('Y');
                line = "X" + QByteArray::number(line.mid(1, y - 1).toDouble() + 0.05, 'f', 6) + line.mid(y);
                return;
            }
        }
    });
    change("-silkscreen-top.gbr", [](QList<QByteArray>& lines) { lines.resize(lines.size() / 2); });
}

} // namespace bl::bench
