#include "ui/board/PartPicker.h"

#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/board/PartPicture.h"

#include <QAbstractListModel>
#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace bl::ui {
namespace {

using namespace board;

enum Scope { All, Recent, Favourites, One, Connectors, Terminals, Cables };

QString valueHint(Quantity quantity) {
    switch (quantity) {
    case Quantity::Resistance: return QStringLiteral("10k");
    case Quantity::Capacitance: return QStringLiteral("100n");
    case Quantity::Inductance: return QStringLiteral("4.7u");
    case Quantity::Frequency: return QStringLiteral("16 MHz");
    case Quantity::Voltage: return QStringLiteral("5.1 V");
    case Quantity::Current: return QStringLiteral("500 mA");
    case Quantity::Power: return QStringLiteral("0.25 W");
    case Quantity::None: break;
    }
    return {};
}
QString nameOf(Quantity quantity) {
    switch (quantity) {
    case Quantity::Resistance: return PartPicker::tr("resistance");
    case Quantity::Capacitance: return PartPicker::tr("capacitance");
    case Quantity::Inductance: return PartPicker::tr("inductance");
    case Quantity::Frequency: return PartPicker::tr("frequency");
    case Quantity::Voltage: return PartPicker::tr("voltage");
    case Quantity::Current: return PartPicker::tr("current");
    case Quantity::Power: return PartPicker::tr("power");
    case Quantity::None: break;
    }
    return {};
}

// The second line of an entry: what tells it from others with a similar name.
QString summaryOf(const FoundPart& found) {
    const LibraryPart& part = *found.part;
    QStringList words;
    if (!found.value.isEmpty()) {
        words << found.value;
    }
    if (!part.description.isEmpty()) {
        words << part.description;
    }
    if (!part.numbers.isEmpty()) {
        words << (part.numbers.front().maker + QLatin1Char(' ') + part.numbers.front().number).trimmed();
    }
    if (part.footprints.isEmpty()) {
        words << PartPicker::tr("symbol only");
    }
    return words.join(QStringLiteral(" · "));
}

// Two lines for each: its name and its summary, with the library on the right.
class TwoLines : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override {
        return {120, 2 * option.fontMetrics.height() + 10};
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyleOptionViewItem o = option;
        initStyleOption(&o, index);
        const QString name = o.text;
        o.text.clear();
        const QWidget* widget = option.widget;
        QStyle* style = widget ? widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &o, painter, widget);
        const bool selected = option.state & QStyle::State_Selected;
        const QColor ink = option.palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
        QColor faint = selected ? ink : themeColors(currentTheme()).textMuted;
        painter->save();
        const QRect box = option.rect.adjusted(8, 4, -8, -4);
        const int line = option.fontMetrics.height();
        const QString library = index.data(Qt::UserRole + 1).toString();
        const int right = option.fontMetrics.horizontalAdvance(library);
        painter->setPen(faint);
        painter->drawText(QRect(box.left(), box.top(), box.width(), line), Qt::AlignRight | Qt::AlignVCenter, library);
        painter->drawText(QRect(box.left(), box.top() + line + 2, box.width(), line), Qt::AlignLeft | Qt::AlignVCenter,
                          option.fontMetrics.elidedText(index.data(Qt::UserRole).toString(), Qt::ElideRight, box.width()));
        painter->setPen(ink);
        painter->drawText(QRect(box.left(), box.top(), box.width() - right - 10, line), Qt::AlignLeft | Qt::AlignVCenter,
                          option.fontMetrics.elidedText(name, Qt::ElideRight, box.width() - right - 10));
        painter->restore();
    }
};

} // namespace

