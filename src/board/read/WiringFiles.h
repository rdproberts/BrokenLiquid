#pragma once
#include "electrical/HarnessText.h"

namespace bl::board::read {
electrical::exchange::Input wiringInput(const QByteArray& bytes);
electrical::exchange::Input openWiring(const QString& path);
QString wiringFormat(const QString& path);
QByteArray wiringBytes(const electrical::Project& p, const QString& format);
void writeWiring(const electrical::Project& p, const QString& path, QString format = {});
} // namespace bl::board::read
