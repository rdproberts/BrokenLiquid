#pragma once

#include "core/UndoHistory.h"
#include "doc/DocumentTypes.h"
#include "electrical/BoardDevice.h"

#include <QDateTime>

namespace bl::electrical {

inline const doc::DocumentType kElectricalType{QStringLiteral("electrical")};
doc::DocumentKind wiringKind();

class WiringDocument : public doc::DocumentBase {
    Q_OBJECT
public:
    WiringDocument(QString title, Project project, const QString& file = {});

    const Project& project() const { return m_project; }
    const Connections& connections() const { return m_connections; }
    const QString& assemblyProblem() const { return m_problem; }

    // What is different on its boards from what it knows of them (BoardDevice.h), and by device why a board cannot be read.
    const QList<BoardChange>& boardChanges() const { return m_boardChanges; }
    const QHash<QUuid, QString>& boardProblems() const { return m_boardProblems; }
    void lookAtBoards(); // reads again those whose file is another one by now. Says so with boardsChanged()
    bool updateBoards(const QSet<QUuid>& devices = {}); // takes over how they are; empty: all
    bool transact(const QString& label, const std::function<bool(Project&)>& change);
    // Keeps the places a wiring diagram is first drawn at, so that later edits leave it as it was seen. Looking at it is no
    // change of the project: there is no undo step, and nothing to save.
    void keepDiagram();

    Units units() const override { return m_project.units; }
    QUuid fileId() const override { return m_project.id; }
    void setFileId(const QUuid& id) override { m_project.id = id; }
    bool canUndo() const override { return m_history.canUndo(); }
    bool canRedo() const override { return m_history.canRedo(); }
    QString undoLabel() const override { return QString::fromStdString(m_history.undoLabel()); }
    QString redoLabel() const override { return QString::fromStdString(m_history.redoLabel()); }
    void undo() override;
    void redo() override;
    size_t undoMark() override { return m_history.mark(); }
    void joinUndo(size_t mark, const QString& label) override;
    bool isModified() const override { return !m_history.isClean(); }
    void regenerate() override;
    void markSaved() override;
    void markRecovered() override;
    bool isPristine() const override;

signals:
    void boardsChanged();

private:
    bool find(FileLink& link, const QString& extensions) const; // at its place, or moved with the project
    void compareBoards();
    void resolveAssembly();
    void resolveBoards();
    void show(Project project);
    Project m_project;
    Connections m_connections;
    QString m_problem;
    struct ReadBoard { // as it was when it was read last
        QDateTime modified;
        BoardPins pins;
        QString problem;
    };
    QHash<QString, ReadBoard> m_boards; // by file
    QList<BoardChange> m_boardChanges;
    QHash<QUuid, QString> m_boardProblems;
    UndoHistory<Project> m_history;
};

} // namespace bl::electrical