class PartPicker::Found : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;

    std::vector<FoundPart> all;
    std::function<bool(const PartKey&)> isFavourite;

    void set(std::vector<FoundPart> found) {
        beginResetModel();
        all = std::move(found);
        endResetModel();
    }
    static PartKey keyOf(const FoundPart& found) { return {found.library->id(), found.part->name}; }

    int rowCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : static_cast<int>(all.size()); }
    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid()) {
            return {};
        }
        const FoundPart& found = all[index.row()];
        switch (role) {
        case Qt::DisplayRole: return isFavourite(keyOf(found)) ? QStringLiteral("★ ") + found.part->name : found.part->name;
        case Qt::ToolTipRole: return found.part->description;
        case Qt::AccessibleTextRole: return QString(found.part->name + QStringLiteral(", ") + summaryOf(found));
        case Qt::UserRole: return summaryOf(found);
        case Qt::UserRole + 1: return found.library->name();
        default: return {};
        }
    }
};

// The symbol, the footprint and the body beside each other.
void PartPictures::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const ThemeColors colors = themeColors(currentTheme());
    const QStringList names{tr("Symbol"), tr("Footprint, from above"), tr("3D body")};
    for (int i = 0; i < 3; ++i) {
        const double w = width() / 3.0;
        const QRectF box(i * w + 4, 0, w - 8, height() - 24);
        QColor edge = colors.textMuted;
        edge.setAlphaF(0.35f);
        painter.setPen(QPen(edge, 1.0));
        painter.setBrush(palette().color(QPalette::Base));
        painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        const QRectF inside = box.adjusted(2, 2, -2, -2);
        const bool there = i == 0 ? symbol != nullptr : i == 1 ? footprint != nullptr : !body.isNull();
        if (!there) {
            painter.setPen(colors.textMuted);
            painter.drawText(inside, Qt::AlignCenter, i == 2 && drawing ? tr("Drawing…") : tr("None"));
        } else if (i == 0) {
            paintSymbol(painter, inside, *symbol, style, colors.text);
        } else if (i == 1) {
            paintFootprint(painter, inside, *footprint);
        } else {
            const double side = std::min(inside.width(), inside.height());
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(QRectF(inside.center().x() - 0.5 * side, inside.center().y() - 0.5 * side, side, side), body);
        }
        painter.setPen(colors.textMuted);
        painter.drawText(QRectF(box.left(), box.bottom() + 2, box.width(), 22), Qt::AlignCenter, names[i]);
    }
}

