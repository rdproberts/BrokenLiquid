#pragma once
#include <QJsonObject>
namespace bl::electrical::exchange {
// A bounded reader for harness descriptions. Scalars keep their spelling, including pin numbers.
QJsonObject yamlMap(const QString& text);
} // namespace bl::electrical::exchange
