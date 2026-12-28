#pragma once

// A long list as a step of the undo history keeps it: cut into blocks, of which each step holds only those that differ
// from the step next to it. A board has tens of thousands of tracks and an edit changes a few.

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <vector>

namespace bl {

template <class List>
class SharedBlocks {
public:
    using Item = typename List::value_type;
    using Block = std::vector<Item>;
    static constexpr std::size_t kBlock = 64; // the most items in one

    SharedBlocks() = default;
    // Takes from `like` every block at the start and at the end that `list` has too.
    explicit SharedBlocks(const List& list, const SharedBlocks* like = nullptr) {
        const auto begin = std::cbegin(list);
        std::size_t first = 0, last = static_cast<std::size_t>(std::size(list)); // what no block of `like` stands for
        std::vector<std::shared_ptr<const Block>> end;
        if (like) {
            const auto fits = [&](const Block& b, std::size_t at) { return std::equal(b.begin(), b.end(), begin + static_cast<std::ptrdiff_t>(at)); };
            std::size_t from = 0, to = like->m_blocks.size();
            while (from < to && like->m_blocks[from]->size() <= last - first && fits(*like->m_blocks[from], first)) {
                first += like->m_blocks[from]->size();
                m_blocks.push_back(like->m_blocks[from++]);
            }
            while (from < to && like->m_blocks[to - 1]->size() <= last - first && fits(*like->m_blocks[to - 1], last - like->m_blocks[to - 1]->size())) {
                last -= like->m_blocks[--to]->size();
                end.push_back(like->m_blocks[to]);
            }
        }
        // A short block beside the new items goes into theirs, or adding one item at a time would leave blocks of one.
        while (first < last && !m_blocks.empty() && m_blocks.back()->size() + (last - first) <= kBlock) {
            first -= m_blocks.back()->size();
            m_blocks.pop_back();
        }
        while (first < last && !end.empty() && end.back()->size() + (last - first) <= kBlock) {
            last += end.back()->size();
            end.pop_back();
        }
        while (first < last) {
            const std::size_t count = std::min(kBlock, last - first);
            const auto at = begin + static_cast<std::ptrdiff_t>(first);
            m_blocks.push_back(std::make_shared<const Block>(at, at + static_cast<std::ptrdiff_t>(count)));
            first += count;
        }
        m_blocks.insert(m_blocks.end(), end.rbegin(), end.rend());
    }

    List list() const {
        std::size_t count = 0;
        for (const auto& b : m_blocks) {
            count += b->size();
        }
        List all;
        all.reserve(static_cast<typename List::size_type>(count));
        for (const auto& b : m_blocks) {
            std::copy(b->begin(), b->end(), std::back_inserter(all));
        }
        return all;
    }
    const std::vector<std::shared_ptr<const Block>>& blocks() const { return m_blocks; }

private:
    std::vector<std::shared_ptr<const Block>> m_blocks;
};

} // namespace bl
