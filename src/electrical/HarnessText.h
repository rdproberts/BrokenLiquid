#pragma once

#include "electrical/ConnectionTable.h"

namespace bl::electrical::exchange {

using Terminal = QPair<QString, QString>; // tag and pin number
struct Input {
    QString format;
    QMap<QString, Device> devices;
    QStringList splices, cables;
    QList<table::Row> rows;
    QMap<QString, QList<Terminal>> nets;
    QStringList notes;
    bool netlist() const { return format != "harness" && format != "yaml"; }
};
struct Choice {
    std::optional<QStringList> devices, nets; // missing means all
};
struct Changes {
    table::Preview table;
    QStringList items, notes;
    bool different() const { return table.different() || !items.empty(); }
};
Changes preview(const Project& before, const Input& input, const Choice& choice = {});
Input textInput(const QString& text);
QByteArray harnessText(const Project& p);
Input yamlInput(const QString& text);
QByteArray harnessYaml(const Project& p);

[[noreturn]] void reject(const QString& reason);
QStringList orderedTags(const Project& p);
QList<table::Cells> orderedRows(const Project& p);
} // namespace bl::electrical::exchange
