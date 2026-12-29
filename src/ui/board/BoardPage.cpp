#include "ui/board/BoardPage.h"

#include "ui/board/SchematicView.h"

#include <QVBoxLayout>

namespace bl::ui {

BoardPage::BoardPage(board::BoardDocument* document, QWidget* parent) : QWidget(parent), m_schematic(new SchematicView(document, this)) {
    setObjectName(QStringLiteral("BoardPage"));
    setFocusProxy(m_schematic);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_schematic);
}

SheetCanvas* BoardPage::canvas() const { return m_schematic; }

QWidget* boardPage(doc::DocumentBase* document, QWidget* parent) { return new BoardPage(qobject_cast<board::BoardDocument*>(document), parent); }

} // namespace bl::ui