PartPicker::PartPicker(Libraries& libraries, QWidget* parent)
    : QWidget(parent), m_libraries(libraries), m_found(new Found(this)), m_find(new QLineEdit(this)), m_scope(new QComboBox(this)),
      m_list(new QListView(this)), m_note(new QLabel(this)), m_menu(new QMenu(this)), m_name(new QLabel(this)), m_star(new QToolButton(this)),
      m_description(new QLabel(this)), m_pictures(new PartPictures(this)), m_footprintLabel(new QLabel(tr("&Footprint"), this)),
      m_footprint(new QComboBox(this)), m_valueLabel(new QLabel(tr("&Value"), this)), m_value(new QLineEdit(this)), m_facts(new QLabel(this)),
      m_faults(new QLabel(this)) {
    auto* split = new QSplitter(this);
    split->setChildrenCollapsible(false);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(split);

    auto* left = new QWidget(split);
    auto* side = new QVBoxLayout(left);
    side->setContentsMargins(0, 0, 4, 0);
    m_find->setPlaceholderText(tr("Name, value, size or part number: 10k 0603"));
    m_find->setAccessibleName(tr("Find a component"));
    m_find->setClearButtonEnabled(true);
    m_find->installEventFilter(this); // the arrow keys go through the list from here
    side->addWidget(m_find);
    auto* row = new QHBoxLayout;
    m_scope->setAccessibleName(tr("Where to look"));
    row->addWidget(m_scope, 1);
    auto* manage = new QPushButton(tr("Libraries"), left);
    manage->setMenu(m_menu);
    row->addWidget(manage);
    side->addLayout(row);
    m_found->isFavourite = [this](const PartKey& key) { return m_libraries.isFavourite(key); };
    m_list->setModel(m_found);
    m_list->setItemDelegate(new TwoLines(m_list));
    m_list->setUniformItemSizes(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setMinimumWidth(300);
    m_list->setAccessibleName(tr("Components"));
    side->addWidget(m_list, 1);
    m_note->setObjectName(QStringLiteral("PaneHint"));
    m_note->setWordWrap(true);
    side->addWidget(m_note);

    auto* right = new QWidget(split);
    auto* details = new QVBoxLayout(right);
    details->setContentsMargins(8, 0, 0, 0);
    row = new QHBoxLayout;
    QFont title = m_name->font();
    title.setBold(true);
    title.setPointSizeF(1.2 * title.pointSizeF());
    m_name->setFont(title);
    m_name->setTextFormat(Qt::PlainText);
    m_name->setWordWrap(true);
    m_name->setTextInteractionFlags(Qt::TextSelectableByMouse);
    row->addWidget(m_name, 1);
    m_star->setCheckable(true);
    m_star->setAutoRaise(true);
    row->addWidget(m_star, 0, Qt::AlignTop);
    details->addLayout(row);
    m_description->setTextFormat(Qt::PlainText);
    m_description->setWordWrap(true);
    details->addWidget(m_description);
    details->addWidget(m_pictures, 1);
    auto* form = new QFormLayout;
    m_valueLabel->setBuddy(m_value);
    m_footprintLabel->setBuddy(m_footprint);
    form->addRow(m_valueLabel, m_value);
    form->addRow(m_footprintLabel, m_footprint);
    details->addLayout(form);
    m_faults->setWordWrap(true);
    m_faults->setTextFormat(Qt::PlainText);
    details->addWidget(m_faults);
    m_facts->setWordWrap(true);
    m_facts->setTextFormat(Qt::RichText);
    m_facts->setTextInteractionFlags(Qt::TextBrowserInteraction);
    m_facts->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    details->addWidget(m_facts);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);

    connect(m_find, &QLineEdit::textChanged, this, &PartPicker::search);
    connect(m_scope, &QComboBox::currentIndexChanged, this, &PartPicker::search);
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this, &PartPicker::show);
    connect(m_list, &QListView::doubleClicked, this, [this] {
        if (picked()) {
            emit activated();
        }
    });
    connect(m_value, &QLineEdit::textChanged, this, &PartPicker::changed);
    connect(m_footprint, &QComboBox::currentIndexChanged, this, [this] {
        const QString name = m_footprint->currentData().toString();
        m_pictures->footprint = m_whole.footprints.value(name);
        drawBody();
        emit changed();
    });
    connect(m_star, &QToolButton::toggled, this, [this](bool on) {
        if (m_shown) {
            m_libraries.setFavourite(*m_shown, on);
        }
        m_star->setText(on ? QStringLiteral("★") : QStringLiteral("☆"));
        m_star->setToolTip(on ? tr("Remove from the favourites") : tr("Add to the favourites"));
        m_list->viewport()->update();
    });
    connect(m_facts, &QLabel::linkActivated, this, [this](const QString& link) {
        if (link == "other-half") {
            const auto number = m_whole.part.electrical.matingNumber;
            m_scope->setCurrentIndex(0);
            setText(number);
            return;
        }
        // Libraries come from anywhere: only a web page is opened.
        if (const QUrl url(link); url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http")) {
            QDesktopServices::openUrl(url);
        }
    });
    connect(m_note, &QLabel::linkActivated, this, [this](const QString& id) {
        if (const Libraries::Entry* entry = m_libraries.entry(QUuid(id)); entry && entry->library) {
            QMessageBox::information(this, entry->library->name(), tr("These files cannot be used:\n\n%1").arg(entry->library->faults().mid(0, 20).join(u'\n')));
        }
    });
    connect(&m_drawing, &QFutureWatcher<QImage>::finished, this, [this] {
        if (m_drawAgain) {
            m_drawAgain = false;
            drawBody();
            return;
        }
        m_pictures->body = m_drawing.result();
        m_pictures->drawing = false;
        m_pictures->update();
    });
    connect(&m_libraries, &Libraries::changed, this, [this] {
        fillScopes();
        search();
    });
    connect(m_menu, &QMenu::aboutToShow, this, &PartPicker::fillLibraries);
    setFocusProxy(m_find);
    m_star->setText(QStringLiteral("☆"));
    m_libraries.refresh();
    fillScopes();
    search();
}

