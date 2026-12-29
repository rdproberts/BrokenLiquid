#include "ui/electrical/SymbolEditor.h"

#include <QInputDialog>
#include <QMouseEvent>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::ui {
namespace {

using namespace electrical;
using drawing::P2;
using drawing::Curve2;
using Tool = SymbolEditor;

constexpr double grid = 2.54;
Point nm(P2 p) { return {planar::fromMm(p.x), planar::fromMm(p.y)}; }
P2 toGrid(P2 p) { return {std::round(p.x / grid) * grid, std::round(p.y / grid) * grid}; }

std::optional<SymbolShape> geometry(int tool, const std::vector<P2>& points, P2 b) {
    if (points.empty()) return {};
    const auto a = points.front();
    const auto radius = sketch::length(b - a);
    if (tool == Tool::Fill) {
        auto ring = points;
        if (a != b) ring.push_back(b);
        if (ring.size() >= 3) return SymbolShape{ring};
    }
    if (radius < 1e-6) return {};
    if (tool == Tool::Rectangle && a.x != b.x && a.y != b.y)
        return SymbolShape{Curve2::polyline({a, {b.x, a.y}, b, {a.x, b.y}, a})};
    if (tool == Tool::Circle) return SymbolShape{Curve2::circle(a, radius)};
    if (tool == Tool::Arc && points.size() == 2) {
        const auto v = points[1] - a, w = b - a;
        auto angle = std::atan2(sketch::cross(v, w), sketch::dot(v, w));
        if (angle < 0) angle += 2 * std::numbers::pi;
        if (angle < 1e-6 || sketch::length(v) < 1e-6) return {};
        return SymbolShape{Curve2::arc(a, sketch::length(v), std::atan2(v.y, v.x), angle)};
    }
    return SymbolShape{Curve2::line(points.back(), b)};
}

} // namespace

SymbolPane::SymbolPane(SymbolEditor& window, SymbolStyle which)
    : QObject(&window), style(which), editor(window) {
    canvas = new SheetCanvas(*this, &window);
    canvas->installEventFilter(this);
    canvas->setGrid(grid);
    connect(canvas, &SheetCanvas::editRequested, this, [this](const QUuid& id) {
        const int i = int(ids.indexOf(id));
        if (i >= 0) editor.edit(picks.at(i));
    });
    connect(canvas, &SheetCanvas::deleteRequested, this, [this] { change(Edit::Delete); });
}

void SymbolPane::setMode() {
    points.clear();
    canvas->setTool(editor.tool() == Tool::Select ? nullptr : this);
}

void SymbolPane::fitPage() {
    auto& m = editor.model;
    const auto box = boxOf(m.value.units.at(m.unit), style);
    const auto centre = box.isEmpty() ? P2{} : box.middle();
    const auto half = [](double d) { return std::ceil(d / (2 * grid) + 6) * grid; };
    width = 2 * std::max(14 * grid, half(box.width()));
    height = 2 * std::max(13 * grid, half(box.height()));
    origin = {width / 2 - grid * std::round(centre.x / grid), height / 2 - grid * std::round(centre.y / grid)};
    canvas->rebuild();
    canvas->fit();
}

SheetPage SymbolPane::page() const {
    const auto& m = editor.model;
    const auto& value = preview ? *preview : m.value;
    const auto& unit = value.units.at(m.unit);
    QHash<QString, QString> texts;
    for (const auto& field : unit.fields) texts[field.name] = field.name;
    texts["reference"] = value.prefix + "1";
    texts["value"] = value.name;
    SheetPage page;
    page.display = {width, height, itemsOf(value, m.unit + 1, style, {nm(origin)}, texts)};
    // Keep selection identities while the model is only moving. Pin strokes and both labels pick as one.
    auto& items = page.display.items;
    picks.clear();
    size_t i = 0;
    const auto tag = [&](Element type, int index, size_t n) {
        if (ids.size() == picks.size()) ids.append(QUuid::createUuid());
        const auto id = ids.at(picks.size());
        picks.append(Pick{type, index});
        while (n-- && i < items.size()) items[i++].owner = id;
    };
    for (int j = 0; j < int(unit.drawing(style).size()); ++j) tag(Element::Shape, j, 1);
    for (int j = 0; j < unit.pins.size(); ++j) {
        const auto& p = unit.pins[j];
        tag(Element::Pin, j, int(p.length > 0) + int(p.shape != PinShape::Line) + int(p.shape == PinShape::InvertedClock)
            + int(unit.pinNames && !p.name.isEmpty()) + int(unit.pinNumbers && !p.number.isEmpty()));
    }
    for (int j = 0; j < unit.fields.size(); ++j) tag(Element::Field, j, texts.value(unit.fields[j].name).isEmpty() ? 0 : 1);
    ids.resize(picks.size());
    return page;
}

