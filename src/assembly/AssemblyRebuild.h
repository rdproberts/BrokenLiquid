#pragma once

// Rebuilding an assembly: open and build the part files its components use (each file once, however
// many components use it), then place the floating components so the mates hold.

#include "assembly/AssemblyModel.h"

#include <QDateTime>
#include <QString>

#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace bl::assembly {

// Built parts by file, shared by every component (and every assembly) that uses the file. An assembly
// file gives everything in it as one part (a sub-assembly, SubAssembly.h).
class PartCache {
public:
    struct Entry {
        std::shared_ptr<const doc::PartModel> part; // null when the file could not be opened
        std::shared_ptr<const AssemblyModel> assembly; // of an assembly file: built and solved
        QString error;
        QDateTime modified; // of the file when it was read
        bool live = false;  // given by put(): not read again from the file
        mutable std::map<QString, std::shared_ptr<Entry>> variants;
    };

    // The part built from `file`; read again when the file changed on disk since (or, for an
    // assembly, a file it uses).
    const Entry& get(const QString& file);
    const Entry& get(const QString& file, const QString& configuration);
    // Uses `part` for `file` from now on (a part open in a document: its edits show before saving).
    void put(const QString& file, std::shared_ptr<const doc::PartModel> part);
    void forget(const QString& file);
    void clear() { m_entries.clear(); }
    size_t size() const { return m_entries.size(); }

    // While it lives, `file` is being opened: using it again below it fails instead of going round.
    class Opening {
    public:
        Opening(PartCache& cache, const QString& file);
        ~Opening();
        Opening(const Opening&) = delete;
        Opening& operator=(const Opening&) = delete;

    private:
        PartCache& m_cache;
        bool m_open;
    };

private:
    bool current(const Entry& entry, const QDateTime& modified);

    std::map<QString, Entry> m_entries; // by normalised absolute path
    std::vector<QString> m_opening;     // the assembly files being opened, each used by the one before
    Entry m_circular;                   // the answer for a file that is being opened
};

// The id of the part or assembly file at `path` (read from the file without building it); null if it is neither.
QUuid partFileId(const QString& path);

// The part and assembly files in `folder` and below by their file id, for finding moved files.
std::map<QUuid, QString> partFilesIn(const QString& folder);

// Makes the copies of the model's patterns again (dropping the ones it had), placed from where the
// seeds are now; sets each pattern's message. The parts must be loaded.
void makeCopies(AssemblyModel& model);
// Moves the copies to where their seeds and directions put them now; whether any moved.
bool placeCopies(AssemblyModel& model);

// Opens every component's part (through `cache`) and solves the mates. A component whose file is not
// where the model says is searched for by its file id in `folder` (the assembly's folder) and below.
// `file`: the assembly's own file, if it has one (a component that uses it fails).
void rebuild(AssemblyModel& model, PartCache& cache, const QString& folder = {}, const QString& file = {});

// Pulls a point of a component towards a place while the mates hold (dragging).
struct Drag {
    QUuid component;
    gp_Pnt local; // the point, in the component's part coordinates
    gp_Pnt world; // where it should go
    std::optional<gp_Dir> sight; // the view's direction: anywhere under the pointer will do
    std::vector<std::pair<gp_Pnt, gp_Pnt>> also; // more points (local) and where they go: a turn pulls three
};

// Sets a new mate's alignment and flip to the ones that move its components the least from where
// they sit now (the parts must be loaded).
void orient(const AssemblyModel& model, Mate& mate);

// Solves the mates again from where the components sit now, with the parts already loaded (after a
// mate changed or a component moved); `drag` pulls one component along.
solver::Result solve(AssemblyModel& model, const std::optional<Drag>& drag = {});

// Moves the components of the exploded view shown (Component::exploded) and makes its explode lines;
// with none shown, puts every component back where its placement is. solve() ends with it.
void explode(AssemblyModel& model);

} // namespace bl::assembly
