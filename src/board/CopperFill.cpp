#include "board/CopperFill.h"

#include "board/BoardDocument.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <thread>

namespace bl::board {

CopperFill::CopperFill(BoardDocument& document) : m_document(document) {}

CopperFill::~CopperFill() { stop(); }

// What is running works on a copy, so nothing has to be put back.
void CopperFill::stop() {
    if (m_job.valid()) {
        m_stop = true;
        m_job.wait();
        m_job = {};
    }
}

CopperFill::Result CopperFill::work(Filler& filler, const Design& design, quint64 revision, bool fills, const std::atomic_bool* stop,
                                    unsigned threads) {
    Result result{.revision = revision, .fills = fills};
    if (design.layout.areas.isEmpty()) {
        result.done = true;
        return result;
    }
    try {
        if (!filler.follow(design, stop)) {
            return result;
        }
        for (const CopperArea& area : design.layout.areas) {
            if (filler.isCurrent(area.id)) result.current.insert(area.id);
        }
        if (fills) {
            if (!filler.fill(result.fresh, stop, threads)) {
                return result;
            }
            for (const auto& [id, filling] : result.fresh.asKeyValueRange()) {
                if (!filling->from.isEmpty()) result.current.insert(id);
            }
        }
        result.done = true;
    } catch (const std::exception& e) {
        spdlog::error("the copper areas cannot be looked at: {}", e.what());
        result.failed = true;
    }
    return result;
}

void CopperFill::setMode(Mode mode) {
    if (mode != m_mode) {
        m_mode = mode;
        if (mode != Mode::WhenAsked && !(mode == Mode::Fill ? isReady() : isKnown())) {
            m_due = true;
            startSoon();
        }
    }
}

void CopperFill::fillSoon() {
    if (!isReady()) {
        m_asked = m_due = true;
        startSoon();
    }
}

void CopperFill::designChanged() {
    m_due = m_mode != Mode::WhenAsked || m_asked;
    if (m_job.valid()) {
        m_stop = true; // it starts again when that has ended
    } else if (m_due) {
        startSoon();
    }
}

// From the event loop, so that several edits in a row start one fill.
void CopperFill::startSoon() {
    QMetaObject::invokeMethod(this, [this] { start(); }, Qt::QueuedConnection);
}

void CopperFill::start() {
    // While something is dragged the copper stays as it was. The end of that is a change again.
    if (!m_due || m_job.valid() || m_document.previewing()) {
        return;
    }
    m_due = false;
    m_stop = false;
    const Design& design = m_document.design();
    const quint64 revision = m_document.revision();
    const bool fills = m_mode == Mode::Fill || m_asked;
    const int number = ++m_number;
    const unsigned threads = std::max(2u, std::thread::hardware_concurrency()) - 1; // one is for the window
    m_job = std::async(std::launch::async, [this, design, revision, fills, number, threads] {
        Result result = work(m_filler, design, revision, fills, &m_stop, threads);
        QMetaObject::invokeMethod(this, [this, number] { finish(number); }, Qt::QueuedConnection);
        return result;
    });
}

void CopperFill::finish(int number) {
    if (!m_job.valid() || number != m_number) {
        return; // somebody could not wait for it
    }
    Result result = m_job.get();
    m_job = {};
    if (result.failed) {
        m_asked = false;
    } else if (result.done && result.revision == m_document.revision()) {
        take(std::move(result));
    } else {
        m_due = m_due || m_mode != Mode::WhenAsked || m_asked;
    }
    start();
}

void CopperFill::take(Result result) {
    m_known = result.revision;
    m_current = std::move(result.current);
    m_asked = m_asked && !result.fills;
    const auto put = [&](Design& design) {
        for (const auto& [id, filling] : result.fresh.asKeyValueRange()) design.fillings.insert(id, filling);
        design.fillings.removeIf([&](const auto& filling) { return !design.layout.areas.contains(filling.key()); });
    };
    put(m_document.m_design);
    if (m_document.m_before) {
        put(*m_document.m_before);
    }
    emit changed();
}

void CopperFill::now(bool fills) {
    if (fills ? isReady() : isKnown()) {
        return;
    }
    stop();
    m_stop = false;
    m_due = false;
    Result result = work(m_filler, m_document.design(), m_document.revision(), fills, nullptr, 0);
    if (result.done) {
        take(std::move(result));
    }
    if (!fills && (m_mode == Mode::Fill || m_asked) && !isReady()) { // what was stopped goes on
        m_due = true;
        startSoon();
    }
}

void CopperFill::fill() { now(true); }
void CopperFill::look() { now(false); }

bool CopperFill::isKnown() const { return m_known == m_document.revision(); }

const Filling* CopperFill::fillingOf(const QUuid& area) const {
    const Design& design = m_document.design();
    const CopperArea* of = design.layout.areas.find(area);
    const auto filling = design.fillings.constFind(area);
    return of && filling != design.fillings.cend() && *filling && fits(**filling, *of) ? filling->get() : nullptr;
}

CopperFill::State CopperFill::stateOf(const QUuid& area) const {
    return !fillingOf(area) ? State::NotFilled : isKnown() && m_current.contains(area) ? State::Filled : State::OutOfDate;
}

bool CopperFill::isReady() const {
    const auto& areas = m_document.design().layout.areas;
    return areas.isEmpty() || (isKnown() && std::ranges::all_of(areas, [&](const CopperArea& a) { return m_current.contains(a.id); }));
}

Design CopperFill::forFile() {
    if (m_document.previewing()) {
        return forRecovery();
    }
    m_mode == Mode::Fill ? fill() : look();
    return forRecovery();
}

Design CopperFill::forRecovery() const {
    Design design = m_document.committed();
    const bool known = isKnown() && !m_document.previewing();
    design.fillings.removeIf([&](const auto& filling) { return !known || !m_current.contains(filling.key()); });
    return design;
}

QString CopperFill::whyNotReady() {
    m_mode == Mode::Fill ? fill() : look();
    if (isReady()) {
        return {};
    }
    qsizetype count = 0;
    for (const CopperArea& area : m_document.design().layout.areas) count += !m_current.contains(area.id);
    return count == 1 ? tr("A copper area is out of date. Fill it first.") : tr("%1 copper areas are out of date. Fill them first.").arg(count);
}

std::vector<OpenLine> CopperFill::provenOpen() {
    look();
    if (isReady()) {
        return m_document.continuity().open();
    }
    Continuity careful;
    careful.follow(m_document.design());
    for (const CopperArea& area : m_document.design().layout.areas) {
        if (stateOf(area.id) == State::Filled) careful.setCopper(area.id, fillingOf(area.id)->copper);
    }
    return careful.open();
}

template <class T> void CopperFill::feed(T& to, Fed& fed) const {
    const Layout& layout = m_document.design().layout;
    fed.removeIf([&](const auto& filling) { return !layout.areas.contains(filling.key()); });
    for (const CopperArea& area : layout.areas) {
        const Filling* filling = fillingOf(area.id);
        const auto now = filling ? m_document.design().fillings.value(area.id) : nullptr;
        if (auto& last = fed[area.id]; last != now) {
            to.setCopper(area.id, now ? now->copper : planar::Area());
            last = now;
        }
    }
}
void CopperFill::feed(Continuity& to) const { feed(to, m_fedToContinuity); }
void CopperFill::feed(Check& to) const { feed(to, m_fedToCheck); }

} // namespace bl::board
