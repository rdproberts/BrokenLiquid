#pragma once

// Pictures of documents for assistants (PLAN.md 6.13), drawn without a graphics card, so that they
// are the same with the window and without it.

#include "kernel/Thumbnail.h"
#include "mcp/Server.h"

#include <QByteArray>
#include <QString>
#include <QUuid>

#include <map>
#include <vector>

namespace bl::doc {
class DocumentBase;
}

namespace bl::mcp {

// A PNG of `document`: a part or assembly seen from the shot's view, a drawing as its sheet shown, a circuit board as its
// first page with something on it. An assembly is shown as
// it is shown in the window: in the exploded view shown, with its explode lines. Empty, with
// `error`, when there is nothing to see. `frame` and `keep` as for kernel::drawThumbnail: what the
// picture shows, and showing that again instead of fitting the model.
// `meshes`: those of the last picture, which serve this one too.
QByteArray pictureOf(const doc::DocumentBase& document, const Shot& shot, QString* error, kernel::ThumbnailFrame* frame = nullptr,
                     kernel::PictureMeshes* meshes = nullptr);

// The document an assistant means by a title, a file name or a path; empty: `active`. Null with `error`, which lists
// those there are.
const doc::DocumentBase* documentCalled(const std::vector<doc::DocumentBase*>& open, const doc::DocumentBase* active, const QString& name,
                                        QString* error);

// The pictures of one session.
class Pictures {
public:
    Reply take(const std::vector<doc::DocumentBase*>& open, const doc::DocumentBase* active, const Shot& shot);

private:
    std::map<QUuid, kernel::ThumbnailFrame> m_frames; // of the last picture of each document
    kernel::PictureMeshes m_meshes;
};

} // namespace bl::mcp