PartPicker::~PartPicker() {
    m_drawing.disconnect(this);
}

void PartPicker::setStyle(electrical::SymbolStyle style) {
    m_style = style;
    m_pictures->style = style;
    m_pictures->update();
}

void PartPicker::setText(const QString& text) {
    m_find->setText(text);
}

void PartPicker::fillScopes() {
    const QSignalBlocker quiet(m_scope);
    const QVariant before = m_scope->currentData();
    const QVariant library = m_scope->currentData(Qt::UserRole + 1);
    m_scope->clear();
    m_scope->addItem(tr("All libraries"), All);
    m_scope->addItem(tr("Recently used"), Recent);
    m_scope->addItem(tr("Favourites"), Favourites);
    m_scope->addItem(tr("Connectors"), Connectors);
    m_scope->addItem(tr("Terminals"), Terminals);
    m_scope->addItem(tr("Cables"), Cables);
    m_scope->insertSeparator(6);
    for (const Libraries::Entry& e : m_libraries.entries()) {
        if (e.library && !(e.library->parts().empty() && e.folder == m_libraries.ownFolder())) {
            m_scope->addItem(e.library->name(), One);
            m_scope->setItemData(m_scope->count() - 1, e.id, Qt::UserRole + 1);
        }
    }
    for (int i = 0; i < m_scope->count(); ++i) {
        if (before.isValid() && m_scope->itemData(i) == before && m_scope->itemData(i, Qt::UserRole + 1) == library) {
            m_scope->setCurrentIndex(i);
        }
    }
}

void PartPicker::electricalOnly() {
    m_electrical = true;
    search();
    emit changed();
}

void PartPicker::search() {
    const int scope = m_scope->currentData().toInt();
    const QString text = m_find->text();
    std::vector<FoundPart> found;
    if (scope == One) {
        if (const Libraries::Entry* e = m_libraries.entry(m_scope->currentData(Qt::UserRole + 1).toUuid()); e && e->library) {
            found = PartSearch::in({e->library}, text);
        }
    } else {
        found = m_libraries.search(text);
        if (scope == Favourites) {
            std::erase_if(found, [&](const FoundPart& f) { return !m_libraries.isFavourite(Found::keyOf(f)); });
        } else if (scope == Recent) {
            const QList<PartKey>& recent = m_libraries.recent();
            std::erase_if(found, [&](const FoundPart& f) { return !recent.contains(Found::keyOf(f)); });
            std::ranges::stable_sort(found, {}, [&](const FoundPart& f) { return recent.indexOf(Found::keyOf(f)); });
        }
    }
    std::erase_if(found, [&](const FoundPart& f) {
        const auto& kind = f.part->electrical.kind;
        if (scope == Connectors) return kind != "plug" && kind != "socket";
        if (scope == Terminals) return kind != "terminal";
        if (scope == Cables) return kind != "cable";
        return m_electrical && kind.isEmpty();
    });
    const std::optional<PartKey> before = text.trimmed().isEmpty() ? m_shown : std::nullopt;
    if (!text.isEmpty()) {
        std::stable_partition(found.begin(), found.end(), [&](const auto& f) {
            return std::ranges::any_of(f.part->numbers, [&](const auto& n) { return n.number == text; });
        });
    }
    m_found->set(std::move(found));
    int row = m_found->all.empty() ? -1 : 0;
    if (before) { // looking at the same one still, when it is there
        const auto it = std::ranges::find(m_found->all, *before, &Found::keyOf);
        if (it != m_found->all.end()) {
            row = static_cast<int>(it - m_found->all.begin());
        }
    }
    m_list->setCurrentIndex(m_found->index(row));
    setNote();
    show();
}

