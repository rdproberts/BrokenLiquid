#include "doc/DocumentBase.h"

namespace bl::doc {

DocumentBase::DocumentBase(DocumentType type, QString title, QObject* parent)
    : QObject(parent), m_type(type), m_title(std::move(title)) {}

void DocumentBase::setTitle(const QString& title) {
    if (title != m_title) {
        m_title = title;
        emit titleChanged(title);
    }
}

} // namespace bl::doc
