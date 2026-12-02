#pragma once

#include <QColor>
#include <QTabWidget>

#include <optional>

namespace bl::ui {

class CommandRegistry;

// Resource Pane (PLAN.md 3.2): right-hand tabbed pane: Home, File Explorer, Appearances (colours
// for faces, bodies and parts); View Palette and Properties are placeholders.
class ResourcePane : public QTabWidget {
    Q_OBJECT
public:
    ResourcePane(CommandRegistry& registry, QWidget* parent = nullptr);

signals:
    void openFileRequested(const QString& path);
    // A colour for the selected faces or bodies, or the whole part with nothing selected; unset:
    // take theirs away.
    void appearanceRequested(const std::optional<QColor>& color);

private:
    QWidget* makeHomePage(CommandRegistry& registry);
    QWidget* makeFileExplorer();
    QWidget* makeAppearances();
    QWidget* makePlaceholder(const QString& title, const QString& text);
};

} // namespace bl::ui
