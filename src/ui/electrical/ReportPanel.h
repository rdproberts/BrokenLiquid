#pragma once

class QWidget;
namespace bl {
namespace electrical {
class WiringDocument;
}
namespace ui {
QWidget* reportPanel(electrical::WiringDocument& document, QWidget* parent);
}
} // namespace bl
