#pragma once

#include "core/UndoHistory.h"
#include "doc/PartModel.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace bl {

// A step of a part's undo history. Features are large and most steps change one of them: each step
// holding all of its own made the history of a part with hundreds of features take hundreds of
// megabytes. Steps next to each other share the features and sketches they have in common.
template <>
class Snapshot<doc::PartModel> {
public:
    Snapshot(doc::PartModel model, const Snapshot* like) {
        share(model.features, m_features, like ? &like->m_features : nullptr, [](const doc::Feature& a, const doc::Feature& b) {
            return a.after == b.after && a.state == b.state && a.message == b.message && a.sameInput(b);
        });
        share(model.sketches, m_sketches, like ? &like->m_sketches : nullptr,
              [](const doc::SketchFeature& a, const doc::SketchFeature& b) { return a.same(b); });
        m_rest = std::move(model);
    }
    doc::PartModel model() const {
        doc::PartModel model = m_rest;
        restore(m_features, model.features);
        restore(m_sketches, model.sketches);
        return model;
    }

private:
    template <class T>
    using Shared = std::vector<std::shared_ptr<const T>>;

    template <class T, class Same>
    static void share(std::vector<T>& from, Shared<T>& to, const Shared<T>* like, Same same) {
        to.reserve(from.size());
        size_t at = 0; // in `like`, which has the same ones in the same order but for a few
        for (T& item : from) {
            std::shared_ptr<const T> known;
            for (size_t i = 0; like && i < like->size(); ++i) {
                const size_t k = (at + i) % like->size();
                if ((*like)[k]->id == item.id) {
                    if (same(*(*like)[k], item)) {
                        known = (*like)[k];
                    }
                    at = k + 1;
                    break;
                }
            }
            to.push_back(known ? std::move(known) : std::make_shared<const T>(std::move(item)));
        }
        from.clear();
        from.shrink_to_fit();
    }
    template <class T>
    static void restore(const Shared<T>& from, std::vector<T>& to) {
        to.reserve(from.size());
        for (const std::shared_ptr<const T>& item : from) {
            to.push_back(*item);
        }
    }

    doc::PartModel m_rest; // all but these
    Shared<doc::Feature> m_features;
    Shared<doc::SketchFeature> m_sketches;
};

} // namespace bl
