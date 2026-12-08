#pragma once

class QMainWindow;

namespace bl::ui {

// Long modelling operations in the program: Esc held down stops one that has run a moment, and one
// that runs longer than a moment shows the busy cursor and says on `window`'s status bar how to stop it.
void watchLongOperations(QMainWindow* window);

} // namespace bl::ui