void PartPicker::setNote() {
    QStringList lines;
    if (m_found->all.empty()) {
        lines << (m_libraries.isReading()                          ? tr("Reading the libraries…")
                  : m_scope->currentData().toInt() == Recent     ? tr("Nothing here yet: components you place are listed here.")
                  : m_scope->currentData().toInt() == Favourites ? tr("Nothing here yet: mark a component with the star beside its name.")
                                                                   : tr("Nothing has all of these words. Try fewer, or a word such as “resistor”."));
    } else {
        lines << (m_found->all.size() == 1 ? tr("1 component") : tr("%1 components").arg(m_found->all.size()));
    }
    for (const Libraries::Entry& e : m_libraries.entries()) {
        if (!e.library) {
            continue;
        }
        if (!e.library->problem().isEmpty()) {
            lines << e.library->problem().toHtmlEscaped();
        }
        if (const qsizetype count = e.library->faults().size()) {
            lines << QStringLiteral("<a href=\"%1\">%2</a>").arg(e.id.toString(), tr("%n file(s) in %1 cannot be used", nullptr, static_cast<int>(count)).arg(e.library->name().toHtmlEscaped()));
        }
    }
    m_note->setText(lines.join(QStringLiteral("<br>")));
}

std::optional<FoundPart> PartPicker::current() const {
    const QModelIndex index = m_list->currentIndex();
    return index.isValid() && index.row() < static_cast<int>(m_found->all.size()) ? std::optional(m_found->all[index.row()]) : std::nullopt;
}

