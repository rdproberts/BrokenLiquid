#pragma once

// The files an assembly or a drawing is made of (PLAN.md 9.2): which they are, whether they are beside it, and a
// copy of all of them together that needs nothing else.

#include <QString>
#include <QStringList>

#include <vector>

namespace bl::doc {
class DocumentBase;
}

namespace bl::drawing {

struct UsedFile {
    QString path;        // absolute
    QStringList usedBy;  // the document's title, or the sub-assembly files that use it
    int times = 0;       // how many components or views use it
    bool missing = false;
    bool outside = false; // not in the document's folder or below: it is left behind when that is copied
    QString instead;      // taken from there because it is not where it should be: why
};

// Every part and assembly file `document` uses, those in its sub-assemblies too, each once, as first met.
std::vector<UsedFile> usedFiles(const doc::DocumentBase& document);

// Copies the saved file of `document` and every file it uses to `target`: a folder that is empty or not there yet,
// or a .zip file. Files keep their places below the document's folder; others go to a folder "Other Files" beside
// it. The copies use each other. Gives back the path of the document's copy (of the .zip file); empty with `error`
// when a file is missing, the document is not saved, or something cannot be written: then nothing is left there.
QString package(const doc::DocumentBase& document, const QString& target, QString* error);

} // namespace bl::drawing
