#include "ui/board/BoardPreview.h"

#include "ui/board/BoardRenderer.h"

#include <QCoreApplication>

#include <cmath>
#include <numbers>

namespace bl::ui {
namespace {

using namespace board;
using planar::fromMm;

enum Layers { Base, Bottom, Top, Ink, Holes };
constexpr double pi = std::numbers::pi;

Point at(double x, double y) { return {fromMm(x), fromMm(y)}; }

} // namespace

struct BoardPreview::Sample : SheetOwner {
    Scene scene;
    Look look;
    std::vector<QUuid> nets;
    SheetPage over;

    explicit Sample(const QFont& font) {
        look.layers = {{Holes, look.background, 1.0, true, LayerLook::Place::Above},
                       {Ink, QColor(219, 247, 244)},
                       {Top, QColor(255, 167, 83), 0.95},
                       {Bottom, QColor(64, 197, 255), 0.86},
                       {Base, QColor(24, 66, 67), 1.0, true, LayerLook::Place::Below}};
        for (int i = 0; i < 8; ++i) {
            nets.push_back(QUuid::createUuid());
        }
        const auto line = [this](int layer, Point a, Point b, double width, QUuid id, QUuid net = {}) {
            scene.add({id, net, layer, Stroke{a, b, fromMm(width)}});
        };
        scene.add({{}, {}, Base, Filled{{{at(-50, -24), at(-47, -27), at(47, -27), at(50, -24), at(50, 24), at(47, 27), at(-47, 27), at(-50, 24)}}}});
        for (int x : {-45, 45}) {
            for (int y : {-22, 22}) {
                const QUuid hole = QUuid::createUuid();
                scene.add({hole, {}, Holes, Stroke{at(x, y), at(x, y), fromMm(3.4)}});
                scene.add({hole, {}, Ink, Bend{at(x, y), at(x + 2.5, y), 2 * pi, fromMm(0.18)}});
            }
        }
        const QUuid chip = QUuid::createUuid(), plugs[] = {QUuid::createUuid(), QUuid::createUuid()};
        for (int side : {-1, 1}) {
            const QUuid plug = plugs[side > 0];
            for (int i = 0; i < 8; ++i) {
                const double y = (3.5 - i) * 3.6;
                const Point pin = at(side * 9, y * 0.64), pad = at(side * 40, y);
                const int copper = (i + side + 1) % 3 == 0 ? Bottom : Top;
                const Point a = at(side * (14 + i * 1.5), y * 0.64), b = at(side * (14 + i * 1.5 + std::abs(y * 0.36)), y);
                const double width = i == 4 ? 0.02 : 0.48;
                const QUuid net = nets[static_cast<size_t>(i)];
                line(copper, pin, a, width, QUuid::createUuid(), net);
                line(copper, a, b, width, QUuid::createUuid(), net);
                line(copper, b, pad, width, QUuid::createUuid(), net);
                scene.add({chip, net, Top, Rounded{pin, at(4, 1.2), fromMm(0.25)}});
                for (const int layer : {Top, Bottom}) {
                    scene.add({plug, net, layer, i == 0 ? Figure(Rounded{pad, at(2.5, 2.5), fromMm(0.45)}) : Figure(Stroke{pad, pad, fromMm(2.5)})});
                }
                scene.add({plug, {}, Holes, Stroke{pad, pad, fromMm(1.1)}});
            }
            line(Ink, at(6 * side, -10), at(6 * side, 10), 0.18, chip);
            line(Ink, at(-6, 10 * side), at(6, 10 * side), 0.18, chip);
            line(Ink, at(37 * side, -15), at(37 * side, 15), 0.16, plug);
        }
        scene.add({chip, {}, Ink, Stroke{at(-4.3, 8.3), at(-4.3, 8.3), fromMm(1.1)}});
        for (int i = 0; i < 6; ++i) { // resistors at an angle
            const QUuid part = QUuid::createUuid();
            const double angle = (i - 2.5) * pi / 9;
            const Point middle = at(-20 + i * 8, -21.5);
            const auto placed = [&](double x) { return middle + at(x * std::cos(angle), x * std::sin(angle)); };
            for (const double x : {-0.95, 0.95}) {
                scene.add({part, {}, Top, Rounded{placed(x), at(1.0, 1.3), fromMm(0.25), angle}});
            }
        }
        for (int i = 0; i < 3; ++i) {
            const double r = 4 + i * 1.2;
            const QUuid net = QUuid::createUuid();
            line(Bottom, at(-31 - r, -4), at(-31 - r, 10), 0.46, QUuid::createUuid(), net);
            scene.add({QUuid::createUuid(), net, Bottom, Bend{at(-31, 10), at(-31 - r, 10), -pi / 2, fromMm(0.46)}});
            line(Bottom, at(-31, 10 + r), at(29, 10 + r), 0.46, QUuid::createUuid(), net);
            scene.add({QUuid::createUuid(), net, Bottom, Bend{at(29, 10), at(29 + r, 10), pi / 2, fromMm(0.46)}});
            line(Bottom, at(29 + r, 10), at(29 + r, -4), 0.46, QUuid::createUuid(), net);
        }
        const auto label = [&](double x, double y, const QString& text, double height = 1.8) {
            scene.add({QUuid::createUuid(), {}, Ink, BoardRenderer::text(at(x, y), text, font, fromMm(height))});
        };
        label(-38, 20, QCoreApplication::translate("BoardPreview", "Board Preview"), 3.0);
        label(-2, -1, QStringLiteral("U1"));
        label(-42, 16, QStringLiteral("J1"));
        label(38, 16, QStringLiteral("J2"));
        label(30, -23, QStringLiteral("BL   /   01"));
        line(Ink, at(-38, -18), at(38, -18), 0.02, QUuid::createUuid());
    }

