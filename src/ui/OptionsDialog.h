#pragma once

#include "core/Units.h"

#include <QDialog>

#include <optional>

class QCheckBox;
class QComboBox;
class QListWidget;
class QDoubleSpinBox;
class QSpinBox;
class QStackedWidget;
class QTabWidget;

namespace bl {
class Settings;
}

namespace bl::ui {

class CommandRegistry;
class KeyboardPage;
class ControllerPage;
class AssistantOptions;

// Tools > Options (PLAN.md 7.7): application settings are per user (Settings), document settings
// belong to the active document and change through an undoable transaction.
class OptionsDialog : public QDialog {
    Q_OBJECT
public:
    // `document` is the active document's units, or null when no document is open.
    OptionsDialog(CommandRegistry& registry, const Units* document, const QString& documentTitle, QWidget* parent = nullptr);

    void showDocumentSettings();
    void showKeyboard();
    void showAssistant();

    // After exec(): the document units if the user changed them.
    std::optional<Units> changedDocumentUnits() const { return m_changedUnits; }

    void accept() override;

private:
    QWidget* makeAppSettings();
    QWidget* makeDocumentSettings(const Units& units);
    enum Page { General, View, Keyboard, DefaultUnits, Files, Export, Controller, Assistant };
    void load(const Settings& settings, Page page); // one page's fields
    void loadAll(const Settings& settings);
    void resetPage(); // the one shown; takes effect with OK
    void resetAll();

    CommandRegistry& m_registry;
    QTabWidget* m_tabs;
    QListWidget* m_pages = nullptr; // of the application settings
    // Application settings
    QComboBox* m_theme = nullptr;
    QCheckBox* m_splash = nullptr;
    QCheckBox* m_updates = nullptr;
    QCheckBox* m_boards = nullptr;
    QCheckBox* m_electrical = nullptr;
    QComboBox* m_scale = nullptr;
    QComboBox* m_navigation = nullptr;
    QCheckBox* m_reverseZoom = nullptr;
    QCheckBox* m_contextToolbar = nullptr;
    QCheckBox* m_colorBlind = nullptr;
    KeyboardPage* m_keyboard = nullptr;
    ControllerPage* m_controller = nullptr;
    AssistantOptions* m_assistant = nullptr;
    QComboBox* m_defaultUnits = nullptr;
    QSpinBox* m_defaultDecimals = nullptr;
    QSpinBox* m_recentMax = nullptr;
    QSpinBox* m_autosaveMinutes = nullptr;
    QComboBox* m_meshQuality = nullptr;
    QDoubleSpinBox* m_meshTolerance = nullptr;
    QComboBox* m_stlFormat = nullptr;
    // Document settings
    QComboBox* m_docUnits = nullptr;
    QSpinBox* m_docDecimals = nullptr;
    QSpinBox* m_docAngleDecimals = nullptr;
    std::optional<Units> m_initialUnits;
    std::optional<Units> m_changedUnits;
};

} // namespace bl::ui