QList<Pick> SymbolPane::selection() const {
    QList<Pick> result;
    for (auto id : canvas->selection()) {
        auto i = ids.indexOf(id);
        if (i >= 0) result.append(picks.at(i));
    }
    return result;
}

void SymbolPane::selectGroup() {
    QList<QUuid> group;
    for (auto pick : selection()) {
        for (auto member : editor.model.group(pick)) {
            if (!group.contains(ids.at(picks.indexOf(member)))) group.append(ids.at(picks.indexOf(member)));
        }
    }
    if (!group.empty()) canvas->setSelection(group);
}

void SymbolPane::change(Edit edit) {
    editor.choose(this);
    auto chosen = selection();
    if (chosen.empty()) return;
    canvas->clearSelection();
    editor.apply(editor.model.changed(chosen, edit, edit == Edit::Copy ? Point{kGrid, -kGrid} : Point{}));
}

void SymbolPane::previewMove(const QList<QUuid>&, const SheetHit&, P2 delta) {
    preview = editor.model.changed(selection(), Edit::Move, nm(delta));
    canvas->rebuild();
}

void SymbolPane::finishMove(const QList<QUuid>&, const SheetHit&, bool keep) {
    auto moved = std::exchange(preview, {});
    if (keep && moved) editor.apply(std::move(*moved));
    else canvas->rebuild();
}

void SymbolPane::nudge(const QList<QUuid>&, P2 delta) {
    if (!selection().empty()) editor.apply(editor.model.changed(selection(), Edit::Move, nm(delta * grid)));
}

bool SymbolPane::eventFilter(QObject*, QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::FocusIn) editor.choose(this);
    if (event->type() == QEvent::MouseButtonRelease && editor.tool() == Tool::Pin && !points.empty()) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton) return false;
        auto d = toGrid(canvas->toSheet(mouse->position())) - origin - points.front();
        Pin pin;
        QSet<QString> used;
        for (const auto& unit : std::as_const(editor.model.value.units)) {
            for (const auto& p : unit.pins) used.insert(p.number);
        }
        int number = 1;
        while (used.contains(QString::number(number))) ++number;
        pin.number = QString::number(number);
        pin.side = std::abs(d.x) > std::abs(d.y) ? (d.x < 0 ? Side::Left : Side::Right)
                                                : (d.y < 0 ? Side::Bottom : Side::Top);
        pin.length = std::max(1LL, std::llround(std::max(std::abs(d.x), std::abs(d.y)) / grid)) * kGrid;
        const auto edge = nm(points.front());
        points.clear();
        if (editor.editPin(pin)) {
            Point step;
            if (pin.side == Side::Left || pin.side == Side::Right) step.x = pin.side == Side::Left ? -pin.length : pin.length;
            else step.y = pin.side == Side::Bottom ? -pin.length : pin.length;
            pin.at = edge + step;
            auto next = editor.model.value;
            next.units[editor.model.unit].pins.append(pin);
            editor.apply(std::move(next));
        }
        canvas->update();
        return true;
    }
    return false;
}

void SymbolPane::sheetMoved(const SheetHit& hit) { pointer = toGrid(hit.at); }

void SymbolPane::sheetClicked(const SheetHit& hit) {
    auto& model = editor.model;
    const int tool = editor.tool();
    pointer = toGrid(hit.at);
    const P2 at = pointer - origin;
    auto next = model.value;
    if (tool == Tool::Text || tool == Tool::Field) {
        auto label = QInputDialog::getText(&editor, tr("Symbol"), tool == Tool::Text ? tr("Text") : tr("Field name")).trimmed();
        if (label.isEmpty()) return;
        if (tool == Tool::Field) next.units[model.unit].fields.append(SymbolField{label, at});
        else model.shapes(next).push_back({drawing::Label{at, label, 1.8}});
    } else if (points.empty() || (tool == Tool::Arc && points.size() == 1) ||
               (tool == Tool::Fill && (points.size() < 3 || at != points.front()))) {
        if (points.empty() || points.back() != at) points.push_back(at);
        return;
    } else {
        auto shape = geometry(tool, points, at);
        if (!shape || (tool == Tool::Rectangle && (points.front().x == at.x || points.front().y == at.y))) return;
        model.shapes(next).push_back(std::move(*shape));
    }
    points.clear();
    editor.apply(std::move(next));
}

std::vector<drawing::Item> SymbolPane::overlay() const {
    auto local = points;
    for (auto& p : local) p = p + origin;
    auto shape = geometry(editor.tool(), local, pointer);
    if (!shape) return {};
    return {{drawing::Layer::Symbol, {}, -1, shape->shape}};
}

} // namespace bl::ui
