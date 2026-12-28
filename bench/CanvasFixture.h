#pragma once

#include "ui/electrical/CanvasPage.h"

namespace bl::bench {

// A crowded page and an empty one. The centre stroke crosses a neighbour after a move.
struct CanvasFixture : ui::SheetOwner {
    drawing::Display display;
    int index = 0;
    drawing::P2 delta;
    int cancelled = 0;
    static constexpr size_t middle = 2550;
    static constexpr double scale = 4.0;
    const QPointF origin{0, 600};
    const QSize size{1200, 600};

    CanvasFixture() {
        display.width = 300;
        display.height = 150;
        for (int row = 0; row < 50; ++row) {
            for (int column = 0; column < 100; ++column) {
                drawing::Item item;
                item.owner = QUuid::createUuid();
                const drawing::P2 start{column * 3.0, row * 3.0 + 1};
                item.shape = drawing::Curve2::line(start, start + drawing::P2{2, 0});
                display.items.push_back(item);
            }
        }
    }

    QStringList pageNames() const override { return {QStringLiteral("Full"), QStringLiteral("Empty")}; }
    int pageIndex() const override { return index; }
    void activatePage(int i) override { index = i; }
    ui::SheetPage page() const override {
        ui::SheetPage page;
        page.display = index == 0 ? display : drawing::Display{300, 150, {}};
        return page;
    }
    void previewMove(const QList<QUuid>&, const ui::SheetHit&, drawing::P2 by) override { delta = by; }
    void finishMove(const QList<QUuid>&, const ui::SheetHit&, bool keep) override {
        if (!keep) {
            delta = {};
            ++cancelled;
        }
    }
    void nudge(const QList<QUuid>&, drawing::P2 by) override { delta = by; }

    ui::SheetChange moved() const {
        auto item = display.items[middle];
        item.shape = drawing::Curve2::line({150, 78}, {152, 80});
        return {middle, item};
    }

    QImage full(const ui::CanvasPage& canvas) const {
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&image);
        canvas.paintPage(painter, image.rect(), Qt::gray, origin, scale);
        painter.end();
        return image;
    }

    size_t repair(ui::CanvasPage& canvas, QImage& image) const {
        const auto change = moved();
        const auto dirty = canvas.replace(std::span(&change, 1));
        if (!dirty) {
            return 0;
        }
        const auto patch = canvas.patchRect(*dirty, origin, scale);
        QPainter painter(&image);
        return canvas.paintPage(painter, image.rect(), Qt::gray, origin, scale, patch);
    }
};

} // namespace bl::bench
