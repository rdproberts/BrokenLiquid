#include "python/Host.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/Context.h"
#include "assembly/AssemblyExchange.h"
#include "assembly/AssemblyFile.h"
#include "doc/Document.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Thumbnail.h"
#include "drawing/DrawingDocument.h"
#include "drawing/DrawingFile.h"
#include "drawing/Output.h"
#include "kernel/Import.h"

#include <QCoreApplication>
#include <QFileInfo>

#include <algorithm>

namespace bl::python {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("Scripts", text); }

} // namespace

std::optional<doc::PartModel> partFromFile(const QString& path, const Units& units, QString* error) {
    const kernel::ImportResult result = kernel::importFile(path.toStdWString());
    if (!result.ok || result.roots.empty()) {
        *error = result.ok ? tr("The file has no shapes.") : QString::fromStdString(result.error);
        return std::nullopt;
    }
    doc::PartModel model;
    model.units = units;
    doc::addImported(model, result, path);
    return model;
}

std::unique_ptr<doc::DocumentBase> newDocument(doc::DocumentType type, const QString& title, const Units& units,
                                               assembly::PartCache& cache) {
    switch (type) {
    case doc::DocumentType::Part: {
        doc::PartModel model;
        model.units = units;
        return std::make_unique<doc::Document>(type, title, std::move(model));
    }
    case doc::DocumentType::Assembly: {
        assembly::AssemblyModel model;
        model.units = units;
        return std::make_unique<assembly::AssemblyDocument>(title, std::move(model), cache);
    }
    case doc::DocumentType::Drawing: {
        drawing::DrawingModel model;
        model.units = units;
        model.sheets.front().name = tr("Sheet1");
        return std::make_unique<drawing::DrawingDocument>(title, std::move(model), cache);
    }
    }
    return nullptr;
}

std::unique_ptr<doc::DocumentBase> loadDocument(const QString& path, const Units& stepUnits, assembly::PartCache& cache,
                                                QString* error) {
    const QFileInfo info(path);
    const QString extension = info.suffix().toLower();
    const QString title = info.completeBaseName();
    if (extension == QLatin1String("blpart")) {
        doc::LoadedPart loaded = doc::loadPart(path);
        if (!loaded.ok) {
            *error = loaded.error;
            return nullptr;
        }
        auto d = std::make_unique<doc::Document>(doc::DocumentType::Part, title, std::move(loaded.model));
        d->setFilePath(path);
        d->setPlainText(loaded.plainText);
        return d;
    }
    if (extension == QLatin1String("blasm")) {
        assembly::LoadedAssembly loaded = assembly::loadAssembly(path);
        if (!loaded.ok) {
            *error = loaded.error;
            return nullptr;
        }
        return std::make_unique<assembly::AssemblyDocument>(title, std::move(loaded.model), cache, path);
    }
    if (extension == QLatin1String("bldraw")) {
        drawing::LoadedDrawing loaded = drawing::loadDrawing(path);
        if (!loaded.ok) {
            *error = loaded.error;
            return nullptr;
        }
        return std::make_unique<drawing::DrawingDocument>(title, std::move(loaded.model), cache, path);
    }
    if (doc::isImportFile(path) || doc::isOutlineFile(path)) { // STEP, IGES, BREP, meshes; a DXF or SVG file as a sketch
        std::optional<doc::PartModel> model =
            doc::isOutlineFile(path) ? doc::partOfOutline(path, stepUnits, error, nullptr, error) : partFromFile(path, stepUnits, error);
        if (!model) {
            return nullptr;
        }
        auto d = std::make_unique<doc::Document>(doc::DocumentType::Part, title, std::move(*model));
        d->setFilePath(path);
        return d;
    }
    *error = tr("BrokenLiquid cannot open %1.").arg(info.fileName());
    return nullptr;
}

bool writeDocument(doc::DocumentBase& document, const QString& path, QString* error) {
    bool ok = false;
    if (auto* assembly = qobject_cast<assembly::AssemblyDocument*>(&document); assembly && assembly->usesFile(path)) {
        *error = tr("%1 is used in this assembly: save it under another name.").arg(QFileInfo(path).fileName());
        return false;
    }
    doc::SavingAs as(document, path);
    if (auto* part = qobject_cast<doc::Document*>(&document)) {
        ok = doc::savePart(part->model(), path, error,
                           part->plainText() ? QByteArray() : doc::thumbnailOf(part->model()), part->plainText());
    } else if (auto* assembly = qobject_cast<assembly::AssemblyDocument*>(&document)) {
        ok = assembly::saveAssembly(assembly->committed(), path, error, assembly::thumbnailOf(assembly->committed()));
    } else if (auto* drawing = qobject_cast<drawing::DrawingDocument*>(&document)) {
        ok = drawing::saveDrawing(drawing->committed(), path, error, drawing::thumbnailOf(drawing->committed()));
    }
    if (ok) {
        as.saved();
        document.setFilePath(path);
        document.setTitle(QFileInfo(path).completeBaseName());
        document.markSaved();
    }
    return ok;
}