// The component that is picked in the list, on the right.
void PartPicker::show() {
    const std::optional<FoundPart> found = current();
    const std::optional<PartKey> key = found ? std::optional(Found::keyOf(*found)) : std::nullopt;
    if (found && !found->value.isEmpty()) {
        m_value->setText(found->value);
    } else if (key != m_shown) {
        m_value->clear();
    }
    if (key == m_shown && (!found || found->part == m_part)) {
        emit changed();
        return;
    }
    m_shown = key;
    m_part = found ? found->part : nullptr;
    m_whole = found ? found->library->whole(*found->part) : WholePart{};
    const LibraryPart& part = m_whole.part;
    m_name->setText(part.name);
    m_description->setText(part.description);
    m_description->setVisible(!part.description.isEmpty());
    {
        const QSignalBlocker quiet(m_star);
        m_star->setChecked(key && m_libraries.isFavourite(*key));
        m_star->setText(m_star->isChecked() ? QStringLiteral("★") : QStringLiteral("☆"));
        m_star->setToolTip(m_star->isChecked() ? tr("Remove from the favourites") : tr("Add to the favourites"));
        m_star->setVisible(found.has_value());
    }
    const bool family = part.family != Quantity::None;
    m_value->setVisible(family);
    m_valueLabel->setVisible(family);
    m_value->setPlaceholderText(family ? tr("such as %1").arg(valueHint(part.family)) : QString());
    {
        const QSignalBlocker quiet(m_footprint);
        m_footprint->clear();
        for (const FootprintChoice& choice : part.footprints) {
            m_footprint->addItem(choice.footprint, choice.footprint);
        }
        m_footprint->setVisible(!part.footprints.isEmpty());
        m_footprintLabel->setVisible(!part.footprints.isEmpty());
        m_footprint->setEnabled(part.footprints.size() > 1);
    }
    m_pictures->symbol = m_whole.symbol;
    m_pictures->footprint = m_whole.footprints.value(m_footprint->currentData().toString());
    drawBody();

    QStringList faults = found ? faultsOf(m_whole) : QStringList();
    if (found && part.built.isEmpty() && !m_electrical) {
        faults << tr("Nobody has built a board with this one yet: compare it with its data sheet first.");
    }
    m_faults->setText(faults.join(u'\n'));
    m_faults->setVisible(!faults.isEmpty());
    QPalette orange = palette();
    orange.setColor(QPalette::WindowText, themeColors(currentTheme()).warning);
    m_faults->setPalette(orange);

    QString facts;
    const auto line = [&](const QString& name, const QString& html) {
        facts += QStringLiteral("<tr><td style=\"padding-right:12px\">%1</td><td>%2</td></tr>").arg(name.toHtmlEscaped(), html);
    };
    if (!part.value.isEmpty()) {
        line(tr("Value"), part.value.toHtmlEscaped());
    }
    if (!part.electrical.kind.isEmpty()) {
        const auto& e = part.electrical;
        line(tr("Kind"), (e.kind + " " + e.series).toHtmlEscaped());
        if (!e.matingNumber.isEmpty()) line(tr("Other half"), QStringLiteral("<a href='other-half'>%1</a>").arg(e.matingNumber.toHtmlEscaped()));
        if (!e.wireSizes.isEmpty()) line(tr("Wire sizes"), e.wireSizes.join(", ").toHtmlEscaped());
        if (e.wiresPerPin > 0) line(tr("Wires per pin"), QString::number(e.wiresPerPin));
        if (!e.terminals.isEmpty()) line(tr("Terminals"), e.terminals.join(", ").toHtmlEscaped());
        if (!e.accessories.isEmpty()) line(tr("Accessories"), e.accessories.join(", ").toHtmlEscaped());
    }
    for (const Field& field : part.fields) {
        line(field.name, field.value.toHtmlEscaped());
    }
    for (const MakerNumber& number : part.numbers.mid(0, 4)) {
        line(number.maker.isEmpty() ? tr("Part number") : number.maker, number.number.toHtmlEscaped());
    }
    if (const QUrl sheet(part.dataSheet); sheet.scheme() == QLatin1String("https") || sheet.scheme() == QLatin1String("http")) {
        line(tr("Data sheet"), QStringLiteral("<a href=\"%1\">%2</a>").arg(sheet.toString(QUrl::FullyEncoded).toHtmlEscaped(), sheet.host().toHtmlEscaped()));
    }
    if (!part.built.isEmpty()) {
        line(tr("Built"), part.built.toHtmlEscaped());
    }
    m_facts->setText(facts.isEmpty() ? QString() : QStringLiteral("<table>%1</table>").arg(facts));
    m_facts->setVisible(!facts.isEmpty());
    emit changed();
}

void PartPicker::drawBody() {
    if (m_drawing.isRunning()) {
        m_drawAgain = true;
        return;
    }
    const QString footprint = m_footprint->currentData().toString();
    const FootprintChoice* choice = m_whole.part.choice(footprint);
    m_pictures->body = {};
    m_pictures->drawing = choice && (choice->package || !choice->model.isEmpty());
    m_pictures->update();
    if (m_pictures->drawing) {
        m_drawing.setFuture(QtConcurrent::run(bodyPicture, m_whole, footprint, std::max(m_pictures->bodySize(), 160)));
    }
}

bool PartPicker::isDrawing() const { return m_pictures->drawing; }

QString PartPicker::missing() const {
    if (!m_shown) {
        return tr("Pick a component.");
    }
    if (m_electrical) return {};
    if (!m_whole.symbol) {
        return tr("This component has no symbol, so it cannot be drawn.");
    }
    const Quantity family = m_whole.part.family;
    if (family != Quantity::None && !electrical::amountOf(m_value->text(), family)) {
        return m_value->text().trimmed().isEmpty() ? tr("Give its %1, such as %2.").arg(nameOf(family), valueHint(family))
                                                   : tr("“%1” is no %2. Write it like %3.").arg(m_value->text().trimmed(), nameOf(family), valueHint(family));
    }
    return {};
}

