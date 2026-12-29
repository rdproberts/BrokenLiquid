#pragma once

// Native drawing files (.bldraw, PLAN.md 9.1) and drawing templates (.bldraw-t): the same ZIP container
// as parts (ADR 0008) with
//   manifest.json   format, document type "drawing", schema version, app version
//   model.json      sheets, views, annotations, units, properties
//   views.json      the views' lines as last drawn, so the drawing shows when a model is not there
// Views refer to part and assembly files as assemblies do: by relative path, absolute path and file
// id. A template is a drawing without views.

#include "drawing/DrawingModel.h"

#include <QByteArray>
#include <QString>
#include <nlohmann/json_fwd.hpp>

namespace bl::drawing {

inline constexpr int kDrawingSchema = 1; // bump with a migration in DrawingFile.cpp when model.json changes
inline constexpr const char* kDrawingExtension = "bldraw";
inline constexpr const char* kDrawingTemplateExtension = "bldraw-t";

bool isDrawingFile(const QString& path);

// Writes safely (see doc::writeArchive).
// `thumbnail`: a small picture for file lists (PNG), if there is one.
bool saveDrawing(const DrawingModel& model, const QString& path, QString* error = nullptr, const QByteArray& thumbnail = {});

struct LoadedDrawing {
    bool ok = false;
    QString error;
    DrawingModel model; // not yet rebuilt: views have their cached lines, not their models
};
LoadedDrawing loadDrawing(const QString& path);

// The drawing as a template: its sheets' sizes and formats, standard, units and properties (but not
// those that are about one drawing), without views.
DrawingModel templateOf(const DrawingModel& model);
// A new drawing made from a template.
DrawingModel fromTemplate(const DrawingModel& model);

// A border and title block, as the files have them. What cannot be read throws a json exception.
nlohmann::json toJson(const SheetFormat& format);
SheetFormat formatFrom(const nlohmann::json& j);

} // namespace bl::drawing
