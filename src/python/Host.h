#pragma once

// What scripts reach documents through (PLAN.md 6.11): the app's window, or nothing but files in a
// headless run. Free of Python, so the window can implement it.

#include "assembly/AssemblyRebuild.h"
#include "doc/DocumentTypes.h"
#include "doc/Section.h"
#include "doc/Rendering.h"

#include <TopoDS_Shape.hxx>

#include <QString>
#include <QUuid>

#include <QPointer>

#include <memory>
#include <optional>
#include <vector>

namespace bl::python {

doc::DocumentTypes& documentTypes();

class Host {
public:
    virtual ~Host() = default;

    virtual doc::DocumentBase* active() = 0;
    virtual std::vector<doc::DocumentBase*> documents() = 0;
    // Brings one of them to the front.
    virtual void activate(doc::DocumentBase& document) = 0;
    // A new document; null with `error`.
    virtual doc::DocumentBase* create(doc::DocumentType type, const std::optional<Units>& units, QString* error) = 0;
    // Opens a file, or gives the document it is open in; null with `error`.
    virtual doc::DocumentBase* open(const QString& path, QString* error) = 0;
    // Writes the document to `path` and makes that its file.
    virtual bool save(doc::DocumentBase& document, const QString& path, QString* error) = 0;
    // Closes it without saving.
    virtual void close(doc::DocumentBase& document) = 0;
    // The built parts assemblies and drawings share.
    virtual assembly::PartCache& cache() = 0;

    // Only with a window.
    virtual bool hasWindow() const { return false; }
    virtual QString renderImage(doc::DocumentBase&, const QString&, const doc::ImageSettings&) {
        return QStringLiteral("Rendering requires an open 3D window.");
    }
    virtual void showSection(doc::DocumentBase&, const std::optional<doc::SectionSpec>&) {}
    virtual bool runCommand(const QString& /*id*/) { return false; }
    virtual QStringList commands() const { return {}; }
    virtual void showStatus(const QString& /*text*/) {}
    // What is picked in the active document: faces and edges of its bodies or components.
    struct Picked {
        QUuid owner;
        TopoDS_Shape shape; // as the body has it (a component's part in part coordinates)
    };
    virtual std::vector<Picked> selection() { return {}; }
};

// Documents without a window, for blcli and --headless.
class HeadlessHost : public Host {
public:
    HeadlessHost();
    ~HeadlessHost() override;

    doc::DocumentBase* active() override;
    std::vector<doc::DocumentBase*> documents() override;
    void activate(doc::DocumentBase& document) override { m_active = &document; }
    doc::DocumentBase* create(doc::DocumentType type, const std::optional<Units>& units, QString* error) override;
    doc::DocumentBase* open(const QString& path, QString* error) override;
    bool save(doc::DocumentBase& document, const QString& path, QString* error) override;
    void close(doc::DocumentBase& document) override;
    assembly::PartCache& cache() override { return *m_cache; }

private:
    std::unique_ptr<assembly::PartCache> m_cache;
    std::vector<std::unique_ptr<doc::DocumentBase>> m_documents;
    QPointer<doc::DocumentBase> m_active; // null: the last one
    int m_count = 0;
};

// Reads a file into a document that is not shown anywhere yet; null with `error`.
std::unique_ptr<doc::DocumentBase> loadDocument(const QString& path, const Units& stepUnits, assembly::PartCache& cache,
                                                QString* error);
// A new, empty one.
std::unique_ptr<doc::DocumentBase> newDocument(doc::DocumentType type, const QString& title, const Units& units,
                                               assembly::PartCache& cache);
// Writes the document to `path` and makes that its file.
bool writeDocument(doc::DocumentBase& document, const QString& path, QString* error);

// Whether the document's file was written by someone else since it was opened or saved here.
bool changedOnDisk(const doc::DocumentBase& document);
// Reads the document's file again into it, as one undo step: what it had is still there to undo.
// False with `error` when the file cannot be read.
bool reloadDocument(doc::DocumentBase& document, const Units& stepUnits, assembly::PartCache& cache, QString* error);
// What opening a file gives when it is open already as `document`: that document; read again from
// the file first when the file changed since and nothing in it is unsaved. Null with `error` when
// the file changed and the document has unsaved changes too.
doc::DocumentBase* reopen(doc::DocumentBase& document, const Units& stepUnits, assembly::PartCache& cache, QString* error);

// A part model from a STEP file (its bodies as imported features). Null model with `error` on failure.
std::optional<doc::PartModel> partFromFile(const QString& path, const Units& units, QString* error);

} // namespace bl::python
