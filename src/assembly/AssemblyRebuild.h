#pragma once

// Rebuilding an assembly: open and build the part files its components use (each file once, however
// many components use it), then place the floating components so the mates hold.

#include "assembly/AssemblyModel.h"
#include "doc/DocumentBase.h"

#include <QDateTime>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace bl::doc {
struct BoardPin; // BoardConnectors.h
}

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
        bool live = false;                  // given by put() ...
        bool open = false;                  // ... for a document,
        QPointer<doc::DocumentBase> source; // and good while this one is open on the file
        mutable std::map<QString, std::shared_ptr<Entry>> variants;
    };

    // The part built from `file`; read again when the file changed on disk since (or, for an
    // assembly, a file it uses).
    const Entry& get(const QString& file);
    const Entry& get(const QString& file, const QString& configuration);
    // Uses `part` for `file` while `source` is open on it (its edits show before saving), or, without
    // one, until forget().
    void put(const QString& file, std::shared_ptr<const doc::PartModel> part, doc::DocumentBase* source = nullptr);
    bool isLive(const QString& file) const;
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

// How a file of another kind becomes a part: a board design, of which this library knows nothing. Assemblies and drawings then
// use it through PartCache as they use a part, and find it by its id when it has moved. Registered while the program starts.
struct PartReader {
    QString extension; // without the dot
    QString title;     // "Circuit board"
    QString icon;
    std::function<std::shared_ptr<const doc::PartModel>(const QString& path, QString& error)> read; // built; null: `error`
    std::function<QUuid(const QString& path)> fileId;
    // Of a circuit board: the pins of its connectors, for wiring, quicker than `read`. `error`: it could not be read.
    std::function<std::vector<doc::BoardPin>(const QString& path, QString& error)> boardPins = {};
};
void addPartReader(PartReader reader);                // in place of the one with its extension
const PartReader* partReaderFor(const QString& path); // null: a file of ours, or none that is known

// The id of the part or assembly file at `path` (read from the file without building it); null if it is neither.
QUuid partFileId(const QString& path);

// The part and assembly files in `folder` and below by their file id, for finding moved files.
std::map<QUuid, QStringList> partFilesIn(const QString& folder);

// Where the file `id`, last seen at `file`, is now, among `found`: one of the same name if there is
// one. `note` says so when it is not certain that it is the same. Empty if it is not there.
QString movedFile(const std::map<QUuid, QStringList>& found, const QUuid& id, const QString& file, QString& note);

bool samePath(const QString& a, const QString& b);

// Whether a component of `model` uses the part or assembly file at `path`, itself or in a sub-assembly.
bool usesFile(const AssemblyModel& model, const QString& path);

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
    QUuid inside; // the component of a flexible sub-assembly it pulls: `local` is then in that one's coordinates
};
// A grip on a component at `local` (its coordinates): of a flexible sub-assembly, on the part that is there.
// `shown`: that point is where the exploded view shown has it.
Drag gripOn(const AssemblyModel& model, const QUuid& component, const gp_Pnt& local, bool shown = false);
// A grip on the component `inner` of a flexible sub-assembly, `local` in the sub-assembly's coordinates.
Drag gripInside(const AssemblyModel& model, const QUuid& component, const QUuid& inner, const gp_Pnt& local);
// How many ways what a grip holds can still move.
int freedomOf(const AssemblyModel& model, const Drag& grip);

// Whether `flip` and the alignment of a mate do anything for the two sides it has.
solver::Matters whatMatters(const AssemblyModel& model, const Mate& mate);
// Sets a new mate's alignment and flip to the ones that move its components the least from where
// they sit now (the parts must be loaded).
// With `flip`, that is kept and only the alignment chosen.
void orient(const AssemblyModel& model, Mate& mate, std::optional<bool> flip = {});

// Solves the mates again from where the components sit now, with the parts already loaded (after a
// mate changed or a component moved); `drag` pulls one component along.
solver::Result solve(AssemblyModel& model, const std::optional<Drag>& drag = {});

// Moves the components of the exploded view shown (Component::exploded) and makes its explode lines;
// with none shown, puts every component back where its placement is. solve() ends with it.
void explode(AssemblyModel& model);

} // namespace bl::assembly
