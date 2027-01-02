#pragma once

// The words for the rules of a check, as scripts give them: for circuits and for wiring.

#include "python/Api.h"

#include "electrical/PinRules.h"

namespace bl::python {

inline electrical::FindingWeight weightNamed(const std::string& key) {
    if (const auto weight = electrical::findingWeight(key)) {
        return *weight;
    }
    throw Error("The weight is \"off\", \"warning\" or \"error\".");
}

inline electrical::PinKind pinKindNamed(const std::string& key) {
    if (const auto kind = electrical::pinKind(key)) {
        return *kind;
    }
    QStringList all;
    for (int i = 0; i < electrical::kPinKinds; ++i) {
        all << QString::fromLatin1(electrical::keyOf(electrical::PinKind(i)));
    }
    fail(QStringLiteral("There is no kind of pin called %1. There are: %2.").arg(q(key), all.join(QStringLiteral(", "))));
}

inline QString reasonFor(const std::string& reason) { // to ignore something
    if (q(reason).trimmed().isEmpty()) {
        throw Error("Give the reason, for whoever reads it next.");
    }
    return q(reason);
}

} // namespace bl::python
