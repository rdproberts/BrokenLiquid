#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <functional>
#include <string>
#include <utility>

namespace bl {

// How the history keeps a model: whole. A model with parts that are large and seldom change can have a
// Snapshot of its own that shares them with `like`, the step next to it (doc/PartSnapshot.h).
template <class Model>
class Snapshot {
public:
    Snapshot(Model model, const Snapshot* like) : m_model(std::move(model)) { (void)like; }
    Model model() const { return m_model; }

private:
    Model m_model;
};

// Snapshot-based undo history (PLAN.md 6.3: "undo restores the document model, then regenerates").
// Each entry stores the model before and after one named transaction. Models are value types whose
// heavy parts (OCCT shapes) are reference counted, so snapshots are cheap.
template <class Model>
class UndoHistory {
public:
    explicit UndoHistory(size_t limit = 500) : m_limit(limit) {}

    // Entries more than `keep` steps back have `compact` run on their models, once: what can be
    // made again is dropped, so a long history does not hold on to all of it.
    void setCompaction(size_t keep, std::function<void(Model&)> compact) {
        m_keep = keep;
        m_compact = std::move(compact);
    }

    void push(std::string label, Model before, Model after) {
        Snapshot<Model> first(std::move(before), m_undo.empty() ? nullptr : &m_undo.back().after);
        Snapshot<Model> second(std::move(after), &first);
        m_undo.push_back({std::move(label), std::move(first), std::move(second)});
        trim();
        if (m_compact && m_undo.size() > m_keep) {
            // Entries keep their places (pushes add at the back, the limit drops the front), so
            // compacting the one that has just become old leaves every older one compacted.
            const size_t index = m_undo.size() - 1 - m_keep;
            Entry& old = m_undo[index];
            old.before = compacted(old.before, index > 0 ? &m_undo[index - 1].after : nullptr);
            old.after = compacted(old.after, &old.before);
        }
        m_redo.clear();
        if (m_clean > static_cast<long>(m_undo.size()) - 1) {
            m_clean = kUnreachable; // clean state was on the discarded redo branch
        }
    }

    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }
    std::string undoLabel() const { return m_undo.empty() ? std::string() : m_undo.back().label; }
    std::string redoLabel() const { return m_redo.empty() ? std::string() : m_redo.back().label; }

    // Returns the model to restore.
    Model undo() {
        m_redo.push_back(std::move(m_undo.back()));
        m_undo.pop_back();
        return m_redo.back().before.model();
    }
    Model redo() {
        m_undo.push_back(std::move(m_redo.back()));
        m_redo.pop_back();
        return m_undo.back().after.model();
    }

    // Saved-state tracking: the document is unmodified when the undo depth equals the clean index.
    void setClean() { m_clean = static_cast<long>(m_undo.size()); }
    bool isClean() const { return m_clean == static_cast<long>(m_undo.size()); }
    // No reachable state matches the saved file (e.g. a document recovered from an autosave).
    void setDirty() { m_clean = kUnreachable; }

    // One step out of many (a script's changes): mark() before, join() after, always both. In between
    // the history may grow over its limit: the state before the script is not lost.
    size_t mark() {
        ++m_marks;
        return m_undo.size();
    }
    void join(size_t first, std::string label) {
        if (m_marks > 0) {
            --m_marks;
        }
        if (first >= m_undo.size()) {
            trim();
            return; // nothing new (or more undone than done)
        }
        const long end = static_cast<long>(m_undo.size());
        m_undo[first].label = std::move(label);
        if (first + 1 < m_undo.size()) {
            m_undo[first].after = std::move(m_undo.back().after);
        }
        m_undo.erase(m_undo.begin() + static_cast<std::ptrdiff_t>(first) + 1, m_undo.end());
        if (m_clean == end) {
            m_clean = static_cast<long>(m_undo.size());
        } else if (m_clean > static_cast<long>(first)) {
            m_clean = kUnreachable; // saved half-way through
        }
        trim();
    }

    void clear() {
        m_undo.clear();
        m_redo.clear();
        m_clean = 0;
    }
    size_t undoCount() const { return m_undo.size(); }
    size_t redoCount() const { return m_redo.size(); }

private:
    static constexpr long kUnreachable = -1000000;

    Snapshot<Model> compacted(const Snapshot<Model>& step, const Snapshot<Model>* like) const {
        Model model = step.model();
        m_compact(model);
        return Snapshot<Model>(std::move(model), like);
    }

    void trim() {
        while (m_undo.size() > m_limit && m_marks == 0) {
            m_undo.pop_front();
            if (m_clean >= 0) {
                --m_clean; // the clean state may have fallen off the front (becomes -1 = unreachable)
            }
        }
    }

    struct Entry {
        std::string label;
        Snapshot<Model> before;
        Snapshot<Model> after;
    };
    std::deque<Entry> m_undo;
    std::deque<Entry> m_redo;
    size_t m_limit;
    size_t m_marks = 0; // waiting for their join()
    size_t m_keep = 0;
    std::function<void(Model&)> m_compact;
    long m_clean = 0;
};

} // namespace bl
