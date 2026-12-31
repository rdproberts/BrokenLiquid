#include "board/PageMarks.h"

#include "board/Design.h"
#include "board/PageLook.h"

#include <algorithm>
#include <numbers>

namespace bl::board {

using drawing::P2;
using electrical::BlockUse;
using electrical::Label;

namespace {

constexpr double kText = 1.5;             // mm: smaller than the names, which are 1.8
constexpr double kBefore = 0.6, kGap = 1.0; // between a flag and its marks, and between two of them

P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

bool reaches(const Label& label) { return !label.onPage || label.port; } // further than its page

bool readBefore(Point a, Point b) { return a.y != b.y ? a.y > b.y : a.x < b.x; }

} // namespace

QString SignalPlace::mark() const {
    return QLatin1Char('/') + QString::number(page + 1) + (field.isEmpty() ? QString() : QLatin1Char('.') + field);
}

SignalPlaces::SignalPlaces(const Design& design) : m_design(design), m_scopes(design.circuit) {
    const QList<Page>& pages = design.circuit.pages;
    for (int i = 0; i < pages.size(); ++i) {
        const Page& page = pages.at(i);
        if (!page.block.isNull()) {
            auto& [first, count] = m_blocks[page.block];
            first = count++ ? first : i;
        }
        QSet<Key> onBus;
        std::vector<std::pair<bool, std::vector<Key>>> own; // of each label: whether it names a bus, and its signals
        for (const Label& label : page.labels) {
            const auto& [bus, keys] = own.emplace_back(electrical::isBus(label.text), keysOf(i, label));
            if (bus) {
                onBus.unite({keys.begin(), keys.end()});
            }
        }
        for (std::size_t k = 0; k < own.size(); ++k) {
            const auto& [bus, keys] = own[k];
            for (const Key& key : keys) {
                m_names[key].push_back({i, static_cast<int>(k), page.labels.at(static_cast<qsizetype>(k)).at, bus || onBus.isEmpty() || !onBus.contains(key)});
            }
        }
        for (int k = 0; k < page.uses.size(); ++k) {
            const BlockUse& box = page.uses.at(k);
            for (const electrical::BlockPin& pin : box.pins) {
                for (const QString& signal : electrical::signalsOf(pin.name)) {
                    m_boxes[{box.block, signal}].push_back({i, k, box.at + pin.at});
                }
            }
        }
    }
}

std::vector<SignalPlaces::Key> SignalPlaces::keysOf(int page, const Label& label) const {
    std::vector<Key> keys;
    if (reaches(label)) {
        for (const QString& signal : electrical::signalsOf(label.text)) {
            if (const NameScope scope = m_scopes.of(page, label, signal); !scope.supply && scope.page < 0) {
                keys.emplace_back(scope.block, signal);
            }
        }
    }
    return keys;
}

QString SignalPlaces::fieldAt(int page, Point at) const {
    const Page& on = m_design.circuit.pages.at(page);
    const std::tuple<const void*, drawing::Paper, bool> key{on.format.it.get(), on.paper, on.portrait};
    auto it = m_zones.find(key);
    if (it == m_zones.end()) {
        it = m_zones.emplace(key, drawing::Zones(electrical::formatOf(on, m_design.drafting.standard))).first;
    }
    return it->second.at(mm(at));
}

QList<SignalPlace> SignalPlaces::of(int page, const Label& label) const {
    const QList<Page>& pages = m_design.circuit.pages;
    std::map<std::pair<int, int>, Named> boxes; // by page and place on it, each once however many signals a bus has
    std::map<int, Named> names;
    const auto closer = [&](const Named& a, const Named& b) { // whether it is the better place on that page
        if (a.marked != b.marked) {
            return a.marked;
        }
        const bool sameA = pages.at(a.page).labels.at(a.index).text == label.text, sameB = pages.at(b.page).labels.at(b.index).text == label.text;
        return sameA != sameB ? sameA : readBefore(a.at, b.at);
    };
    const bool port = label.port && !pages.at(page).block.isNull();
    for (const Key& key : keysOf(page, label)) {
        if (const auto there = m_names.constFind(key); there != m_names.cend()) {
            for (const Named& name : *there) {
                if (name.page != page) {
                    if (const auto [it, isNew] = names.try_emplace(name.page, name); !isNew && closer(name, it->second)) {
                        it->second = name;
                    }
                }
            }
        }
        if (const auto there = m_boxes.constFind(key); port && there != m_boxes.cend()) {
            for (const Named& box : *there) {
                boxes.try_emplace({box.page, box.index}, box);
            }
        }
    }
    QList<SignalPlace> out;
    for (const auto& [where, box] : boxes) {
        out.append({box.page, pages.at(box.page).uses.at(box.index).id, box.at, fieldAt(box.page, box.at), true});
    }
    for (const auto& [where, name] : names) {
        out.append({where, pages.at(where).labels.at(name.index).id, name.at, fieldAt(where, name.at)});
    }
    return out;
}

std::optional<SignalPlace> SignalPlaces::inside(const BlockUse& box) const {
    const auto it = m_blocks.constFind(box.block);
    return it == m_blocks.cend() ? std::nullopt : std::optional(SignalPlace{.page = it->first});
}

std::optional<SignalPlace> SignalPlaces::inside(const BlockUse& box, const QString& pin) const {
    const QStringList signalNames = electrical::signalsOf(pin);
    const auto it = signalNames.isEmpty() ? m_names.cend() : m_names.constFind({box.block, signalNames.front()});
    if (it == m_names.cend()) {
        return {};
    }
    std::optional<SignalPlace> first;
    for (const Named& name : *it) {
        const Label& label = m_design.circuit.pages.at(name.page).labels.at(name.index);
        if (label.port && (!first || (first->page == name.page && readBefore(name.at, first->at)))) {
            first = SignalPlace{name.page, label.id, name.at, fieldAt(name.page, name.at)};
        }
    }
    return first;
}

std::vector<PageMark> SignalPlaces::marksOn(int page) const {
    std::vector<PageMark> out;
    const Page& on = m_design.circuit.pages.at(page);
    const auto put = [&](const QUuid& owner, const std::optional<SignalPlace>& to, const QString& text, P2 at, double angle) {
        drawing::Label label;
        label.at = at;
        label.text = text;
        label.height = kText;
        label.angle = angle;
        out.push_back({owner, to, std::move(label)});
        return drawing::textWidth(text, kText);
    };
    const auto more = [](qsizetype count) { return QLatin1Char('+') + QString::number(count); };
    if (m_design.circuit.pages.size() > 1 && std::ranges::any_of(on.labels, reaches)) {
        QSet<Key> onBus;
        for (const Label& label : on.labels) {
            if (reaches(label) && electrical::isBus(label.text)) {
                const std::vector<Key> keys = keysOf(page, label);
                onBus.unite({keys.begin(), keys.end()});
            }
        }
        std::vector<bool> goOn; // asked for where there is a mark
        for (int i = 0; i < on.labels.size(); ++i) {
            const Label& label = on.labels.at(i);
            if (!reaches(label)) {
                continue;
            }
            if (!onBus.isEmpty() && !electrical::isBus(label.text)) {
                if (const std::vector<Key> keys = keysOf(page, label); !keys.empty() && onBus.contains(keys.front())) {
                    continue;
                }
            }
            const QList<SignalPlace> all = of(page, label);
            QList<SignalPlace> shown;
            const auto names = std::ranges::find(all, false, &SignalPlace::box);
            if (names != all.begin()) {
                shown << all.front();
            }
            const auto after = std::find_if(names, all.end(), [&](const SignalPlace& p) { return p.page > page; });
            if (after != names) {
                shown << *std::prev(after);
            }
            if (after != all.end()) {
                shown << *after;
            }
            if (shown.isEmpty()) {
                continue;
            }
            QStringList texts;
            for (const SignalPlace& place : std::as_const(shown)) {
                texts << place.mark();
            }
            if (all.size() > shown.size()) {
                texts << more(all.size() - shown.size());
            }
            double width = kGap * static_cast<double>(texts.size() - 1);
            for (const QString& text : std::as_const(texts)) {
                width += drawing::textWidth(text, kText);
            }
            if (goOn.empty()) {
                goOn = goingOn(on);
            }
            const FlagEnd end = flagEnd(label, goOn[static_cast<std::size_t>(i)]);
            const bool upright = end.turns & 1, back = end.turns >= 2;
            const P2 along = upright ? P2{0, 1} : P2{1, 0}, above = upright ? P2{-1, 0} : P2{0, 1}; // as it is read
            P2 at = end.at + along * (back ? -kBefore - width : kBefore) - above * (0.5 * kText);
            for (qsizetype k = 0; k < texts.size(); ++k) {
                at = at + along * (kGap + put(label.id, k < shown.size() ? std::optional(shown.at(k)) : std::nullopt, texts.at(k), at,
                                              upright ? std::numbers::pi / 2 : 0.0));
            }
        }
    }
    for (const BlockUse& box : on.uses) { // in its upper right corner, or under its name where that is long
        const auto to = inside(box);
        if (!to) {
            continue;
        }
        const int others = m_blocks.value(box.block).second - 1;
        const QString rest = others > 0 ? more(others) : QString();
        const double width = drawing::textWidth(to->mark(), kText) + (others > 0 ? kGap + drawing::textWidth(rest, kText) : 0.0);
        const P2 corner = mm(box.at + box.size);
        const bool beside = drawing::textWidth(box.name, 1.8) + width + 2.4 <= planar::toMm(box.size.x);
        P2 at = corner + P2{-0.8 - width, beside ? -2.6 : -5.0};
        at.x += kGap + put(box.id, to, to->mark(), at, 0.0);
        if (others > 0) {
            put(box.id, {}, rest, at, 0.0);
        }
    }
    return out;
}

std::vector<drawing::Item> itemsOf(const std::vector<PageMark>& marks) {
    std::vector<drawing::Item> out;
    for (const PageMark& mark : marks) {
        out.push_back({drawing::Layer::Symbol, mark.owner, -1, mark.text});
    }
    return out;
}

} // namespace bl::board
