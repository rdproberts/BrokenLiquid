#pragma once

// Running without a window (PLAN.md 6.11): blcli and BrokenLiquid.exe --headless.

#include <QString>
#include <QStringList>

namespace bl::python {

// Writes to the console or the file or pipe standard output (`error`: standard error) goes to: UTF-8
// in files. A window program that was started from a console writes there too.
void print(const QString& text, bool error = false);

// Before the application object: a Linux without a display (a server, a container) is no reason not to start, as
// nothing is shown. Leaves QT_QPA_PLATFORM alone where it is set.
void allowNoDisplay();

// The part all programs without a window do first: the log, crash reports, no kernel chatter.
void prepareHeadless();

// Runs a script with documents but no window. Returns its exit code.
// `params`: "name=value", as bl.params in it.
int runHeadless(const QString& script, const QStringList& arguments, const QStringList& params = {});

} // namespace bl::python
