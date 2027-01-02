#include "board/BoardDocument.h"

#include "board/Chosen.h"
#include "board/CopperFill.h"
#include "board/LayoutUpdate.h"
#include "board/Marks.h"
#include "board/SolidDocument.h"
#include "board/Taken.h"

#include <spdlog/spdlog.h>

namespace bl::board {

BoardDocument::BoardDocument(QString title, Design initial, QObject* parent)
    : DocumentBase(kBoardType, std::move(title), parent), m_design(std::move(initial)), m_choice(new Choice(this)), m_copper(std::make_unique<CopperFill>(*this)) {
    m_drawn = settle(m_design);
}
BoardDocument::~BoardDocument() = default;

const LayoutComparison& BoardDocument::comparison() const {
    if (!m_comparison) {
        const bool looks = !m_design.layout.nets.isEmpty() || !m_design.layout.unclear.isEmpty(); // at copper
        m_comparison = std::make_shared<const LayoutComparison>(compareWithCircuit(m_design, looks ? &check() : nullptr));
    }
    return *m_comparison;
}

void BoardDocument::show(Design design) {
    const LayoutChange change = changesBetween(m_design, design);
    m_design = std::move(design);
    m_fit.clear();
    m_comparison.reset();
    m_choice->follow(m_design, m_drawn.replaced);
    if (m_form) {
        m_form->follow(true);
    }
    modelReplaced();
    if (!change.isEmpty()) {
        emit layoutChanged(change);
    }
    m_copper->designChanged();
}

FormDocument& BoardDocument::form() {
    if (!m_form) {
        m_form = new FormDocument(*this);
    }
    return *m_form;
}

SolidDocument& BoardDocument::solid() {
    if (!m_solid) {
        m_solid = new SolidDocument(*this);
    }
    return *m_solid;
}

const QSet<QUuid>& BoardDocument::outside() const { return m_outside.follow(m_design); }

QList<Finding> BoardDocument::problems() const {
    return m_drawn.findings + formFindings(m_design) + outsideFindings(m_design, outside()) + m_fit;
}

void BoardDocument::setFitFindings(QList<Finding> findings) {
    m_fit = std::move(findings);
    emit modelChanged();
}

const QList<CircuitFinding>& BoardDocument::circuitFindings() const { return m_circuitCheck.follow(committed(), m_drawn); }

const Continuity& BoardDocument::continuity() const { return continuity(m_design); }
const Check& BoardDocument::check() const { return check(m_design); }

const Continuity& BoardDocument::continuity(const Design& tried) const {
    m_continuity.follow(tried);
    m_copper->feed(m_continuity);
    return m_continuity;
}

const Check& BoardDocument::check(const Design& tried) const {
    m_check.follow(tried);
    m_copper->feed(m_check);
    return m_check;
}

// The nets of a large circuit take a while: with only the layout changed they are what they were.
Drawn BoardDocument::settled(Design& next) const {
    followForm(next, &m_design);
    if (!sameCircuit(next, m_design)) {
        return settle(next);
    }
    takeNew(next);
    tidyNets(next);
    resolveMarks(next);
    Drawn drawn = m_drawn;
    drawn.replaced.clear();
    return drawn;
}

bool BoardDocument::transact(const QString& label, const std::function<bool(Design&)>& change,
                             const std::function<bool(const Design&, const Drawn&)>& accept) {
    cancelPreview();
    Design next = m_design;
    if (!change(next) || sameInput(next, m_design)) {
        return false;
    }
    Drawn drawn = settled(next);
    if (accept && !accept(next, drawn)) {
        return false;
    }
    spdlog::debug("transaction '{}' on {}", label.toStdString(), title().toStdString());
    m_history.push(label.toStdString(), m_design, next);
    m_drawn = std::move(drawn);
    show(std::move(next));
    emit historyChanged();
    return true;
}

void BoardDocument::preview(const std::function<void(Design&)>& change) {
    if (!m_before) {
        m_before = m_design;
    }
    Design next = *m_before;
    change(next);
    show(std::move(next));
}

void BoardDocument::endPreview(const QString& label) {
    if (!m_before) {
        return;
    }
    const Design last = m_design;
    cancelPreview();
    transact(label, [&](Design& design) {
        design = last;
        return true;
    });
}

void BoardDocument::cancelPreview() {
    if (m_before) {
        Design before = std::move(*m_before);
        m_before.reset();
        show(std::move(before));
    }
}

void BoardDocument::setFileId(const QUuid& id) {
    m_design.fileId = id;
    if (m_before) {
        m_before->fileId = id;
    }
}

void BoardDocument::undo() {
    cancelPreview();
    if (canUndo()) {
        Design step = m_history.undo();
        step.fileId = m_design.fileId; // of the file it is saved to now
        step.fillings = m_design.fillings;
        m_drawn = settled(step);
        show(std::move(step));
        emit historyChanged();
    }
}

void BoardDocument::redo() {
    cancelPreview();
    if (canRedo()) {
        Design step = m_history.redo();
        step.fileId = m_design.fileId;
        step.fillings = m_design.fillings;
        m_drawn = settled(step);
        show(std::move(step));
        emit historyChanged();
    }
}

void BoardDocument::joinUndo(size_t mark, const QString& label) {
    m_history.join(mark, label.toStdString());
    emit historyChanged();
}

void BoardDocument::regenerate() {
    cancelPreview();
    Design again = m_design;
    again.form.shape.reset();
    again.form.worked.reset();
    m_drawn = settle(again);
    show(std::move(again));
}

void BoardDocument::markSaved() {
    m_history.setClean();
    emit historyChanged();
}

void BoardDocument::markRecovered() {
    m_history.setDirty();
    emit historyChanged();
}

bool BoardDocument::isPristine() const {
    return !canUndo() && !canRedo() && filePath().isEmpty() && circuit().components.isEmpty() && circuit().pages.size() <= 1;
}

} // namespace bl::board
