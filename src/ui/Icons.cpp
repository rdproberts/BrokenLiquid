#include "ui/Icons.h"

#include <QApplication>
#include <QFile>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRegularExpression>
#include <QStyle>
#include <QStyleOption>
#include <QSvgRenderer>

namespace bl::ui {
namespace {

bool g_dark = false;
QHash<QString, QIcon> g_icons;
QHash<QString, QPixmap> g_pixmaps; // in the current theme

QString abbreviation(const QString& label) {
    const QStringList words = label.split(QRegularExpression(QStringLiteral("[\\s/_.-]+")), Qt::SkipEmptyParts);
    QString abbr;
    for (const QString& w : words) {
        if (w.front().isLetterOrNumber()) {
            abbr += w.front().toUpper();
        }
        if (abbr.size() == 2) {
            break;
        }
    }
    if (abbr.isEmpty()) {
        abbr = QStringLiteral("?");
    }
    return abbr;
}

QPixmap placeholder(const QString& text, int size) {
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(1.5, 1.5, size - 3.0, size - 3.0);
    QPainterPath path;
    path.addRoundedRect(r, size * 0.22, size * 0.22);
    p.fillPath(path, g_dark ? QColor(0x22, 0xC3, 0xE6, 60) : QColor(0x22, 0xC3, 0xE6, 45));
    p.setPen(QPen(g_dark ? QColor(0x9F, 0xB3, 0xC8) : QColor(0x2B, 0x45, 0x63), size / 20.0));
    p.drawPath(path);
    QFont f = p.font();
    f.setBold(true);
    f.setPixelSize(static_cast<int>(size * (text.size() > 1 ? 0.40 : 0.5)));
    p.setFont(f);
    p.setPen(g_dark ? QColor(0xE6, 0xEE, 0xF5) : QColor(0x1B, 0x26, 0x33));
    p.drawText(r, Qt::AlignCenter, text);
    return pm;
}

QPixmap renderSvg(const QString& file, int size) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    QByteArray svg = f.readAll();
    if (g_dark) {
        // Icons use #1F3A5A for strokes; lighten for the dark theme.
        svg.replace("#1F3A5A", "#D5E0EA");
    }
    QSvgRenderer renderer(svg);
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    renderer.render(&p);
    return pm;
}

// Draws when it is shown, so actions and buttons made earlier follow a change of theme, and every size
// and screen scale is sharp.
class ThemedIcon : public QIconEngine {
public:
    ThemedIcon(QString name, const QString& label) : m_name(std::move(name)), m_label(label.isEmpty() ? m_name : label) {}

    QIconEngine* clone() const override { return new ThemedIcon(*this); }
    QString key() const override { return QStringLiteral("bl-themed"); }
    QSize actualSize(const QSize& size, QIcon::Mode /*mode*/, QIcon::State /*state*/) override {
        const int side = std::min(size.width(), size.height());
        return {side, side};
    }
    QList<QSize> availableSizes(QIcon::Mode /*mode*/, QIcon::State /*state*/) override {
        return {{16, 16}, {20, 20}, {24, 24}, {32, 32}, {48, 48}, {64, 64}};
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State /*state*/) override {
        const int side = std::min(size.width(), size.height());
        if (side <= 0) {
            return {};
        }
        const QString id = QStringLiteral("%1|%2|%3|%4").arg(m_name, m_label).arg(side).arg(static_cast<int>(mode));
        if (auto it = g_pixmaps.constFind(id); it != g_pixmaps.constEnd()) {
            return it.value();
        }
        const QString file = QStringLiteral(":/icons/%1.svg").arg(m_name);
        QPixmap pm = QFile::exists(file) ? renderSvg(file, side) : placeholder(abbreviation(m_label), side);
        if (mode != QIcon::Normal) {
            QStyleOption option;
            option.palette = QApplication::palette();
            pm = QApplication::style()->generatedIconPixmap(mode, pm, &option);
        }
        g_pixmaps.insert(id, pm);
        return pm;
    }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        const qreal ratio = painter->device() ? painter->device()->devicePixelRatio() : 1.0;
        QPixmap pm = pixmap(rect.size() * ratio, mode, state);
        pm.setDevicePixelRatio(ratio);
        QRectF at(QPointF(), pm.deviceIndependentSize());
        at.moveCenter(QRectF(rect).center());
        painter->drawPixmap(at.topLeft(), pm);
    }

private:
    QString m_name, m_label;
};

} // namespace

void setIconDarkMode(bool dark) {
    if (g_dark != dark) {
        g_dark = dark;
        g_pixmaps.clear();
    }
}

QIcon icon(const QString& name, const QString& label) {
    const QString key = name + QLatin1Char('|') + label;
    if (auto it = g_icons.constFind(key); it != g_icons.constEnd()) {
        return it.value();
    }
    return *g_icons.insert(key, QIcon(new ThemedIcon(name, label)));
}

} // namespace bl::ui
