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

// Files for the factory from folders, ZIP files and single files, with what a job file says of them, and no more read than they say.
struct BoardFile {
    QString name; // without the folder
    QByteArray bytes;
    QString job; // what the job file says it is for; mostly empty
};
// Those of Gerber and drilling, and tables. Of a folder, only what lies in it directly. Throws std::runtime_error when there are none.
std::vector<BoardFile> boardFilesIn(const QStringList& paths);
// Of one that is no table. Throws std::runtime_error when it cannot be read, as one that was cut short.
Artwork readArtwork(const BoardFile& file);
bool isTable(const QString& name);     // by its ending
bool looksDrilled(const QString& name); // likewise

QString gerberPatterns();
bool gerberPath(const QString& path); // by its name alone, or a folder
bool gerberFile(const QString& path); // and by what a text file or a folder holds
QString gerberRole(const QString& name, const fabrication::read::Plot& plot, const QString& job = {});
std::shared_ptr<GerberView> openGerber(const QStringList& paths);
// What the second has more, what it has less and, faint behind them, what both have. Layers are paired by their function.
std::shared_ptr<GerberView> compareGerber(const GerberView& before, const GerberView& after);

} // namespace bl::board
