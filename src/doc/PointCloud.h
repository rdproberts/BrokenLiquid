#pragma once

#include <QColor>
#include <QString>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <memory>
#include <vector>

namespace bl::doc {

struct PartModel;
struct Sample {
    gp_Pnt point;
    gp_Vec normal;
    QColor color;
};

struct PointCloud {
    QString name;
    std::vector<Sample> points;
};

using Scan = std::shared_ptr<const PointCloud>;
using PointPairs = std::vector<std::pair<gp_Pnt, gp_Pnt>>;

struct Comparison {
    std::vector<double> distances; // less than zero inside the part
    double maximum = 0, mean = 0, rms = 0; // of their sizes
    double outside = 0, inside = 0;        // the farthest on either side
};

// A scan put on the part, and how well it lies there.
struct AlignedScan {
    Scan scan;
    int iterations = 0;
    bool settled = true;     // more iterations would not have moved it
    size_t outliers = 0;     // of the points looked at, left out of the fit for lying too far off
    double maximum = 0, mean = 0, rms = 0; // of the points looked at but the outliers, mm
    QString doubt;           // why the result is not to be trusted, if it is not
};

Scan readCloud(const QString& path);
QByteArray packCloud(const PointCloud& cloud);
Scan unpackCloud(const QByteArray& bytes);

// Pairs are in scan, part order. With no pairs, refine the current placement.
AlignedScan alignCloud(const PartModel& model, const PointPairs& pairs, int iterations);
Comparison compareCloud(const PartModel& model);

} // namespace bl::doc
