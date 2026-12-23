#pragma once
// What a drawing file holds that a sketch cannot take, by what it is, to say so after an import.

#include <map>
#include <string>

namespace bl::sketch {

class LeftOut {
public:
    void add(const std::string& kind) { ++m_kinds[kind]; }
    bool empty() const { return m_kinds.empty(); }
    int count() const {
        int n = 0;
        for (const auto& [kind, times] : m_kinds) {
            n += times;
        }
        return n;
    }
    // "2 hatch, 5 text"
    std::string text() const {
        std::string out;
        for (const auto& [kind, times] : m_kinds) {
            out += (out.empty() ? "" : ", ") + std::to_string(times) + " " + kind;
        }
        return out;
    }

private:
    std::map<std::string, int> m_kinds;
};

} // namespace bl::sketch
