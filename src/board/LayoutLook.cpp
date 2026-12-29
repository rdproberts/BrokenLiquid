#include "board/LayoutLook.h"

#include <QObject>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

namespace bl::board {
namespace {

constexpr std::array kExtras{std::pair(Extra::OpenLines, "open"), std::pair(Extra::Holes, "holes"), std::pair(Extra::KeepOuts, "keep-outs"),
                             std::pair(Extra::Base, "board")};

QString keyOfLayer(int number) {
    for (const auto& [extra, key] : kExtras) {
        if (sceneLayer(extra) == number) {
            return QString::fromLatin1(key);
        }
    }
    const auto layer = boardLayer(number);
    return layer ? QString::fromStdString(keyOf(*layer)) : QString();
}

QColor colourOf(Layer layer) {
    static const std::array kInner{QColor(214, 196, 92), QColor(120, 205, 130), QColor(196, 132, 224), QColor(98, 196, 190), QColor(226, 128, 160), QColor(150, 160, 230)};
    switch (layer.kind) {
    case LayerKind::Copper: return layer.inner > 0 ? kInner[static_cast<std::size_t>(layer.inner - 1) % kInner.size()] : layer.bottom ? QColor(64, 152, 255) : QColor(236, 92, 74);
    case LayerKind::Mask: return layer.bottom ? QColor(96, 120, 200) : QColor(190, 90, 170);
    case LayerKind::Paste: return layer.bottom ? QColor(130, 170, 170) : QColor(170, 160, 150);
    case LayerKind::Silkscreen: return layer.bottom ? QColor(190, 178, 232) : QColor(240, 240, 222);
    case LayerKind::Courtyard: return layer.bottom ? QColor(90, 180, 220) : QColor(230, 120, 220);
    case LayerKind::Notes: return layer.bottom ? QColor(120, 150, 190) : QColor(170, 170, 120);
    case LayerKind::Outline: break;
    }
    return QColor(240, 208, 64);
}

} // namespace

int sceneLayer(Layer layer) { return static_cast<int>(layer.kind) * 100 + layer.bottom * 50 + layer.inner; }

std::optional<Layer> boardLayer(int number) {
    if (number < 0 || number >= kLayerKinds * 100) {
        return std::nullopt;
    }
    return Layer{static_cast<LayerKind>(number / 100), number % 100 >= 50, number % 50};
}

QString titleOf(int number) {
    if (number == sceneLayer(Extra::Base)) return QObject::tr("Board");
    if (number == sceneLayer(Extra::Holes)) return QObject::tr("Holes");
    if (number == sceneLayer(Extra::KeepOuts)) return QObject::tr("Keep-outs");
    if (number == sceneLayer(Extra::OpenLines)) return QObject::tr("Open connections");
    const auto layer = boardLayer(number);
    if (!layer) return {};
    const auto side = [&](const QString& top, const QString& bottom) { return layer->bottom ? bottom : top; };
    switch (layer->kind) {
    case LayerKind::Copper: return layer->inner > 0 ? QObject::tr("Inner copper %1").arg(layer->inner) : side(QObject::tr("Top copper"), QObject::tr("Bottom copper"));
    case LayerKind::Mask: return side(QObject::tr("Top mask openings"), QObject::tr("Bottom mask openings"));
    case LayerKind::Paste: return side(QObject::tr("Top solder paste"), QObject::tr("Bottom solder paste"));
    case LayerKind::Silkscreen: return side(QObject::tr("Top silkscreen"), QObject::tr("Bottom silkscreen"));
    case LayerKind::Courtyard: return side(QObject::tr("Room of parts, top"), QObject::tr("Room of parts, bottom"));
    case LayerKind::Notes: return side(QObject::tr("Notes, top"), QObject::tr("Notes, bottom"));
    case LayerKind::Outline: break;
    }
    return QObject::tr("Outline");
}

Look lookOf(const Stack& stack) {
    Look look;
    look.others = 0.35;
    look.layers << LayerLook{sceneLayer(Extra::OpenLines), QColor(236, 236, 160), 0.9, true, LayerLook::Place::Above}
                << LayerLook{sceneLayer(Extra::Holes), look.background, 1.0, true, LayerLook::Place::Above}
                << LayerLook{sceneLayer(Layer{LayerKind::Outline}), colourOf(Layer{LayerKind::Outline}), 1.0, true, LayerLook::Place::Above}
                << LayerLook{sceneLayer(Extra::KeepOuts), QColor(240, 90, 120), 0.8, true, LayerLook::Place::Above};
    for (const Layer layer : allLayers(stack)) {
        if (layer.kind != LayerKind::Outline) {
            const bool copper = layer.kind == LayerKind::Copper;
            const bool shown = copper || layer.kind == LayerKind::Silkscreen || layer.kind == LayerKind::Notes;
            look.layers << LayerLook{sceneLayer(layer), colourOf(layer), copper ? 0.85 : layer.kind == LayerKind::Mask ? 0.4 : 0.9, shown};
        }
    }
    look.layers << LayerLook{sceneLayer(Extra::Base), QColor(24, 60, 58), 1.0, true, LayerLook::Place::Below};
    return look;
}

Look lookOf(const Stack& stack, const Look& before) {
    const auto of = [](auto& look, int layer) { return std::ranges::find(look.layers, layer, &LayerLook::layer); };
    Look look = before;
    look.layers = lookOf(stack).layers;
    for (LayerLook& l : look.layers) {
        if (const auto old = of(before, l.layer); old != before.layers.end()) {
            l = *old;
        }
    }
    if (look.active && of(look, *look.active) == look.layers.end()) {
        look.active.reset();
    }
    return look;
}

void show(LayoutPreset preset, Look& look) {
    for (LayerLook& l : look.layers) {
        const auto layer = boardLayer(l.layer);
        if (!layer || layer->kind == LayerKind::Outline) {
            l.visible = preset != LayoutPreset::Copper || l.layer != sceneLayer(Extra::KeepOuts);
            continue;
        }
        const bool copper = layer->kind == LayerKind::Copper, always = copper || layer->kind == LayerKind::Silkscreen || layer->kind == LayerKind::Notes;
        switch (preset) {
        case LayoutPreset::All: l.visible = always; break;
        case LayoutPreset::Copper: l.visible = copper; break;
        case LayoutPreset::Top:
        case LayoutPreset::Bottom: l.visible = always && layer->inner == 0 && layer->bottom == (preset == LayoutPreset::Bottom); break;
        }
    }
    look.active.reset();
    if (preset == LayoutPreset::Top || preset == LayoutPreset::Bottom) {
        look.fromBelow = preset == LayoutPreset::Bottom;
    }
}

void goThrough(Look& look, int step) {
    std::vector<LayerLook*> copper;
    for (LayerLook& l : look.layers) {
        if (const auto layer = boardLayer(l.layer); layer && layer->kind == LayerKind::Copper) {
            copper.push_back(&l);
        }
    }
    if (copper.empty()) {
        return;
    }
    const auto now = look.active ? std::ranges::find(copper, *look.active, [](const LayerLook* l) { return l->layer; }) : copper.end();
    const int count = static_cast<int>(copper.size());
    const int next = now == copper.end() ? (look.fromBelow ? count - 1 : 0) : (static_cast<int>(now - copper.begin()) + step % count + count) % count;
    copper[static_cast<std::size_t>(next)]->visible = true;
    look.active = copper[static_cast<std::size_t>(next)]->layer;
}

nlohmann::json toJson(const Look& look) {
    nlohmann::json all{{"from below", look.fromBelow}};
    for (const LayerLook& l : look.layers) {
        all[keyOfLayer(l.layer).toStdString()] = {{"colour", l.colour.name().toStdString()}, {"opacity", l.opacity}, {"visible", l.visible}};
    }
    return all;
}

void readLook(const nlohmann::json& j, Look& look) {
    if (!j.is_object()) {
        return;
    }
    if (const auto below = j.find("from below"); below != j.end() && below->is_boolean()) {
        look.fromBelow = below->get<bool>();
    }
    for (LayerLook& l : look.layers) {
        const auto it = j.find(keyOfLayer(l.layer).toStdString());
        if (it == j.end() || !it->is_object()) {
            continue;
        }
        if (const auto c = it->find("colour"); c != it->end() && c->is_string()) {
            const QColor colour(QString::fromStdString(c->get<std::string>()));
            l.colour = colour.isValid() ? colour : l.colour;
        }
        if (const auto o = it->find("opacity"); o != it->end() && o->is_number()) {
            l.opacity = std::clamp(o->get<double>(), 0.05, 1.0);
        }
        if (const auto v = it->find("visible"); v != it->end() && v->is_boolean()) {
            l.visible = v->get<bool>();
        }
    }
}

} // namespace bl::board
