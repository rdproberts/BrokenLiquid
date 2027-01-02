#include "board/FootprintEdit.h"

#include "board/PackageForm.h"
#include "board/ModelFootprint.h"
#include "electrical/Json.h"
#include "electrical/Symbol.h"
#include "sketch/Operations.h"

#include <QFile>
#include <QObject>
#include <QSaveFile>
#include <QSet>
#include <cmath>

namespace bl::board {
namespace {

using namespace electrical::files;
constexpr int kMost = 5000;

QString label(const QString& prefix, int start, int step, int index) {
    const auto n = start + qint64(step) * index;
    if (n < 0 || n > 999999999 || step == 0)
        refuse("Use different pad numbers between 0 and 999999999.");
    return prefix + QString::number(n);
}

bool restore(QList<FootprintWork>& from, FootprintWork& now, QList<FootprintWork>& to) {
    if (from.empty())
        return false;
    to.append(now);
    now = from.takeLast();
    return true;
}

bool marksPinOne(const Footprint& f, const Print& print) {
    const auto* dot = std::get_if<PrintLine>(&print.shape);
    return dot && f.pinOne && dot->from == dot->to && dot->from == *f.pinOne;
}

void shift(Print& print, Point by) {
    std::visit(
        [by](auto& s) {
            using Shape = std::remove_cvref_t<decltype(s)>;
            if constexpr (std::is_same_v<Shape, PrintLine>) {
                s.from = s.from + by;
                s.to = s.to + by;
            } else if constexpr (std::is_same_v<Shape, PrintArc>) {
                s.centre = s.centre + by;
            } else if constexpr (std::is_same_v<Shape, PrintArea>) {
                for (Point& p : s.outline)
                    p = p + by;
            } else {
                s.at = s.at + by;
            }
        },
        print.shape);
}

} // namespace

FootprintEdit::FootprintEdit(QString name) {
    if (name.trimmed().isEmpty())
        refuse("Give the footprint a name.");
    m_now.drawing.name = std::move(name);
}

const Pad& FootprintEdit::pad(int index) const {
    if (index < 0 || index >= drawing().pads.size())
        refuse("Choose a pad in the footprint.");
    return drawing().pads[index];
}

const electrical::Symbol* FootprintEdit::symbol() const {
    if (m_now.symbol.isEmpty())
        return nullptr;
    const auto* own = m_symbols ? m_symbols->find(m_now.symbol) : nullptr;
    return own ? own : electrical::standardSymbols().find(m_now.symbol);
}

const Footing* FootprintEdit::footing() const {
    if (!m_now.package) return nullptr;
    if (!m_footing || m_footingOf != m_now.package || m_footingAt != drawing().body) {
        m_footing = std::make_shared<const Footing>(footingOf(kernel::packageBody(formOf(*m_now.package)), drawing().body));
        m_footingOf = m_now.package;
        m_footingAt = drawing().body;
    }
    return m_footing.get();
}

QStringList FootprintEdit::problems() const {
    QStringList messages = faultsOf(drawing());
    if (drawing().seat) messages.append(checkSeat(drawing()).problems);
    if (m_now.package) {
        try {
            messages.append(faultsOf(drawing(), *footing()));
        } catch (const std::exception& e) {
            messages << QString::fromUtf8(e.what());
        }
    }
    if (!m_now.symbol.isEmpty()) {
        const auto* symbol = this->symbol();
        if (!symbol) {
            messages << QObject::tr("Choose a known symbol.");
        } else {
            QSet<QString> pads;
            for (const Pad& p : drawing().pads)
                pads.insert(p.number);
            const FootprintChoice table{.pins = m_now.pins};
            QStringList missing;
            for (const auto& unit : symbol->units)
                for (const auto& pin : unit.pins) {
                    const auto own = table.padsOf(pin.number);
                    const bool onPurpose = own.isEmpty() && std::ranges::find(table.pins, pin.number, &PinPads::pin) != table.pins.end();
                    if (!pin.number.isEmpty() && !onPurpose && !missing.contains(pin.number) &&
                        std::ranges::none_of(own, [&](const QString& pad) { return pads.contains(pad); }))
                        missing << pin.number;
                }
            if (!missing.empty())
                messages << QObject::tr("Pins without pads: %1").arg(missing.join(", "));
        }
    }
    return messages;
}

void FootprintEdit::set(FootprintWork work) {
    if (m_now == work)
        return;
    // The same limits apply when typing as when opening a file. Geometric
    // faults are warnings while drawing, so a half-made footprint can be saved.
    if (work.drawing.pads.size() > kMost)
        refuse("Use at most 5000 pads.");
    footprintFrom(toJson(work.drawing));
    if (work.package && !work.detached && footprintOf(*work.package) != work.drawing)
        work.detached = true;
    m_before.append(m_now);
    if (m_before.size() > 100)
        m_before.removeFirst();
    m_now = std::move(work);
    m_after.clear();
}

void FootprintEdit::generate(const Package& package) {
    set({footprintOf(package), package, false, m_now.symbol, m_now.pins});
}

void FootprintEdit::change(const std::function<void(Footprint&)>& edit) {
    FootprintWork next = m_now;
    edit(next.drawing);
    if (next.drawing == drawing())
        return;
    if (next.drawing.seat && (next.drawing.pads != drawing().pads || next.drawing.prints != drawing().prints ||
                              next.drawing.courtyard != drawing().courtyard))
        next.detached = true;
    if (next.package && !next.detached) {
        // Another name is no other footprint: the dimensions and the body take it too.
        next.package->name = next.drawing.name;
        if (next.drawing.body.name == drawing().name)
            next.drawing.body.name = next.drawing.name;
        next.detached = footprintOf(*next.package) != next.drawing;
    }
    set(std::move(next));
}

void FootprintEdit::pattern(Pad first, const PadPattern& p) {
    const qint64 count = qint64(p.columns) * p.rows;
    if (p.columns < 1 || p.rows < 1 || count + drawing().pads.size() > kMost)
        refuse("Use a positive number of rows and columns and at most 5000 pads.");
    if (p.centre) {
        if (p.rows != 1 || *p.centre == first.at || !std::isfinite(p.sweep) || p.sweep == 0 ||
            std::abs(p.sweep) > 360)
            refuse(
                "For a circle use one row, a centre away from the first pad and a sweep up to 360 degrees.");
    } else if ((p.columns > 1 && !p.pitch.x) || (p.rows > 1 && !p.pitch.y)) {
        refuse("Give a pitch where the pattern repeats.");
    }
    change([&](Footprint& f) {
        for (int i = 0; i < count; ++i) {
            Pad pad = first;
            const int row = i / p.columns, col = i % p.columns;
            if (p.centre) {
                const int intervals = std::abs(p.sweep) == 360 ? p.columns : std::max(1, p.columns - 1);
                const double turn = p.sweep * i / intervals;
                pad.at = *p.centre + planar::turned(first.at - *p.centre, turn);
                pad.angle = std::remainder(first.angle + turn, 360.0);
            } else {
                const int x = p.snake && row % 2 ? p.columns - 1 - col : col;
                pad.at = first.at + Point{x * p.pitch.x, row * p.pitch.y};
            }
            pad.number = label(p.prefix, p.start, p.step, i);
            f.pads.append(pad);
        }
    });
}

void FootprintEdit::move(const QList<int>& pads, const QList<int>& prints, Point by) {
    change([&](Footprint& f) {
        for (int i : pads) {
            pad(i);
            f.pads[i].at = f.pads[i].at + by;
        }
        for (int i : prints) {
            Print& print = f.prints[i];
            const bool mark = marksPinOne(f, print);
            shift(print, by);
            if (mark)
                f.pinOne = *f.pinOne + by;
        }
    });
}

void FootprintEdit::remove(const QList<int>& pads, const QList<int>& prints) {
    change([&](Footprint& f) {
        for (int i = int(f.pads.size()) - 1; i >= 0; --i)
            if (pads.contains(i))
                f.pads.removeAt(i);
        for (int i = int(f.prints.size()) - 1; i >= 0; --i)
            if (prints.contains(i)) {
                if (marksPinOne(f, f.prints[i]))
                    f.pinOne.reset();
                f.prints.removeAt(i);
            }
    });
}

void FootprintEdit::markPinOne(Point at, bool bottom, Length width) {
    change([&](Footprint& f) {
        f.prints.removeIf([&](const Print& p) { return marksPinOne(f, p); });
        f.pinOne = at;
        f.prints << Print{{LayerKind::Silkscreen, bottom}, PrintLine{at, at, width}};
    });
}

void FootprintEdit::number(const QList<int>& indices, const QString& prefix, int start, int step) {
    if (indices.empty())
        refuse("Choose pads to number.");
    change([&](Footprint& f) {
        QSet<int> used;
        for (int index : indices) {
            pad(index);
            if (used.contains(index))
                refuse("Choose each pad only once.");
            f.pads[index].number = label(prefix, start, step, int(used.size()));
            used.insert(index);
        }
    });
}

void FootprintEdit::copy(const QList<int>& indices, Point by, bool mirrorX, bool mirrorY) {
    if (indices.empty())
        refuse("Choose pads to copy.");
    change([&](Footprint& f) {
        QSet<QString> used;
        for (const Pad& p : f.pads)
            used.insert(p.number);
        int n = 1;
        for (int index : indices) {
            Pad p = pad(index);
            auto reflect = [&](Point a) { return Point{mirrorX ? -a.x : a.x, mirrorY ? -a.y : a.y}; };
            p.at = reflect(p.at) + by;
            for (auto& v : p.outline)
                v = reflect(v);
            if (mirrorX != mirrorY)
                p.angle = -p.angle;
            if (!p.number.isEmpty()) {
                while (used.contains(QString::number(n)))
                    ++n;
                p.number = QString::number(n++);
            }
            f.pads.append(p);
        }
    });
}

double FootprintEdit::measure(int first, int second) const {
    const Point d = pad(second).at - pad(first).at;
    return std::hypot(planar::toMm(d.x), planar::toMm(d.y));
}

void FootprintEdit::dimension(int first, int second, double distance) {
    const double was = measure(first, second);
    if (!(was > 0 && distance > 0 && distance <= 1500))
        refuse("Choose two different centres and a positive distance in mm.");
    const Point a = pad(first).at, d = pad(second).at - a;
    change([&](Footprint& f) {
        f.pads[second].at = a + Point{std::llround(d.x * distance / was), std::llround(d.y * distance / was)};
    });
}

bool FootprintEdit::undo() {
    return restore(m_before, m_now, m_after);
}
bool FootprintEdit::redo() {
    return restore(m_after, m_now, m_before);
}

void FootprintEdit::save(const QString& path) const {
    json data = toJson(drawing());
    if (drawing().seat) {
        data["modelCopy"] = m_now.model.toBase64().toStdString();
        data["detached"] = m_now.detached;
    }
    if (m_now.package) {
        data["fromPackage"] = toJson(*m_now.package);
        data["detached"] = m_now.detached;
    }
    if (!m_now.symbol.isEmpty())
        data["checkSymbol"] = text(m_now.symbol);
    for (const PinPads& p : m_now.pins) {
        json& row = data["checkPins"].emplace_back(json{{"pin", text(p.pin)}, {"pads", json::array()}});
        for (const QString& pad : p.pads)
            row["pads"].push_back(text(pad));
    }
    const QByteArray bytes = QByteArray::fromStdString(data.dump(2) + "\n");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        refuse(text(file.errorString()));
}

void FootprintEdit::open(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        refuse(text(file.errorString()));
    const auto data = json::parse(file.readAll().toStdString(), nullptr, false);
    if (data.is_discarded())
        refuse("It cannot be read: it is no footprint file.");
    FootprintWork next{footprintFrom(data)};
    if (next.drawing.seat) {
        next.model = QByteArray::fromBase64(string(data, "modelCopy").toLatin1());
        next.detached = value(data, "detached", false);
    }
    if (data.contains("fromPackage")) {
        next.package = packageFrom(data.at("fromPackage"));
        footprintOf(*next.package);
        next.detached = value(data, "detached", false);
    }
    next.symbol = string(data, "checkSymbol");
    each(data, "checkPins", [&](const json& p) { next.pins.append(PinPads{string(p, "pin"), strings(p, "pads")}); });
    set(std::move(next));
}

QList<Point> padOutline(const sketch::Sketch& sketch) {
    const auto found = sketch::findRegions(sketch);
    if (!found.openEnds.empty() || found.regions.size() != 1 || !found.regions.front().holes.empty())
        refuse("Choose one closed sketch outline with no holes.");
    QList<Point> points;
    for (auto p : found.regions.front().outer.polygon)
        points.append({planar::fromMm(p.x), planar::fromMm(p.y)});
    return points;
}

planar::Area padOpening(const Pad& pad, LayerKind layer) {
    if (layer != LayerKind::Mask && layer != LayerKind::Paste)
        refuse("Choose mask or paste.");
    const bool mask = layer == LayerKind::Mask;
    if (mask ? !pad.hasMask : !pad.hasPaste || pad.hole)
        return {};
    Pad whole = pad;
    whole.hole.reset();
    const auto growth = mask ? pad.mask.value_or(kMaskGrowth) : pad.paste.value_or(0);
    const auto area = copperOf(whole);
    return growth ? area.offset(growth) : area;
}

} // namespace bl::board
