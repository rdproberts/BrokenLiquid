#pragma once

#include <QColor>
#include <QList>
#include <QPair>
#include <QString>
#include <QTabWidget>

#include <optional>

class QLabel;
class QPushButton;
class QTableWidget;

namespace bl::ui {

class CommandRegistry;

// Resource Pane (PLAN.md 3.2): right-hand tabbed pane: Home, File Explorer, Appearances (colours
// for faces, bodies and parts), the View Palette (standard views for drawings) and Properties (the
// part's custom properties).
class ResourcePane : public QTabWidget {
    Q_OBJECT
public:
    ResourcePane(CommandRegistry& registry, QWidget* parent = nullptr);

    // The custom properties (name, value) of the active part; unset: no part is open.
    void showProperties(const std::optional<QList<QPair<QString, QString>>>& properties);

signals:
    // A standard view was clicked (drawing::Orientation).
    void viewRequested(int orientation);
    void openFileRequested(const QString& path);
    // A colour for the selected faces or bodies, or the whole part with nothing selected; unset:
    // take theirs away.
    void appearanceRequested(const std::optional<QColor>& color);
    // The user changed the properties table (rows without a name are left out).
    void propertiesEdited(const QList<QPair<QString, QString>>& properties);

private:
    QWidget* makeHomePage(CommandRegistry& registry);
    QWidget* makeFileExplorer();
    QWidget* makeViewPalette();
    QWidget* makeAppearances();
    QWidget* makeProperties();
    void emitProperties();

    QTableWidget* m_properties = nullptr;
    QPushButton* m_addProperty = nullptr;
    QPushButton* m_removeProperty = nullptr;
    QLabel* m_propertiesHint = nullptr;
    bool m_fillingProperties = false;
};

} // namespace bl::ui
