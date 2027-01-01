#pragma once

// Folders of components that people share, or keep in version control: small JSON files, one for each component, symbol and
// footprint.
//
//   library.json      its id and name; the id finds the folder again when it was moved
//   components/       LibraryPart
//   symbols/          electrical::Symbol; one that is not there is one of those that come with the program
//   footprints/       Footprint
//   bodies/           3D models: parts or STEP files

#include "board/Component.h"

#include <QObject>
#include <QSet>

#include <functional>
#include <future>
#include <map>

class QFileSystemWatcher;
class QTimer;

namespace bl {
class Settings;
}

namespace bl::board {

// One folder as it was when it was read. Its components are read at once, the rest of one when it is asked for.
class Library {
public:
    // `before`: the same folder earlier, whose files are not read again where they have not changed. Returned itself if none has.
    // A folder that is gone is looked for by its id: near where it was, up to a few folders deep.
    static std::shared_ptr<const Library> read(const QString& folder, const QUuid& id = {}, const std::shared_ptr<const Library>& before = {});
    // The one that comes with the program: our components, and all of our symbols as components that can only be drawn.
    static std::shared_ptr<const Library> program();
    static std::shared_ptr<const Library> empty(const QString& folder, const QString& name);
    static std::shared_ptr<const Library> of(const QString& name, const std::vector<LibraryPart>& parts); // in no folder

    const QString& folder() const { return m_folder; }
    const QString& name() const { return m_name; }
    const QUuid& id() const { return m_id; }
    bool readOnly() const { return m_program; }
    const QString& problem() const { return m_problem; } // why it cannot be read as a whole
    const QStringList& faults() const { return m_faults; } // files that cannot be used, with the reason
    const std::vector<std::shared_ptr<const LibraryPart>>& parts() const { return m_parts; } // as people sort names

    std::shared_ptr<const LibraryPart> find(const QString& name) const;
    WholePart whole(const LibraryPart& part) const; // what cannot be read is missing

private:
    friend struct PartSearch;
    struct File {
        qint64 time = 0, size = 0;
        std::shared_ptr<const LibraryPart> part;
        QString fault;
        QString text, values; // what the search looks in
    };
    static File entryOf(std::shared_ptr<const LibraryPart> part);
    void sort();

    QString m_folder, m_name, m_problem;
    QUuid m_id;
    bool m_program = false;
    qint64 m_headTime = 0;
    std::map<QString, File> m_files; // by the file's name
    QStringList m_faults;
    std::vector<std::shared_ptr<const LibraryPart>> m_parts;
    std::vector<const File*> m_entries; // of each part
};

// Makes a folder a library, with an id and a name; one that is one already stays as it is. Throws std::runtime_error.
QUuid makeLibrary(const QString& folder, const QString& name);
// Writes a component with its symbol, footprints and models into a library folder, in place of one with its name. A symbol or
// footprint that other components of the library use as well stays as it is for them: the new one gets another name.
// Throws std::runtime_error with the reason.
void savePart(const QString& folder, const WholePart& whole);

// The dimensioned packages in the built-in library, without any particular chip's pin map.
QMap<QString, Package> starterPackages();
std::shared_ptr<const Footprint> starterFootprint(const Package& package);
WholePart withPackage(const electrical::Symbol& symbol, const Package& package);
void removePart(const QString& folder, const QString& name); // its symbol, footprints and models stay
// Writes a symbol alone into a library folder, in place of one with its name, for all components that use it. When none does, one
// that can only be drawn is made of it, so that it is found and can be placed. Throws std::runtime_error with the reason.
void saveSymbol(const QString& folder, const electrical::Symbol& symbol);
QString symbolFile(const QString& folder, const QString& name);
// The same for a footprint that is there already.
void saveFootprint(const QString& folder, const Footprint& footprint);
QString fileNameOf(const QString& name); // "LM358/N" cannot be a file's name: "LM358%2FN"

// Where a component is.
struct PartKey {
    QUuid library;
    QString name;

    bool operator==(const PartKey&) const = default;
};

struct FoundPart {
    std::shared_ptr<const Library> library;
    std::shared_ptr<const LibraryPart> part;
    QString value; // the one searched for, where the component is a family: "10k"
    int score = 0; // how well it fits
};
// The components in which every word is found, the best first: words of its name or of anything else that is known of it, their
// beginnings, and values: "10k 0603" finds the resistor whose value is 10 kΩ, and the family that has all values.
struct PartSearch {
    static std::vector<FoundPart> in(const std::vector<std::shared_ptr<const Library>>& libraries, const QString& text);
};

// The libraries of this user: the program's own, theirs, and any others.
class Libraries : public QObject {
    Q_OBJECT
public:
    // `own`: the folder of the user's own library, which is made when something is saved in it.
    Libraries(Settings& settings, QString own, QObject* parent = nullptr);
    ~Libraries() override;
    static Libraries& global();

    struct Entry {
        QString folder;
        QUuid id;
        std::shared_ptr<const Library> library; // null: still being read for the first time
    };
    const std::vector<Entry>& entries() const { return m_entries; } // the program's first, then the user's own
    std::vector<std::shared_ptr<const Library>> all() const;        // that have been read
    const Entry* entry(const QUuid& id) const;
    const QString& ownFolder() const { return m_own; }

    // Adds a folder; one that is none yet becomes a library with this name. Throws std::runtime_error.
    QUuid add(const QString& folder, const QString& name = {});
    void remove(const QUuid& id);                       // from the list; the folder stays
    void moveTo(const QUuid& id, const QString& folder); // it is there now. Throws when that is another one

    // Looks for changed files, in the background; changed() comes when there were any. Folders are watched as well.
    void refresh();
    void wait(); // until everything is read: for scripts
    bool isReading() const;

    std::vector<FoundPart> search(const QString& text) const { return PartSearch::in(all(), text); }
    std::optional<FoundPart> find(const PartKey& key) const;
    std::optional<FoundPart> find(const QString& name) const; // the first library that has it, the user's own before the program's

    QUuid save(const WholePart& whole, const QUuid& library = {}); // null: the user's own. Throws
    QUuid save(const electrical::Symbol& symbol, const QUuid& library = {});
    void remove(const PartKey& key);

    // What was placed last, the latest first, and what has a star.
    const QList<PartKey>& recent() const { return m_recent; }
    void used(const PartKey& key);
    bool isFavourite(const PartKey& key) const { return m_favourites.contains(key); }
    void setFavourite(const PartKey& key, bool on);

signals:
    void changed();

private:
    void read(const Entry& entry);
    QUuid change(const QUuid& library, const std::function<void(const QString& folder)>& what);
    bool collect(const QString& folder);
    void keepList();
    void watch();

    Settings& m_settings;
    QString m_own;
    std::vector<Entry> m_entries;
    std::map<QString, std::future<std::shared_ptr<const Library>>> m_reading; // by folder
    QSet<QString> m_again; // changed while they were being read
    QList<PartKey> m_recent, m_favourites;
    QFileSystemWatcher* m_watcher;
    QTimer* m_later;
};

} // namespace bl::board
