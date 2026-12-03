#pragma once

// Rebuilding an assembly: open and build the part files its components use (each file once, however
// many components use it), then place the floating components so the mates hold.

#include "assembly/AssemblyModel.h"

#include <QDateTime>
#include <QString>

#include <map>
#include <memory>
#include <optional>

namespace bl::assembly {

// Built parts by file, shared by every component (and every assembly) that uses the file.
class PartCache {
public:
    struct Entry {
        std::shared_ptr<const doc::PartModel> part; // null when the file could not be opened
        QString error;
        QDateTime modified; // of the file when it was read
        bool live = false;  // given by put(): not read again from the file
    };

    // The part built from `file`; read again when the file changed on disk since.
    const Entry& get(const QString& file);
    // Uses `part` for `file` from now on (a part open in a document: its edits show before saving).
    void put(const QString& file, std::shared_ptr<const doc::PartModel> part);
    void forget(const QString& file);
    void clear() { m_entries.clear(); }
    size_t size() const { return m_entries.size(); }

private:
    std::map<QString, Entry> m_entries; // by normalised absolute path
};

// The id of the part file at `path` (read from the file without building it); null if it is not one.
QUuid partFileId(const QString& path);

// Opens every component's part (through `cache`) and solves the mates. A component whose file is not
// where the model says is searched for by its file id in `folder` (the assembly's folder) and below.
void rebuild(AssemblyModel& model, PartCache& cache, const QString& folder = {});

// Pulls a point of a component towards a place while the mates hold (dragging).
struct Drag {
    QUuid component;
    gp_Pnt local; // the point, in the component's part coordinates
    gp_Pnt world; // where it should go
    std::optional<gp_Dir> sight; // the view's direction: anywhere under the pointer will do
};

// Sets a new mate's alignment and flip to the ones that move its components the least from where
// they sit now (the parts must be loaded).
void orient(const AssemblyModel& model, Mate& mate);

// Solves the mates again from where the components sit now, with the parts already loaded (after a
// mate changed or a component moved); `drag` pulls one component along.
solver::Result solve(AssemblyModel& model, const std::optional<Drag>& drag = {});

} // namespace bl::assembly
