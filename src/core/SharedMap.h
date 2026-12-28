#pragma once

// Things with an id, whose copies share what is the same: a copy costs nothing, a change costs the small group the thing is
// in. For what is long and changes a little at a time, step after step of an undo history: the tracks of a board.

#include <QList>
#include <QUuid>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <vector>

namespace bl {

template <class T> // has a QUuid `id` and can be compared
class SharedMap {
public:
    static constexpr qsizetype kGroups = 512;

    class Iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = const T*;
        using reference = const T&;

        Iterator() = default;
        Iterator(const QList<QList<T>>* groups, qsizetype group) : m_groups(groups), m_group(group) { skip(); }
        reference operator*() const { return (*m_groups)[m_group][m_at]; }
        pointer operator->() const { return &**this; }
        Iterator& operator++() {
            ++m_at;
            skip();
            return *this;
        }
        Iterator operator++(int) {
            Iterator was = *this;
            ++*this;
            return was;
        }
        bool operator==(const Iterator&) const = default;

    private:
        void skip() {
            while (m_group < m_groups->size() && m_at == (*m_groups)[m_group].size()) {
                ++m_group;
                m_at = 0;
            }
        }
        const QList<QList<T>>* m_groups = nullptr;
        qsizetype m_group = 0, m_at = 0;
    };

    // In an order that means nothing, but is the same for the same things.
    Iterator begin() const { return {&m_groups, 0}; }
    Iterator end() const { return {&m_groups, m_groups.size()}; }
    qsizetype size() const { return m_size; }
    bool isEmpty() const { return m_size == 0; }

    const T* find(const QUuid& id) const {
        if (m_groups.isEmpty()) {
            return nullptr;
        }
        const QList<T>& group = m_groups[groupOf(id)];
        const auto it = std::ranges::lower_bound(group, id, {}, &T::id);
        return it != group.end() && it->id == id ? &*it : nullptr;
    }
    bool contains(const QUuid& id) const { return find(id) != nullptr; }

    // Adds it, or puts it in the place of the one with its id.
    void put(T item) {
        if (const T* same = find(item.id); same && *same == item) {
            return;
        }
        if (m_groups.isEmpty()) {
            m_groups.resize(kGroups);
        }
        QList<T>& group = m_groups[groupOf(item.id)];
        const auto it = std::ranges::lower_bound(group, item.id, {}, &T::id);
        if (it != group.end() && it->id == item.id) {
            *it = std::move(item);
        } else {
            group.insert(it, std::move(item));
            ++m_size;
        }
    }
    // Calls change(item) if it is there. The id stays.
    template <class F> bool edit(const QUuid& id, F&& change) {
        const T* now = find(id);
        if (!now) {
            return false;
        }
        T item = *now;
        change(item);
        item.id = id;
        put(std::move(item));
        return true;
    }
    // Calls change(item) for all that `which` picks.
    template <class P, class F> void editIf(P&& which, F&& change) {
        for (qsizetype g = 0; g < m_groups.size(); ++g) {
            for (qsizetype i = 0; i < m_groups.at(g).size(); ++i) {
                if (which(m_groups.at(g).at(i))) {
                    change(m_groups[g][i]);
                }
            }
        }
    }
    bool remove(const QUuid& id) {
        if (!contains(id)) {
            return false;
        }
        QList<T>& group = m_groups[groupOf(id)];
        group.erase(std::ranges::lower_bound(group, id, {}, &T::id));
        --m_size;
        return true;
    }
    template <class P> qsizetype removeIf(P&& which) {
        const qsizetype before = m_size;
        for (qsizetype g = 0; g < m_groups.size(); ++g) {
            if (std::ranges::any_of(m_groups.at(g), which)) { // or it is left shared
                m_size -= m_groups[g].removeIf(which);
            }
        }
        return before - m_size;
    }

    std::vector<const T*> sorted() const { // by id, for files
        std::vector<const T*> all;
        all.reserve(static_cast<std::size_t>(m_size));
        for (const T& item : *this) {
            all.push_back(&item);
        }
        std::ranges::sort(all, {}, [](const T* item) { return item->id; });
        return all;
    }

    bool operator==(const SharedMap& o) const {
        return m_size == o.m_size && (m_size == 0 || m_groups == o.m_groups); // Qt first looks whether they are the same memory
    }

    // Calls found(id) for everything that is only in one of them, or not the same in both. Takes next to no time when one was
    // made from the other.
    template <class F> static void differences(const SharedMap& a, const SharedMap& b, F&& found) {
        static const QList<T> none;
        if (a.m_groups.constData() == b.m_groups.constData()) {
            return;
        }
        for (qsizetype g = 0; g < kGroups; ++g) {
            const QList<T>& one = a.m_groups.isEmpty() ? none : a.m_groups[g];
            const QList<T>& other = b.m_groups.isEmpty() ? none : b.m_groups[g];
            if (one.constData() == other.constData() && one.size() == other.size()) {
                continue;
            }
            auto i = one.begin(), k = other.begin();
            while (i != one.end() || k != other.end()) {
                if (k == other.end() || (i != one.end() && i->id < k->id)) {
                    found((i++)->id);
                } else if (i == one.end() || k->id < i->id) {
                    found((k++)->id);
                } else {
                    if (!(*i == *k)) {
                        found(i->id);
                    }
                    ++i;
                    ++k;
                }
            }
        }
    }

private:
    static qsizetype groupOf(const QUuid& id) { // the same in every run, or files and results would not be
        quint64 parts[2];
        static_assert(sizeof(parts) == sizeof(id));
        std::memcpy(parts, &id, sizeof(id));
        return static_cast<qsizetype>(((parts[0] ^ (parts[1] * 0x9E3779B97F4A7C15ull)) * 0xD6E8FEB86659FD93ull) >> 55);
    }

    QList<QList<T>> m_groups; // none, or kGroups of them, each in the order of ids
    qsizetype m_size = 0;
};

} // namespace bl
