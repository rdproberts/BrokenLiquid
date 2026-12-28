#pragma once

// The order people expect of names with numbers in them: R2 before R10, small and capital letters alike. The same on every
// computer, whatever its language.

#include <QStringView>

namespace bl {

inline int compareNames(QStringView a, QStringView b) {
    const auto digit = [](QChar c) { return c >= u'0' && c <= u'9'; };
    // From `at` on: the digits there without zeros in front; `at` is behind them then.
    const auto number = [&](QStringView text, qsizetype& at) {
        while (at < text.size() && text[at] == u'0') {
            ++at;
        }
        const qsizetype from = at;
        while (at < text.size() && digit(text[at])) {
            ++at;
        }
        return text.sliced(from, at - from);
    };
    qsizetype i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            const QStringView one = number(a, i), other = number(b, j);
            if (one.size() != other.size()) {
                return one.size() < other.size() ? -1 : 1;
            }
            if (const int order = one.compare(other); order != 0) {
                return order;
            }
        } else {
            const QChar one = a[i++].toCaseFolded(), other = b[j++].toCaseFolded();
            if (one != other) {
                return one < other ? -1 : 1;
            }
        }
    }
    if (i < a.size() || j < b.size()) {
        return i < a.size() ? 1 : -1;
    }
    return a.compare(b); // R1 and r01 are not the same name
}

} // namespace bl
