#pragma once

#include <QString>

namespace bl::ui {

class DocumentView;
void shareForBrowser(DocumentView* view, QString path = {});
// Asks where to, and copies the saved assembly or drawing with every file it uses there.
void packageFiles(DocumentView* view);

} // namespace bl::ui
