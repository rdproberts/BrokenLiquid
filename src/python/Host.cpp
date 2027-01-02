#include "python/Host.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/Context.h"
#include "assembly/AssemblyExchange.h"
#include "assembly/AssemblyFile.h"
#include "board/AssemblyForm.h"
#include "board/BoardDocument.h"
#include "board/CopperFill.h"
#include "board/PageEdit.h"
#include "board/DesignFile.h"
#include "board/Connectors.h"
#include "board/SolidBoard.h"
#include "doc/Document.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Thumbnail.h"
#include "drawing/DrawingDocument.h"
#include "drawing/DrawingFile.h"
#include "drawing/Output.h"
#include "electrical/WiringDocument.h"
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

// The host is the first layer that can see every built-in model. Both the window and
// headless clients use this catalogue. No model library needs to link back to its users.
doc::DocumentTypes& documentTypes() {
    static doc::DocumentTypes types = [] {
        doc::DocumentTypes result;
        using doc::DocumentBase;
        using doc::DocumentSource;
        using assembly::PartCache;
        result.add({
            doc::DocumentType::Part, tr("Part"), QLatin1String(doc::kPartExtension), QStringLiteral("tree-part"),
            tr("BrokenLiquid parts"),
            [](const QString& title, const Units& units, PartCache&) {
                doc::PartModel model;
                model.units = units;
                return std::make_unique<doc::Document>(doc::DocumentType::Part, title, std::move(model));
            },
            [](const DocumentSource& src, PartCache&, QString* error) -> doc::DocumentKind::Owned {
                auto loaded = doc::loadPart(src.file);
                if (!loaded.ok) {
                    *error = loaded.error;
                    return {};
                }
                auto d = std::make_unique<doc::Document>(doc::DocumentType::Part, src.title, std::move(loaded.model));
                d->setFilePath(src.originalPath);
                d->setPlainText(loaded.plainText);
                return d;
            },
            [](DocumentBase& d, const QString& path, QString* error) {
                auto& p = static_cast<doc::Document&>(d);
                return doc::savePart(p.model(), path, error, p.plainText() ? QByteArray() : doc::thumbnailOf(p.model()),
                                     p.plainText());
            },
            [](const DocumentBase& d, const QString& path, QString* error) {
                auto& p = static_cast<const doc::Document&>(d);
                return doc::savePart(p.model(), path, error, {}, p.plainText(), false);
            },
            [](DocumentBase& d, const DocumentBase& fresh, const QString& label) {
                auto& p = static_cast<doc::Document&>(d);
                auto& read = static_cast<const doc::Document&>(fresh);
                p.transact(label, [&](doc::PartModel& m) {
                    m = read.model();
                    return true;
                });
                p.setPlainText(read.plainText());
            },
            [](const DocumentBase& d) { return d.revision() << 32; }, true});
        result.add({
            doc::DocumentType::Assembly, tr("Assembly"), QLatin1String(assembly::kAssemblyExtension),
            QStringLiteral("tree-assembly"), tr("BrokenLiquid assemblies"),
            [](const QString& title, const Units& units, PartCache& cache) {
                assembly::AssemblyModel model;
                model.units = units;
                return std::make_unique<assembly::AssemblyDocument>(title, std::move(model), cache);
            },
            [](const DocumentSource& src, PartCache& cache, QString* error) -> doc::DocumentKind::Owned {
                auto loaded = assembly::loadAssembly(src.file);
                if (!loaded.ok) {
                    *error = loaded.error;
                    return {};
                }
                return std::make_unique<assembly::AssemblyDocument>(src.title, std::move(loaded.model), cache,
                                                                    src.originalPath);
            },
            [](DocumentBase& d, const QString& path, QString* error) {
                const auto& model = static_cast<assembly::AssemblyDocument&>(d).committed();
                return assembly::saveAssembly(model, path, error, assembly::thumbnailOf(model));
            },
            [](const DocumentBase& d, const QString& path, QString* error) {
                return assembly::saveAssembly(static_cast<const assembly::AssemblyDocument&>(d).committed(), path, error);
            },
            [](DocumentBase& d, const DocumentBase& fresh, const QString& label) {
                static_cast<assembly::AssemblyDocument&>(d).transact(label, [&](assembly::AssemblyModel& m) {
                    m = static_cast<const assembly::AssemblyDocument&>(fresh).committed();
                    return true;
                });
            },
            [](const DocumentBase& d) {
                return d.revision() * 2 + static_cast<const assembly::AssemblyDocument&>(d).dragging();
            }});
        result.add({
            doc::DocumentType::Drawing, tr("Drawing"), QLatin1String(drawing::kDrawingExtension),
            QStringLiteral("tree-drawing"), tr("BrokenLiquid drawings"),
            [](const QString& title, const Units& units, PartCache& cache) {
                drawing::DrawingModel model;
                model.units = units;
                model.sheets.front().name = tr("Sheet1");
                return std::make_unique<drawing::DrawingDocument>(title, std::move(model), cache);
            },
            [](const DocumentSource& src, PartCache& cache, QString* error) -> doc::DocumentKind::Owned {
                auto loaded = drawing::loadDrawing(src.file);
                if (!loaded.ok) {
                    *error = loaded.error;
                    return {};
                }
                return std::make_unique<drawing::DrawingDocument>(src.title, std::move(loaded.model), cache,
                                                                    src.originalPath);
            },
            [](DocumentBase& d, const QString& path, QString* error) {
                const auto& model = static_cast<drawing::DrawingDocument&>(d).committed();
                return drawing::saveDrawing(model, path, error, drawing::thumbnailOf(model));
            },
            [](const DocumentBase& d, const QString& path, QString* error) {
                return drawing::saveDrawing(static_cast<const drawing::DrawingDocument&>(d).committed(), path, error);
            },
            [](DocumentBase& d, const DocumentBase& fresh, const QString& label) {
                static_cast<drawing::DrawingDocument&>(d).transact(label, [&](drawing::DrawingModel& m) {
                    m = static_cast<const drawing::DrawingDocument&>(fresh).committed();
                    return true;
                });
            },
            [](const DocumentBase& d) {
                return d.revision() * 2 + static_cast<const drawing::DrawingDocument&>(d).previewing();
            }});
        result.add({
            board::kBoardType, tr("Circuit Board"), QLatin1String(board::kDesignExtension), QStringLiteral("tree-board"),
            tr("BrokenLiquid circuit boards"),
            [](const QString& title, const Units& units, PartCache&) {
                const bool inches = units.system == UnitSystem::Inch;
                return std::make_unique<board::BoardDocument>(
                    title, board::newDesign(units, inches ? drawing::DraftingStandard::Ansi : drawing::DraftingStandard::Iso));
            },
            [](const DocumentSource& src, PartCache&, QString* error) -> doc::DocumentKind::Owned {
                auto loaded = board::loadDesign(src.file);
                if (!loaded.ok) {
                    *error = loaded.error;
                    return {};
                }
                auto d = std::make_unique<board::BoardDocument>(src.title, std::move(loaded.design));
                d->setFilePath(src.originalPath);
                d->setPlainText(loaded.plainText);
                return d;
            },
            [](DocumentBase& d, const QString& path, QString* error) {
                const board::Design design = static_cast<board::BoardDocument&>(d).copper().forFile();
                return board::saveDesign(design, path, error, d.plainText() ? QByteArray() : board::thumbnailOf(design), d.plainText());
            },
            [](const DocumentBase& d, const QString& path, QString* error) {
                return board::saveDesign(static_cast<const board::BoardDocument&>(d).copper().forRecovery(), path, error, {}, d.plainText());
            },
            [](DocumentBase& d, const DocumentBase& fresh, const QString& label) {
                static_cast<board::BoardDocument&>(d).transact(label, [&](board::Design& design) {
                    design = static_cast<const board::BoardDocument&>(fresh).design();
                    return true;
                });
                d.setPlainText(fresh.plainText());
            },
            [](const DocumentBase& d) {
                return d.revision() * 2 + static_cast<const board::BoardDocument&>(d).previewing();
            },
            true, true});
        // In assemblies and drawings a board is a part.
        assembly::addPartReader({QLatin1String(board::kDesignExtension), tr("Circuit Board"), QStringLiteral("tree-board"),
                                 [](const QString& path, QString& error) {
                                     board::LoadedSolid loaded = board::loadSolid(path);
                                     error = loaded.error;
                                     return loaded.part;
                                 },
                                 board::designFileId,
                                 [](const QString& path, QString& error) { return board::connectorPins(path, error); }});
        result.add(electrical::wiringKind());
        return result;
    }();
    return types;
}

