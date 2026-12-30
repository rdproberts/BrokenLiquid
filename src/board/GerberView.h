#pragma once

#include "board/Scene.h"
#include "fabrication/read/Gerber.h"

#include <QStringList>

namespace bl::board {

struct Artwork {
    QString name, role, identifiedBy;
    fabrication::read::Plot plot;
    planar::Area image;
    bool drill = false;
};

struct GerberItem {
    int layer = 0;
    QString shape, net, part, pin;
    Point centre;
    Bounds bounds;
    int number = 0;
    QString description() const;
};

struct GerberView {
    Scene scene;
    Look look;
    std::vector<Artwork> files;
    QHash<QUuid, GerberItem> items;
    QHash<QString, QUuid> nets;
    QStringList warnings;
    QStringList sources;
    void build();
    void assign(int layer, const QString& role);
    void light(const QString& net);
    QList<QUuid> hits(Point at, Length reach) const;
    Point snap(const QUuid& id, Point at, bool centre) const;
    QString summary() const;
    bool differs() const; // of a comparison: whether something was added or removed
    void picture(const QString& path, double pixelsPerMm = 20) const;
};

QString gerberPatterns();
bool gerberPath(const QString& path); // by its name alone, or a folder
bool gerberFile(const QString& path); // and by what a text file or a folder holds
QString gerberRole(const QString& name, const fabrication::read::Plot& plot, const QString& job = {});
std::shared_ptr<GerberView> openGerber(const QStringList& paths);
// What the second has more, what it has less and, faint behind them, what both have. Layers are paired by their function.
std::shared_ptr<GerberView> compareGerber(const GerberView& before, const GerberView& after);

} // namespace bl::board