std::optional<PickedPart> PartPicker::picked() const {
    if (!missing().isEmpty()) {
        return std::nullopt;
    }
    return PickedPart{*m_shown, m_whole, m_whole.part.family == Quantity::None ? QString() : m_value->text().trimmed(), m_footprint->currentData().toString()};
}

bool PartPicker::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_find && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        switch (key->key()) {
        case Qt::Key_Down:
        case Qt::Key_Up:
        case Qt::Key_PageDown:
        case Qt::Key_PageUp:
            QApplication::sendEvent(m_list, event);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (picked()) {
                emit activated();
            } else if (m_value->isVisible()) {
                m_value->setFocus();
            }
            return true;
        default: break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void PartPicker::fail(const QString& text) {
    QMessageBox::warning(this, tr("Libraries"), text);
}

// What can be done with each library.
void PartPicker::fillLibraries() {
    m_menu->clear();
    const auto attempt = [this](const auto& work) {
        try {
            work();
        } catch (const std::exception& e) {
            fail(QString::fromUtf8(e.what()));
        }
    };
    m_menu->addAction(tr("Add Library Folder…"), this, [this, attempt] {
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Folder of Components"));
        if (!folder.isEmpty()) {
            attempt([&] { m_libraries.add(folder, QDir(folder).dirName()); });
        }
    });
    m_menu->addSeparator();
    for (const Libraries::Entry& e : m_libraries.entries()) {
        if (!e.library || e.library->readOnly()) {
            continue;
        }
        const bool own = e.folder == m_libraries.ownFolder();
        const bool gone = !e.library->problem().isEmpty();
        QMenu* menu = m_menu->addMenu(gone ? tr("%1 (not found)").arg(e.library->name()) : e.library->name());
        menu->setToolTipsVisible(true);
        QAction* open = menu->addAction(tr("Open Folder"), this, [folder = e.folder] { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); });
        open->setToolTip(QDir::toNativeSeparators(e.folder));
        open->setEnabled(QFileInfo::exists(e.folder));
        if (own) {
            continue;
        }
        menu->addAction(tr("Locate…"), this, [this, attempt, id = e.id] {
            const QString folder = QFileDialog::getExistingDirectory(this, tr("Where the Library Is Now"));
            if (!folder.isEmpty()) {
                attempt([&] { m_libraries.moveTo(id, folder); });
            }
        });
        menu->addAction(tr("Remove from the List"), this, [this, id = e.id] { m_libraries.remove(id); })->setToolTip(tr("The folder stays as it is"));
    }
}

PartDialog::PartDialog(electrical::SymbolStyle style, QWidget* parent, Libraries& libraries) : QDialog(parent), m_picker(new PartPicker(libraries, this)) {
    setWindowTitle(tr("Place Component"));
    setObjectName(QStringLiteral("PartDialog"));
    resize(920, 600);
    auto* layout = new QVBoxLayout(this);
    m_picker->setStyle(style);
    layout->addWidget(m_picker, 1);
    auto* row = new QHBoxLayout;
    auto* reason = new QLabel(this);
    reason->setObjectName(QStringLiteral("PaneHint"));
    row->addWidget(reason, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton* place = buttons->addButton(tr("Place"), QDialogButtonBox::AcceptRole);
    place->setDefault(true);
    row->addWidget(buttons);
    layout->addLayout(row);
    const auto update = [this, place, reason] {
        reason->setText(m_picker->missing());
        place->setEnabled(reason->text().isEmpty());
    };
    connect(m_picker, &PartPicker::changed, this, update);
    connect(m_picker, &PartPicker::activated, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    m_picker->setFocus();
    update();
}

} // namespace bl::ui
