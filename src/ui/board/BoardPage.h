#pragma once

class QWidget;

namespace bl::doc {
class DocumentBase;
}

namespace bl::ui {

// The middle of a circuit board's tab.
QWidget* boardPage(doc::DocumentBase* document, QWidget* parent);

} // namespace bl::ui
