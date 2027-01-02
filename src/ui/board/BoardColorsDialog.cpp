#include "ui/board/BoardColorsDialog.h"

#include "board/SolidPrint.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

// A corner of a board: copper under the mask, a via, pads, and a part's outline and name.
class Picture : public QWidget {
public:
    Picture(const QColor& mask, const QColor& print, const bool& openVias, QWidget* parent)
        : QWidget(parent), m_mask(mask), m_print(print), m_openVias(openVias) {
        setMinimumSize(320, 150);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(m_mask);
        p.drawRoundedRect(rect(), 8, 8);
        p.translate(width() / 2 - 160, height() / 2 - 75);
        p.setPen(QPen(board::coveredCopper(m_mask), 7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF{{8, 30}, {60, 30}, {105, 75}, {130, 75}});
        p.drawPolyline(QPolygonF{{190, 75}, {225, 75}, {265, 115}, {312, 115}});
        p.setPen(Qt::NoPen);
        const auto disc = [&](const QColor& color, double radius) {
            p.setBrush(color);
            p.drawEllipse(QPointF(60, 30), radius, radius);
        };
        if (m_openVias) {
            disc(board::kLaminate, 15);
            disc(board::kFinishedCopper, 13);
            disc(board::kOpenBore, 6);
        } else {
            disc(board::coveredCopper(m_mask), 13);
            disc(board::coveredBore(m_mask), 6);
        }
        for (const double x : {112.0, 176.0}) {
            p.setBrush(board::kLaminate);
            p.drawRect(QRectF(x - 2, 53, 36, 44));
            p.setBrush(board::kFinishedCopper);
            p.drawRect(QRectF(x, 55, 32, 40));
        }
        p.setPen(QPen(m_print, 3));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(102, 43, 116, 64));
        QFont font = p.font();
        font.setPixelSize(22);
        p.setFont(font);
        p.drawText(QRectF(102, 10, 116, 30), Qt::AlignCenter, QStringLiteral("R12"));
    }

private:
    const QColor &m_mask, &m_print;
    const bool& m_openVias;
};

QIcon swatch(const QColor& color) {
    QPixmap picture(40, 40);
    picture.fill(Qt::transparent);
    QPainter p(&picture);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(120, 130, 140), 2));
    p.setBrush(color);
    p.drawRoundedRect(QRectF(3, 3, 34, 34), 6, 6);
    return picture;
}

} // namespace

BoardColorsDialog::BoardColorsDialog(const board::Stack& stack, QWidget* parent) : QDialog(parent), m_mask(stack.maskColor), m_print(stack.printColor), m_openVias(stack.openVias) {
    setObjectName(QStringLiteral("BoardColorsDialog"));
    setWindowTitle(tr("Solder Mask and Print"));
    auto* layout = new QVBoxLayout(this);
    m_picture = new Picture(m_mask, m_print, m_openVias, this);
    layout->addWidget(m_picture, 1);
    auto* form = new QFormLayout;
    form->addRow(tr("Solder mask"), choices(m_mask, {{tr("Green"), {0x1f, 0x6e, 0x45}}, {tr("Blue"), {0x1c, 0x4b, 0x92}}, {tr("Red"), {0xa3, 0x1f, 0x24}},
                                                     {tr("Yellow"), {0xd6, 0xa8, 0x1c}}, {tr("Purple"), {0x4d, 0x24, 0x6e}},
                                                     {tr("Black"), {0x1c, 0x1e, 0x21}}, {tr("White"), {0xee, 0xef, 0xec}}}));
    form->addRow(tr("Print"), choices(m_print, {{tr("White"), {0xf2, 0xf3, 0xee}}, {tr("Black"), {0x18, 0x19, 0x1b}}, {tr("Yellow"), {0xe8, 0xc5, 0x2e}}}));
    auto* vias = new QCheckBox(tr("Covered with solder mask"), this);
    vias->setChecked(!m_openVias);
    vias->setToolTip(tr("Otherwise the mask leaves them free on both sides, so that they can be probed and soldered."));
    connect(vias, &QCheckBox::toggled, this, [this](bool covered) {
        m_openVias = !covered;
        m_picture->update();
    });
    form->addRow(tr("Vias"), vias);
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

QWidget* BoardColorsDialog::choices(QColor& color, const QList<std::pair<QString, QColor>>& usual) {
    auto* row = new QWidget(this);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* group = new QButtonGroup(row);
    const auto button = [&](const QString& name) {
        auto* b = new QToolButton(row);
        b->setCheckable(true);
        b->setIconSize({20, 20});
        b->setToolTip(name);
        b->setAccessibleName(name);
        group->addButton(b);
        layout->addWidget(b);
        return b;
    };
    bool known = false;
    for (const auto& [name, choice] : usual) {
        QToolButton* b = button(name);
        b->setIcon(swatch(choice));
        b->setChecked(choice == color);
        known = known || choice == color;
        connect(b, &QToolButton::clicked, this, [this, &color, choice] {
            color = choice;
            m_picture->update();
        });
    }
    QToolButton* other = button(tr("Another colour"));
    other->setText(tr("Other…"));
    other->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    other->setIcon(swatch(known ? QColor(Qt::transparent) : color));
    other->setChecked(!known);
    connect(other, &QToolButton::clicked, this, [this, &color, other] {
        const QColor picked = QColorDialog::getColor(color, this, tr("Other Colour"));
        if (picked.isValid()) {
            color = picked;
            other->setIcon(swatch(picked));
            m_picture->update();
        }
    });
    layout->addStretch(1);
    return row;
}

} // namespace bl::ui
