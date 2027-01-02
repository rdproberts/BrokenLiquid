#pragma once
class QWidget;
namespace bl::electrical {
class WiringDocument;
}
namespace bl::ui {
QWidget* diagramPanel(electrical::WiringDocument& project, QWidget* parent);
} // namespace bl::ui
