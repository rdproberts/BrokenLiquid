#include "board/FormDocument.h"

#include "board/AssemblyForm.h"
#include "board/BoardDocument.h"
#include "doc/Rebuild.h"

namespace bl::board {

namespace {

doc::PartModel sketchesOf(const Design& design) {
    doc::PartModel model = design.form.sketches ? *design.form.sketches : doc::PartModel();
    model.units = design.units;
    model.fileId = design.fileId; // parts are linked to the board by it
    return model;
}

QString refusal(const doc::PartModel& next) {
    for (const doc::Feature& f : next.features) {
        if (f.type != doc::FeatureType::Sketch) {
            return QObject::tr("A board has only sketches for its outline and keep-outs. Build solids in a part, and bring them together with the board in an assembly.");
        }
    }
    const gp_Ax3 flat = doc::standardPlane(0);
    for (const doc::SketchFeature& s : next.sketches) {
        if (!s.plane.Direction().IsEqual(flat.Direction(), 1e-9) || !s.plane.XDirection().IsEqual(flat.XDirection(), 1e-9) ||
            s.plane.Location().Distance(flat.Location()) > 1e-9) {
            return QObject::tr("The sketches of a board lie flat on it: use the Front plane.");
        }
    }
    return {};
}

} // namespace

FormDocument::FormDocument(BoardDocument& board)
    : Document(doc::DocumentType::Part, board.title(), sketchesOf(board.design()), &board), m_board(board),
      m_use(std::make_shared<BoardInUse>()), m_shown(board.design().form.sketches) {
    connect(this, &DocumentBase::modelChanged, this, &FormDocument::handOver);
    connect(this, &Document::checkingEdit, this, [](const doc::PartModel& next, QString& reason) {
        if (reason.isEmpty()) {
            reason = refusal(next);
        }
    });
    connect(&board, &DocumentBase::titleChanged, this, &DocumentBase::setTitle);
    connect(&board, &DocumentBase::historyChanged, this, [this] { // it was saved, perhaps under another name
        if (!filePath().isEmpty() && filePath() != m_board.filePath()) {
            setFilePath(m_board.filePath());
        }
        emit historyChanged();
    });
}

void FormDocument::handOver() {
    if (m_quiet) {
        return;
    }
    const QString label = Document::undoLabel(); // of the step that was just made
    const auto sketches = std::make_shared<const doc::PartModel>(model());
    m_quiet = true;
    const bool done = m_board.transact(label, [&](Design& design) {
        if (m_also) {
            design = *m_also;
        }
        if (design.form.sketches) { // a keep-out goes with its sketch
            for (const doc::SketchFeature& s : design.form.sketches->sketches) {
                if (!sketches->sketch(s.id)) {
                    design.layout.keepOuts.remove(s.id);
                }
            }
        }
        design.form.sketches = sketches;
        if (m_next) {
            m_next(design);
        }
        return true;
    });
    m_quiet = false;
    forgetSteps();
    m_shown = done ? sketches : nullptr;
    follow(); // the board may have put something else in order with it
}

bool FormDocument::edit(const QString& label, const std::function<bool(doc::PartModel&, Design&)>& change, QString* why) {
    m_board.cancelPreview();
    follow();
    Design also = m_board.design();
    bool wanted = false;
    m_also = &also;
    const bool drawn = transact(label, [&](doc::PartModel& sketches) { return wanted = change(sketches, also); });
    m_also = nullptr;
    if (drawn) {
        return true;
    }
    if (why) {
        *why = editError();
    }
    return wanted && editError().isEmpty() && m_board.transact(label, [&](Design& design) { // the lines stay as they are
        design = also;
        return true;
    });
}

void FormDocument::follow(bool boardChanged) {
    const Design& design = m_board.design();
    if (m_quiet) {
        return;
    }
    if (m_shown == design.form.sketches && units() == design.units && fileId() == design.fileId) {
        // A connector can move without a change of outline. An assembly watching this document needs both.
        if (boardChanged && !filePath().isEmpty() && !m_board.previewing()) {
            const auto before = m_seen;
            m_seen = forAssembly();
            if (m_seen != before) {
                m_quiet = true;
                modelReplaced();
                m_quiet = false;
            }
        }
        return;
    }
    m_shown = design.form.sketches;
    m_quiet = true;
    Document::setFileId(design.fileId);
    restore(sketchesOf(design));
    m_quiet = false;
    emit historyChanged();
}

void FormDocument::setFileId(const QUuid& id) { m_board.setFileId(id); }
bool FormDocument::canUndo() const { return m_board.canUndo(); }
bool FormDocument::canRedo() const { return m_board.canRedo(); }
QString FormDocument::undoLabel() const { return m_board.undoLabel(); }
QString FormDocument::redoLabel() const { return m_board.redoLabel(); }
void FormDocument::undo() { m_board.undo(); }
void FormDocument::redo() { m_board.redo(); }
size_t FormDocument::undoMark() { return m_board.undoMark(); }
void FormDocument::joinUndo(size_t mark, const QString& label) { m_board.joinUndo(mark, label); }
bool FormDocument::isModified() const { return m_board.isModified(); }

} // namespace bl::board
