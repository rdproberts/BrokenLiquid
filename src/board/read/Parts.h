#pragma once

#include "board/Component.h"

namespace bl::board::read {

struct Imported {
    WholePart whole;
    QStringList omitted;
    QStringList problems() const;
};
QStringList symbolNames(std::string_view input);
QList<Imported> partsIn(const QMap<QString, QByteArray>& files);
QList<Imported> importParts(const QStringList& paths);
bool libraryFile(const QString& path);
} // namespace bl::board::read
