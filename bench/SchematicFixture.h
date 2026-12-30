#pragma once

// A page of a circuit on a canvas without a window, for tests and benchmarks.

#include "bench/Fonts.h"
#include "board/PageEdit.h"
#include "ui/board/SchematicPage.h"

#include <QImage>

namespace bl::bench {

// Resistors, capacitors, transistors and gates in rows.
inline board::Design schematicOf(int count) {
    board::Design design = board::newDesign({}, drawing::DraftingStandard::Iso);
    const char* const kinds[] = {"resistor", "capacitor", "transistor-npn", "gate-nand"};
    for (int i = 0; i < count; ++i) {
        const electrical::Symbol& symbol = *electrical::standardSymbols().find(QLatin1String(kinds[i % 4]));
        if (i < 4) {
            design.keep(symbol);
        }
        board::Component c{.id = QUuid::createUuid(), .reference = symbol.prefix + QString::number(i + 1), .value = QStringLiteral("10k"), .symbol = symbol.name};
        const planar::Point at{(12 + 8 * (i % 18)) * electrical::kGrid, (22 + 8 * (i / 18)) * electrical::kGrid};
        design.circuit.pages.front().symbols.append({QUuid::createUuid(), c.id, 1, {at, i % 4, i % 3 == 0}});
        design.circuit.components.append(std::move(c));
    }
    return design;
}

// Ten symbols per row, wired in pairs. Move one end of the first fifty pairs.
inline board::Design wiredPage() {
    auto design = board::newDesign({}, drawing::DraftingStandard::Iso);
    const auto& r = *electrical::standardSymbols().find(QStringLiteral("resistor"));
    design.keep(r);
    auto& page = design.circuit.pages.front();
    const auto pins = design.symbols->pins(r.name, 1);
    for (int i = 0; i < 200; ++i) {
        board::Component c{.id = QUuid::createUuid(), .reference = QStringLiteral("R%1").arg(i + 1), .symbol = r.name};
        const planar::Point at{(10 + 15 * (i % 10)) * electrical::kGrid, (12 + 5 * (i / 10)) * electrical::kGrid};
        page.symbols.append({QUuid::createUuid(), c.id, 1, {at}});
        design.circuit.components.append(c);
        if (i % 2) page.lines.append({QUuid::createUuid(), page.symbols[i-1].pose.apply(pins.back().at), at + pins.front().at});
    }
    return design;
}

struct SchematicFixture : private ui::CanvasPage { // as SheetCanvas has it, with an image for the window
    static constexpr double scale = 4.0;

    explicit SchematicFixture(board::BoardDocument& document)
        : CanvasPage(owner), owner(&document, *this, [this](std::span<const ui::SheetChange> changes) { update(changes); }) {
        grid(planar::toMm(electrical::kGrid));
        QObject::connect(&document, &doc::DocumentBase::modelChanged, &document, [this] {
            owner.find();
            reload();
        });
        reload();
        image = full();
    }
    SchematicFixture(const SchematicFixture&) = delete;

    void press(drawing::P2 at) {
        pressed = hit(at, 0.5);
        select(pressed.annotation.isNull() ? QList<QUuid>() : QList<QUuid>{pressed.annotation});
    }
    void dragTo(drawing::P2 at) { preview(pressed, at); }
    void takeFifty(const electrical::Page& page) {
        QList<QUuid> ids;
        for (int i = 0; i < 100; i += 2) ids.append(page.symbols[i].id);
        select(ids);
        pressed = {};
    }
    void dragFifty() {
        for (int i = 0; i < 60; ++i) {
            dragTo({2.54 * (i % 3), 2.54 * (1 + i % 2)});
            auto frame = image.copy();
            QPainter painter(&frame);
            owner.paintOver(painter, {{}, scale, [&](drawing::P2 p) { return QPointF(p.x*scale, image.height()-p.y*scale); }});
        }
    }
    void drop(bool keep = true) { finish(keep); }
    QImage full() const {
        QImage out(QSize(static_cast<int>(m_display.width * scale), static_cast<int>(m_display.height * scale)), QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&out);
        paintPage(painter, out.rect(), Qt::gray, QPointF(0, out.height()), scale);
        return out;
    }
    const QList<QUuid>& selection() const { return selected(); }
    QList<QUuid> inside(const drawing::Box2& box) const { return owner.chosen(inRectangle(box)); }

    ui::SchematicPage owner;
    QImage image;
    ui::SheetHit pressed;
    std::size_t painted = 0; // strokes, by the last step

private:
    void update(std::span<const ui::SheetChange> changes) {
        const auto dirty = replace(changes);
        if (!dirty || dirty->isEmpty()) {
            return;
        }
        QPainter painter(&image);
        painted = paintPage(painter, image.rect(), Qt::gray, QPointF(0, image.height()), scale,
                            patchRect(*dirty, QPointF(0, image.height()), scale).intersected(image.rect()));
    }
};

} // namespace bl::bench