    QStringList pageNames() const override { return {QCoreApplication::translate("BoardPreview", "Layout")}; }
    int pageIndex() const override { return 0; }
    void activatePage(int) override {}
    SheetPage page() const override { return over; }
    BoardUnder board() override { return {&scene, &look}; }
    void previewMove(const QList<QUuid>&, const SheetHit&, drawing::P2) override {}
    void finishMove(const QList<QUuid>&, const SheetHit&, bool) override {}
    void nudge(const QList<QUuid>&, drawing::P2) override {}
};

BoardPreview::BoardPreview(QWidget* parent) : BoardPreview(std::make_unique<Sample>(QFont()), parent) {}
BoardPreview::BoardPreview(std::unique_ptr<Sample> sample, QWidget* parent) : SheetCanvas(*sample, parent), m_sample(std::move(sample)) {
    setGrid(1.0);
    rebuild();
}
BoardPreview::~BoardPreview() = default;

board::Scene& BoardPreview::scene() { return m_sample->scene; }
board::Look& BoardPreview::look() { return m_sample->look; }
QUuid BoardPreview::net(int number) const { return m_sample->nets.at(static_cast<size_t>(number)); }

void BoardPreview::addItems() {
    auto& [display, ids, marked, interiors, frames] = m_sample->over;
    const auto add = [&](const QUuid& id, drawing::Layer layer, auto shape, const QColor& colour) {
        display.items.push_back({.layer = layer, .owner = id, .shape = std::move(shape)});
        marked[id] = colour;
    };
    const QColor airwire(235, 235, 160), dimension(190, 205, 220);
    for (int i = 0; i < 3; ++i) {
        add(QUuid::createUuid(), drawing::Layer::Wire, drawing::Curve2::line({-19.0 + i * 8, -21.2}, {-9.0 + i * 9, -8.1}), airwire);
    }
    const QUuid width = QUuid::createUuid();
    add(width, drawing::Layer::Dimension, drawing::Curve2::line({-11, 12.5}, {11, 12.5}), dimension);
    for (const double x : {-11.0, 11.0}) {
        add(width, drawing::Layer::Dimension, drawing::Curve2::line({x, 9}, {x, 13.5}), dimension);
    }
    add(width, drawing::Layer::Dimension, drawing::Label{.at = {0, 13}, .text = QStringLiteral("22.0"), .height = 1.2, .align = drawing::TextAlign::Centre}, dimension);
    rebuild();
}

} // namespace bl::ui
