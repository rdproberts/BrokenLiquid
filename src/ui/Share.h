#pragma once

#include <QString>

namespace bl::ui {

class DocumentView;
void shareForBrowser(DocumentView* view, QString path = {});

} // namespace bl::ui
