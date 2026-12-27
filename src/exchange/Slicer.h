#pragma once

#include <QStringList>
#include <functional>
#include <vector>

namespace bl::doc { struct PartModel; }
namespace bl::assembly { struct AssemblyModel; }

namespace bl::exchange {

// A program that opens 3MF files; an empty name is the system default. open() may be called on any
// thread. `slicer`: it calls itself one. The others can be viewers, editors or anything else that was chosen for such
// a file once.
struct Handler {
    QString name;
    std::function<bool(const QString&)> open;
    bool slicer = false;
};

std::vector<Handler> desktopHandlers(const QStringList& folders);
// The system default, those that call themselves slicers, the others.
std::vector<Handler> slicers();
QString lastSlicer();

// Writes the visible bodies to a temporary 3MF and opens it with `handler`. The file stays for
// handlers that read it after returning. Returns why it could not, or nothing.
QString sendToSlicer(const doc::PartModel* part, const assembly::AssemblyModel* assembly,
                     const Handler& handler);

// The same, but the file is opened on a thread of its own: Windows can take minutes to give up on a
// file type whose program is gone, and the window must not wait. Returns why the file could not be
// written; when it cannot be opened, `failed` is called later on the main thread with why.
QString sendToSlicerInBackground(const doc::PartModel* part, const assembly::AssemblyModel* assembly,
                                 const Handler& handler, std::function<void(const QString&)> failed);

} // namespace bl::exchange
