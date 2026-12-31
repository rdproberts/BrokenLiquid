#pragma once

// Following a signal from page to page: where a double click on a page mark or on the box of a block leads. Usable without a window.

#include "board/PageEdit.h"
#include "board/PageMarks.h"

#include <QCoreApplication>

namespace bl::ui {

class PageJumps {
    Q_DECLARE_TR_FUNCTIONS(PageJumps)
public:
    // The marks of the page as it is drawn now.
    void setMarks(std::vector<board::PageMark> marks) { m_marks = std::move(marks); }
    const std::vector<board::PageMark>& marks() const { return m_marks; }

    const board::PageMark* markAt(drawing::P2 at) const {
        for (const board::PageMark& mark : m_marks) {
            if (mark.text.box().grown(0.5).contains(at)) {
                return &mark;
            }
        }
        return nullptr;
    }

    struct Jump {
        QUuid from; // the name or the box
        std::optional<board::SignalPlace> to; // none: the mark says only how many more there are
    };
    // What a double click there does. None: nothing of the kind.
    std::optional<Jump> at(const board::Design& design, int page, drawing::P2 at) const {
        if (const board::PageMark* mark = markAt(at)) {
            if (const auto back = cameFrom(design, *mark)) {
                return Jump{mark->owner, back};
            }
            return Jump{mark->owner, mark->to};
        }
        for (const electrical::BlockUse& box : design.circuit.pages.at(page).uses) {
            drawing::Box2 area;
            area.add(mm(box.at));
            area.add(mm(box.at + box.size));
            if (!area.grown(1.0).contains(at)) {
                continue;
            }
            const board::SignalPlaces places(design);
            const electrical::BlockPin* nearest = nullptr; // whose name is meant
            double off = 2.0;
            for (const electrical::BlockPin& pin : box.pins) {
                if (const double now = sketch::length(at - mm(box.at + pin.at)); now < off) {
                    nearest = &pin, off = now;
                }
            }
            auto to = nearest ? places.inside(box, nearest->name) : std::nullopt;
            to = to ? to : places.inside(box);
            return to ? std::optional(Jump{box.id, to}) : std::nullopt;
        }
        return {};
    }

    // Everywhere a name of the page goes on, also one whose mark is at the bus it belongs to. Of a box: the page of its block.
    static QList<board::SignalPlace> all(const board::Design& design, int page, const QUuid& item) {
        const board::Page& on = design.circuit.pages.at(page);
        if (const auto label = std::ranges::find(on.labels, item, &electrical::Label::id); label != on.labels.end()) {
            return board::SignalPlaces(design).of(page, *label);
        }
        const auto box = std::ranges::find(on.uses, item, &electrical::BlockUse::id);
        const auto inside = box == on.uses.end() ? std::nullopt : board::SignalPlaces(design).inside(*box);
        return inside ? QList<board::SignalPlace>{*inside} : QList<board::SignalPlace>();
    }

    // The mark that leads back is right for the place one comes from, even if it names another one on that page.
    void went(const QUuid& page, const Jump& jump) { m_last = {page, jump.from, jump.to->item}; }

    static QString nameOf(const board::Design& design, const board::SignalPlace& place) { // "Page 3, Power, field B4"
        const QString name = design.circuit.pages.at(place.page).name, number = tr("Page %1").arg(place.page + 1);
        const QString page = name == number ? number : tr("%1, %2").arg(number, name);
        return place.field.isEmpty() ? page : tr("%1, field %2").arg(page, place.field);
    }

private:
    static drawing::P2 mm(planar::Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

    std::optional<board::SignalPlace> cameFrom(const board::Design& design, const board::PageMark& mark) const {
        const int page = board::pageAt(design.circuit, m_last.page);
        if (page < 0 || !mark.to || (m_last.to.isNull() ? !mark.to->box : m_last.to != mark.owner)) {
            return {};
        }
        const board::Page& on = design.circuit.pages.at(page);
        const auto label = std::ranges::find(on.labels, m_last.from, &electrical::Label::id);
        if (label != on.labels.end() && page == mark.to->page) {
            return board::SignalPlace{page, label->id, label->at};
        }
        const auto box = std::ranges::find(on.uses, m_last.from, &electrical::BlockUse::id);
        if (box != on.uses.end() && mark.to->box) {
            return board::SignalPlace{.page = page, .item = box->id, .at = box->at + planar::Point{box->size.x / 2, box->size.y / 2}, .box = true};
        }
        return {};
    }

    std::vector<board::PageMark> m_marks;
    struct {
        QUuid page, from, to;
    } m_last;
};

} // namespace bl::ui
