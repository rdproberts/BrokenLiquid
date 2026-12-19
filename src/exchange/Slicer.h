#pragma once

#include <QStringList>
#include <functional>
#include <vector>

namespace bl::doc { struct PartModel; }
namespace bl::assembly { struct AssemblyModel; }

namespace bl::exchange {

struct Handler {
    QString name;
    std::function<bool(const QString&)> open;
};

std::vector<Handler> desktopHandlers(const QStringList& folders);
std::vector<Handler> slicers();
QString lastSlicer();

// Keep the file available for handlers that read it after returning.
QString sendToSlicer(const doc::PartModel* part, const assembly::AssemblyModel* assembly,
                     const Handler& handler);

} // namespace bl::exchange