std::unique_ptr<doc::DocumentBase> newDocument(doc::DocumentType type, const QString& title, const Units& units,
                                               assembly::PartCache& cache) {
    const auto* kind = documentTypes().find(type);
    return kind ? kind->create(title, units, cache) : nullptr;
}

std::unique_ptr<doc::DocumentBase> loadDocument(const QString& path, const Units& stepUnits, assembly::PartCache& cache,
                                                QString* error) {
    const QFileInfo info(path);
    const QString title = info.completeBaseName();
    if (documentTypes().forFile(path)) {
        return documentTypes().open({path, title, path}, cache, error);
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
    *error = doc::DocumentTypes::unknownFile(path);
    return nullptr;
}

bool writeDocument(doc::DocumentBase& document, const QString& path, QString* error) {
    const auto* kind = documentTypes().find(document.type());
    if (!kind) {
        *error = doc::DocumentTypes::unknownFile(path);
        return false;
    }
    if (auto* assembly = qobject_cast<assembly::AssemblyDocument*>(&document); assembly && assembly->usesFile(path)) {
        *error = tr("%1 is used in this assembly: save it under another name.").arg(QFileInfo(path).fileName());
        return false;
    }
    doc::SavingAs as(document, path);
    const bool ok = kind->write(document, path, error);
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
    const auto* kind = documentTypes().find(document.type());
    if (!kind || fresh->type() != document.type() || !kind->replace) {
        *error = tr("%1 cannot be reloaded into this document.").arg(QFileInfo(path).fileName());
        return false;
    }
    kind->replace(document, *fresh, tr("Reload"));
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

doc::DocumentBase* HeadlessHost::create(doc::DocumentType type, const std::optional<Units>& units, QString* error) {
    const auto* kind = documentTypes().find(type);
    if (!kind) {
        *error = tr("This document type is not registered.");
        return nullptr;
    }
    m_documents.push_back(kind->create(kind->name + QString::number(++m_count), units.value_or(Units{}), *m_cache));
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
        board::watchDesign(d.get(), other.get());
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
