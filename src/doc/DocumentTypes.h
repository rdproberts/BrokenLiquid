#pragma once

#include "doc/Autosave.h"
#include "doc/DocumentBase.h"

#include <QFileInfo>
#include <QStringList>

#include <deque>
#include <functional>
#include <memory>

namespace bl::assembly {
class PartCache;
}

namespace bl::doc {

// A reader gets the copy to read and the path to resolve links against. After a crash the
// copy is in the recovery folder, while the links are still relative to the original.
struct DocumentSource {
    QString file;
    QString title;
    QString originalPath;
};

struct DocumentKind {
    using Owned = std::unique_ptr<DocumentBase>;
    DocumentType type;
    QString name;
    QString extension; // no dot
    QString icon;
    QString filterName;
    std::function<Owned(const QString&, const Units&, assembly::PartCache&)> create;
    std::function<Owned(const DocumentSource&, assembly::PartCache&, QString*)> read;
    std::function<bool(DocumentBase&, const QString&, QString*)> write;
    std::function<bool(const DocumentBase&, const QString&, QString*)> autosave;
    std::function<void(DocumentBase&, const DocumentBase&, const QString&)> replace;
    // A drag can end without advancing the revision. Its committed copy then needs writing again.
    std::function<quint64(const DocumentBase&)> content;
    bool text = false;    // can be saved as one readable text file as well
    bool preview = false; // unfinished: offered only to those who turned it on in Options; its files always open
    QString suffix() const { return QLatin1Char('.') + extension; }
    QString pattern() const { return QLatin1Char('*') + suffix(); }
    QString filter() const { return filterName + QStringLiteral(" (") + pattern() + QLatin1Char(')'); }
};

// Register at start-up. Entries and their addresses stay valid as other types are added.
class DocumentTypes {
public:
    bool add(DocumentKind kind) {
        if (kind.type.key.isEmpty() || kind.name.isEmpty() || kind.extension.isEmpty() ||
            !kind.create || !kind.read || !kind.write || !kind.autosave || find(kind.type)) {
            return false;
        }
        for (QChar c : kind.extension) {
            if (!c.isLetterOrNumber()) {
                return false;
            }
        }
        if (forFile(kind.suffix())) {
            return false;
        }
        m_kinds.push_back(std::move(kind));
        return true;
    }

    const DocumentKind* find(const DocumentType& type) const {
        for (const auto& kind : m_kinds) {
            if (kind.type == type) {
                return &kind;
            }
        }
        return nullptr;
    }

    const DocumentKind* forFile(const QString& path) const {
        const QString suffix = QFileInfo(path).suffix();
        for (const auto& kind : m_kinds) {
            if (suffix.compare(kind.extension, Qt::CaseInsensitive) == 0) {
                return &kind;
            }
        }
        return nullptr;
    }

    const std::deque<DocumentKind>& all() const { return m_kinds; }
    QStringList suffixes() const {
        QStringList result;
        for (const auto& kind : m_kinds) {
            result << kind.suffix();
        }
        return result;
    }
    QStringList patterns() const {
        QStringList result;
        for (const auto& kind : m_kinds) {
            result << kind.pattern();
        }
        return result;
    }

    static QString unknownFile(const QString& path) {
        return DocumentBase::tr("BrokenLiquid cannot open %1.").arg(QFileInfo(path).fileName());
    }

    DocumentKind::Owned open(const DocumentSource& source, assembly::PartCache& cache, QString* error) const {
        if (const auto* kind = forFile(source.file)) {
            return kind->read(source, cache, error);
        }
        *error = unknownFile(source.file);
        return {};
    }

    bool autosave(AutosaveSession& session, const DocumentBase& d, QString* error) const {
        const auto* kind = find(d.type());
        if (!kind) {
            *error = DocumentBase::tr("This document type is not registered.");
            return false;
        }
        const auto save = [&](const QString& path, QString* why) { return kind->autosave(d, path, why); };
        return session.write(d.id(), kind->extension, save, d.title(), d.filePath(),
                             kind->content ? kind->content(d) : d.revision(), error);
    }

    DocumentKind::Owned recover(const RecoverableDocument& saved, assembly::PartCache& cache, QString* error) const {
        QString path = saved.file;
        if (path.endsWith(QLatin1String(".bak"))) {
            path.chop(4);
        }
        const auto* kind = forFile(path);
        if (!kind) {
            *error = unknownFile(path);
            return {};
        }
        auto d = kind->read({saved.file, saved.title, saved.originalPath}, cache, error);
        if (d) {
            d->markRecovered();
        }
        return d;
    }

private:
    std::deque<DocumentKind> m_kinds;
};

} // namespace bl::doc
