#pragma once

class QWidget;

namespace bl::doc {
class Document;
}

namespace bl::ui {
void editConfigurations(doc::Document& document, QWidget* parent);
}