bool changedOnDisk(const doc::DocumentBase& document) {
    if (document.filePath().isEmpty() || !document.fileTime().isValid()) {
        return false;
    }
    const QFileInfo info(document.filePath());
    return info.exists() && info.lastModified() != document.fileTime();
}

bool reloadDocument(doc::DocumentBase& document, const Units& stepUnits, assembly::PartCache& cache, QString* error) {
    const QString path = document.filePath();
    const std::unique_ptr<doc::DocumentBase> fresh = loadDocument(path, stepUnits, cache, error);
    if (!fresh) {
        return false;
    }
    const QString label = tr("Reload");
    if (auto* part = qobject_cast<doc::Document*>(&document)) {
        const auto* read = qobject_cast<const doc::Document*>(fresh.get());
        if (!read) {
            *error = tr("%1 is not a part any more.").arg(QFileInfo(path).fileName());
            return false;
        }
        part->transact(label, [&](doc::PartModel& m) {
            m = read->model();
            return true;
        });
        part->setPlainText(read->plainText());
    } else if (auto* assembly = qobject_cast<assembly::AssemblyDocument*>(&document)) {
        const auto* read = qobject_cast<const assembly::AssemblyDocument*>(fresh.get());
        if (!read) {
            *error = tr("%1 is not an assembly any more.").arg(QFileInfo(path).fileName());
            return false;
        }
        assembly->transact(label, [&](assembly::AssemblyModel& m) {
            m = read->committed();
            return true;
        });
    } else if (auto* drawing = qobject_cast<drawing::DrawingDocument*>(&document)) {
        const auto* read = qobject_cast<const drawing::DrawingDocument*>(fresh.get());
        if (!read) {
            *error = tr("%1 is not a drawing any more.").arg(QFileInfo(path).fileName());
            return false;
        }
        drawing->transact(label, [&](drawing::DrawingModel& m) {
            m = read->committed();
            return true;
        });
    }
    document.setFilePath(path); // the file's time as now read
    document.markSaved();
    return true;
}

doc::DocumentBase* reopen(doc::DocumentBase& document, const Units& stepUnits, assembly::PartCache& cache, QString* error) {
    if (!changedOnDisk(document)) {
        return &document;
    }
    if (document.isModified()) {
        *error = tr("%1 is open with changes that are not saved, and the file was changed since it was opened. "
                    "Save it under another name, or close it without saving, then open it again.")
                     .arg(QFileInfo(document.filePath()).fileName());
        return nullptr;
    }
    return reloadDocument(document, stepUnits, cache, error) ? &document : nullptr;
}

HeadlessHost::HeadlessHost() : m_cache(std::make_unique<assembly::PartCache>()) {}
HeadlessHost::~HeadlessHost() { m_documents.clear(); }

doc::DocumentBase* HeadlessHost::active() {
    return m_active ? m_active.data() : m_documents.empty() ? nullptr : m_documents.back().get();
}

std::vector<doc::DocumentBase*> HeadlessHost::documents() {
    std::vector<doc::DocumentBase*> all;
    for (const auto& d : m_documents) {
        all.push_back(d.get());
    }
    return all;
}

doc::DocumentBase* HeadlessHost::create(doc::DocumentType type, const std::optional<Units>& units, QString* /*error*/) {
    const char* const name = type == doc::DocumentType::Part       ? "Part%1"
                             : type == doc::DocumentType::Assembly ? "Assembly%1"
                                                                   : "Drawing%1";
    m_documents.push_back(newDocument(type, tr(name).arg(++m_count), units.value_or(Units{}), *m_cache));
    m_active = m_documents.back().get();
    return m_documents.back().get();
}

doc::DocumentBase* HeadlessHost::open(const QString& path, QString* error) {
    for (const auto& d : m_documents) {
        if (!d->filePath().isEmpty() && QFileInfo(d->filePath()) == QFileInfo(path)) {
            m_active = d.get();
            return reopen(*d, Units{}, *m_cache, error);
        }
    }
    std::unique_ptr<doc::DocumentBase> d = loadDocument(path, Units{}, *m_cache, error);
    if (!d) {
        return nullptr;
    }
    for (const auto& other : m_documents) {
        assembly::watchContext(d.get(), other.get());
    }
    m_documents.push_back(std::move(d));
    m_active = m_documents.back().get();
    return m_documents.back().get();
}

bool HeadlessHost::save(doc::DocumentBase& document, const QString& path, QString* error) {
    if (!writeDocument(document, path, error)) {
        return false;
    }
    for (const auto& other : m_documents) {
        if (other.get() != &document && !other->filePath().isEmpty() && QFileInfo(other->filePath()) == QFileInfo(path)) {
            // The file is this document's now: the other one's next save() must not write over it.
            other->setFilePath({});
            if (!other->isModified()) {
                other->markRecovered();
            }
        }
    }
    return true;
}

void HeadlessHost::close(doc::DocumentBase& document) {
    std::erase_if(m_documents, [&document](const auto& d) { return d.get() == &document; });
}

} // namespace bl::python
