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
    std::vector<double> distances;
    double maximum = 0, mean = 0, rms = 0;
};

Scan readCloud(const QString& path);
QByteArray packCloud(const PointCloud& cloud);
Scan unpackCloud(const QByteArray& bytes);

// Pairs are in scan, part order. With no pairs, refine the current placement.
Scan alignCloud(const PartModel& model, const PointPairs& pairs, int iterations);
Comparison compareCloud(const PartModel& model);

} // namespace bl::doc
