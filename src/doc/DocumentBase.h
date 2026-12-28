#pragma once

#include "core/Units.h"

#include <QDateTime>
#include <QFileInfo>
#include <QObject>
#include <QString>
#include <QUuid>

namespace bl::doc {

// Stable keys are independent of translated names and file endings.
struct DocumentType {
    QString key;
    bool operator==(const DocumentType&) const = default;

    static const DocumentType Part, Assembly, Drawing;
};

inline const DocumentType DocumentType::Part{QStringLiteral("part")};
inline const DocumentType DocumentType::Assembly{QStringLiteral("assembly")};
inline const DocumentType DocumentType::Drawing{QStringLiteral("drawing")};

// What every open document has, whatever its type (parts: Document; assemblies:
// assembly::AssemblyDocument): a title and file, named undoable changes, a saved state. The window
// works through this for tabs, saving, undo and autosave; type-specific commands cast down.
class DocumentBase : public QObject {
    Q_OBJECT
public:
    DocumentBase(DocumentType type, QString title, QObject* parent = nullptr);

    DocumentType type() const { return m_type; }
    // Identifies the open document for this session (autosave file names); not saved.
    const QUuid& id() const { return m_id; }
    // Goes up with every change to the model (edits, undo, redo, rebuild).
    quint64 revision() const { return m_revision; }
    QString title() const { return m_title; }
    void setTitle(const QString& title);
    // File the document was opened from or last saved to.
    QString filePath() const { return m_filePath; }
    void setFilePath(const QString& path) {
        m_filePath = path;
        m_fileTime = path.isEmpty() ? QDateTime() : QFileInfo(path).lastModified();
    }
    // When that file was last written, as of then: another time means that someone else changed it.
    QDateTime fileTime() const { return m_fileTime; }

    virtual Units units() const = 0;

    // The file's own id: assemblies and drawings find it by this after it moved.
    virtual QUuid fileId() const = 0;
    virtual void setFileId(const QUuid& id) = 0;
    // Whether it is saved as plain text, for version control (kinds that can be: DocumentKind::text): as its file was, or
    // as chosen in Save As.
    bool plainText() const { return m_plainText; }
    void setPlainText(bool on) { m_plainText = on; }

    // Whether a copy saved under another name must keep it.
    virtual bool keepsFileId() const { return false; }

    virtual bool canUndo() const = 0;
    virtual bool canRedo() const = 0;
    virtual QString undoLabel() const = 0;
    virtual QString redoLabel() const = 0;
    virtual void undo() = 0;
    virtual void redo() = 0;
    // Everything done since undoMark() as one undo step (a script's changes).
    virtual size_t undoMark() = 0;
    virtual void joinUndo(size_t mark, const QString& label) = 0;

    virtual bool isModified() const = 0;
    // Builds everything again from what the document is made of (Edit > Rebuild); no undo step.
    virtual void regenerate() = 0;
    virtual void markSaved() = 0;
    // The model did not come from its file as is (recovered from an autosave): it counts as modified.
    virtual void markRecovered() = 0;
    // A fresh, unchanged document: opening a file may reuse it.
    virtual bool isPristine() const = 0;

signals:
    void modelChanged();
    void historyChanged();
    void titleChanged(const QString& title);

protected:
    void modelReplaced() {
        ++m_revision;
        emit modelChanged();
    }

private:
    QUuid m_id = QUuid::createUuid();
    DocumentType m_type;
    QString m_title;
    QString m_filePath;
    QDateTime m_fileTime;
    quint64 m_revision = 0;
    bool m_plainText = false;
};

// While a document is saved to `path`: beside the file it came from, that is another file, with an id
// of its own. Without saved() the document gets its old one back.
class SavingAs {
public:
    SavingAs(DocumentBase& document, const QString& path) : m_document(document), m_before(document.fileId()) {
        const QFileInfo was(document.filePath()), now(path);
        if (!document.filePath().isEmpty() && was.exists() && was != now && !document.keepsFileId()) {
            document.setFileId(QUuid::createUuid());
        }
    }
    ~SavingAs() {
        if (!m_saved && m_document.fileId() != m_before) {
            m_document.setFileId(m_before);
        }
    }
    SavingAs(const SavingAs&) = delete;
    SavingAs& operator=(const SavingAs&) = delete;
    void saved() { m_saved = true; }

private:
    DocumentBase& m_document;
    QUuid m_before;
    bool m_saved = false;
};

} // namespace bl::doc
