#pragma once

#include "core/Units.h"

#include <QObject>
#include <QString>

namespace bl::doc {
class Document;
}

namespace bl::ui {

class DocumentView;
class PropertyPanel;

// What a running command can reach. Implemented by the main window.
class CommandHost {
public:
    virtual ~CommandHost() = default;
    virtual PropertyPanel& panel() = 0;
    virtual DocumentView* activeView() = 0;
    virtual doc::Document* activeDocument() = 0;
    virtual Units units() const = 0;
    virtual void showStatus(const QString& text, int ms = 4000) = 0;
    // Permanent status-bar text (e.g. "Under Defined"); empty restores the default.
    virtual void setStateText(const QString& text) = 0;
};

// A command that takes input in the Property Panel (PLAN.md 7.3) and finishes with OK or Cancel.
// Life cycle: start() -> selectionChanged()* / unitsChanged()* -> accept() or cancel().
class InteractiveCommand : public QObject {
    Q_OBJECT
public:
    explicit InteractiveCommand(CommandHost& host) : m_host(host) {}

    virtual QString id() const = 0;
    virtual QString title() const = 0;
    virtual QString iconName() const = 0;
    virtual bool confirms() const { return true; } // false: tool window with a Close button only

    virtual void start() = 0;
    virtual void selectionChanged() {}
    virtual void unitsChanged() {}
    // OK pressed: apply. Return false to keep the command open (e.g. missing input).
    virtual bool accept() { return true; }
    // Cancel pressed or another command started: undo any preview.
    virtual void cancel() {}
    // Asked before cancel() when the user cancels; return false to stay open.
    virtual bool confirmCancel() { return true; }
    // Work in it that is not in the document yet and would be missed (an open sketch's lines).
    virtual bool hasChanges() const { return false; }
    // Starting another command or switching documents: accept (true) or cancel (false) this one?
    virtual bool keepOnInterrupt() const { return false; }

    // Keys while the command runs. Return true when handled; Enter/Esc otherwise finish the command.
    virtual bool enterPressed() { return false; }
    virtual bool escapePressed() { return false; }
    virtual void deletePressed() {}

    // Commands with their own undo history (the sketch editor) take over Undo/Redo.
    virtual bool handlesUndo() const { return false; }
    virtual bool canUndo() const { return false; }
    virtual bool canRedo() const { return false; }
    virtual void undo() {}
    virtual void redo() {}

signals:
    void finishRequested(); // the command wants to close itself (as if OK was pressed)
    void stateChanged();    // undo availability, active tool... changed

protected:
    // A preview's warning or error in the status bar. An empty text takes away the last one
    // shown, so a warning from an earlier preview does not outlive the problem.
    void showPreviewMessage(const QString& text, int ms = 6000) {
        if (!text.isEmpty()) {
            m_host.showStatus(text, ms);
            m_previewMessage = true;
        } else if (m_previewMessage) {
            m_host.showStatus(QString(), 1);
            m_previewMessage = false;
        }
    }

    CommandHost& m_host;

private:
    bool m_previewMessage = false;
};

} // namespace bl::ui
