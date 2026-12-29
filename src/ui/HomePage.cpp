#include "ui/HomePage.h"

#include "assistant/Connection.h"
#include "bl/Version.h"
#include "core/Settings.h"
#include "core/Units.h"
#include "doc/Thumbnail.h"
#include "ui/CommandRegistry.h"
#include "ui/Icons.h"
#include "ui/KeyNames.h"
#include "ui/Theme.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QThreadPool>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <string>
#include <vector>

namespace bl::ui {
namespace {

const QSize kPicture(128, 96);
enum Role { kPath = Qt::UserRole, kPinned };

bool isNative(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("blpart") || suffix == QLatin1String("blasm") || suffix == QLatin1String("bldraw");
}

// As high as its rows: the page scrolls, not the list in it.
class RecentList : public QListWidget {
public:
    using QListWidget::QListWidget;
    void fit() {
        const int across = std::max(1, viewport()->width() / gridSize().width());
        setFixedHeight(std::max(1, (count() + across - 1) / across) * gridSize().height() + 2);
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QListWidget::resizeEvent(event);
        fit();
    }
};

// What the list shows of a file: its picture, or the icon of its kind, and whether it is pinned.
QPixmap tile(const QImage& picture, const QFileInfo& info, bool pinned, double ratio) {
    QPixmap out(kPicture * ratio);
    out.setDevicePixelRatio(ratio);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const bool dark = currentTheme() == ThemeKind::Dark;
    const QString suffix = info.suffix().toLower();
    const QRectF all(QPointF(0, 0), QSizeF(kPicture));
    p.setPen(QPen(dark ? QColor(255, 255, 255, 40) : QColor(31, 58, 90, 40), 1));
    p.setBrush(dark ? QColor(0x2A, 0x32, 0x3C) : QColor(0xEE, 0xF3, 0xF8));
    p.drawRoundedRect(all.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
    const QString kind = suffix == QLatin1String("blasm")    ? QStringLiteral("tree-assembly")
                         : suffix == QLatin1String("bldraw") ? QStringLiteral("tree-drawing")
                                                             : QStringLiteral("tree-part");
    if (picture.isNull()) {
        icon(kind).paint(&p, QRect(44, 28, 40, 40));
    } else {
        const QSizeF size = QSizeF(picture.size()).scaled(all.size() - QSizeF(12, 8), Qt::KeepAspectRatio);
        p.drawImage(QRectF(QPointF((all.width() - size.width()) / 2, (all.height() - size.height()) / 2), size), picture);
        p.setPen(Qt::NoPen); // the picture may be as light as the icon
        p.drawRoundedRect(QRectF(2.5, kPicture.height() - 23.5, 21, 21), 5, 5);
        icon(kind).paint(&p, QRect(5, kPicture.height() - 21, 16, 16));
    }
    if (pinned) {
        icon(QStringLiteral("pin")).paint(&p, QRect(kPicture.width() - 22, 5, 17, 17));
    }
    return out;
}

QFrame* card(const QString& title, QWidget* parent) {
    auto* frame = new QFrame(parent);
    frame->setObjectName(QStringLiteral("HomeCard"));
    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(18, 14, 18, 16);
    layout->setSpacing(8);
    auto* heading = new QLabel(title, frame);
    heading->setObjectName(QStringLiteral("HomeCardTitle"));
    layout->addWidget(heading);
    return frame;
}

} // namespace

HomePage::HomePage(CommandRegistry& registry, QWidget* parent) : QWidget(parent), m_registry(registry) {
    setObjectName(QStringLiteral("HomePage"));

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);

    auto* page = new QWidget(scroll);
    page->setObjectName(QStringLiteral("HomeContent"));
    scroll->setWidget(page);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(48, 36, 48, 36);
    column->setSpacing(18);

    auto* title = new QLabel(QStringLiteral("BrokenLiquid"), page);
    title->setObjectName(QStringLiteral("HomeTitle"));
    auto* subtitle = new QLabel(tr("Free, local, parametric 3D CAD · version %1").arg(QString::fromLatin1(kVersion)), page);
    subtitle->setObjectName(QStringLiteral("HomeSubtitle"));
    column->addWidget(title);
    column->addWidget(subtitle);

    m_firstRun = makeFirstRun();
    column->addWidget(m_firstRun);
    column->addWidget(makeActions());
    m_ai = makeAi();
    column->addWidget(m_ai);

    auto* row = new QHBoxLayout();
    row->setSpacing(18);
    row->addWidget(makeRecent(), 3);
    auto* side = new QVBoxLayout();
    side->setSpacing(18);
    side->addWidget(makeLearn());
    side->addWidget(makeTips());
    side->addStretch(1);
    row->addLayout(side, 2);
    column->addLayout(row, 1);

    refresh();
}

QWidget* HomePage::makeActions() {
    auto* box = new QWidget(this);
    auto* layout = new QHBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    for (const char* id : {"file.new.part", "file.new.assembly", "file.new.drawing", "file.open"}) {
        QAction* action = m_registry.action(QString::fromLatin1(id));
        if (!action) {
            continue;
        }
        auto* button = new QToolButton(box);
        button->setObjectName(QStringLiteral("HomeAction"));
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setIconSize(QSize(40, 40));
        button->setMinimumSize(132, 96);
        layout->addWidget(button);
    }
    m_aiButton = new QToolButton(box);
    m_aiButton->setObjectName(QStringLiteral("HomeAction"));
    m_aiButton->setText(tr("Work with AI"));
    m_aiButton->setToolTip(tr("Say what you want to make, and watch an AI assistant model it here"));
    m_aiButton->setIcon(icon(QStringLiteral("ai")));
    m_aiButton->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    m_aiButton->setIconSize(QSize(40, 40));
    m_aiButton->setMinimumSize(132, 96);
    m_aiButton->setCheckable(true);
    connect(m_aiButton, &QToolButton::clicked, this, [this](bool open) {
        Settings::global().set("home.ai", open);
        showAi();
        if (open && m_aiAsk->isVisibleTo(this)) {
            m_prompt->setFocus();
        }
    });
    layout->addWidget(m_aiButton);
    layout->addStretch(1);
    return box;
}

QWidget* HomePage::makeAi() {
    QFrame* frame = card(tr("Work with AI"), this);
    auto* column = static_cast<QVBoxLayout*>(frame->layout());
    const auto words = [](const QString& text, QWidget* parent) {
        auto* label = new QLabel(text, parent);
        label->setObjectName(QStringLiteral("HomeTips"));
        label->setWordWrap(true);
        return label;
    };

    // With a model: what to make, and off it goes.
    m_aiAsk = new QWidget(frame);
    auto* ask = new QVBoxLayout(m_aiAsk);
    ask->setContentsMargins(0, 0, 0, 0);
    ask->setSpacing(8);
    m_prompt = new QPlainTextEdit(m_aiAsk);
    m_prompt->setObjectName(QStringLiteral("HomePrompt"));
    m_prompt->setAccessibleName(tr("What to make"));
    m_prompt->setPlaceholderText(tr("What should it make? For example: a 60 × 40 mm bracket, 5 mm thick, with two 6 mm holes and rounded corners"));
    m_prompt->setTabChangesFocus(true);
    m_prompt->setFixedHeight(m_prompt->fontMetrics().lineSpacing() * 3 + 18);
    m_prompt->installEventFilter(this);
    ask->addWidget(m_prompt);
    auto* row = new QHBoxLayout();
    m_aiModel = new QLabel(m_aiAsk);
    m_aiModel->setObjectName(QStringLiteral("PaneHint"));
    m_aiModel->setTextFormat(Qt::PlainText);
    m_aiModel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(m_aiModel, 1);
    auto* app = new QPushButton(tr("Connect an AI App…"), m_aiAsk);
    app->setObjectName(QStringLiteral("HomeSecondary"));
    connect(app, &QPushButton::clicked, this, [this] { m_registry.trigger(QStringLiteral("help.assistant")); });
    row->addWidget(app);
    auto* change = new QPushButton(tr("Change Model…"), m_aiAsk);
    change->setObjectName(QStringLiteral("HomeSecondary"));
    connect(change, &QPushButton::clicked, this, &HomePage::aiSetupRequested);
    row->addWidget(change);
    m_send = new QPushButton(tr("Start"), m_aiAsk);
    m_send->setObjectName(QStringLiteral("HomePrimary"));
    m_send->setEnabled(false);
    connect(m_send, &QPushButton::clicked, this, &HomePage::sendPrompt);
    connect(m_prompt, &QPlainTextEdit::textChanged, this, [this] { m_send->setEnabled(!m_prompt->toPlainText().trimmed().isEmpty()); });
    row->addWidget(m_send);
    ask->addLayout(row);
    column->addWidget(m_aiAsk);

    // Without one: the two ways there are.
    m_aiStart = new QWidget(frame);
    auto* start = new QGridLayout(m_aiStart);
    start->setContentsMargins(0, 0, 0, 0);
    start->setHorizontalSpacing(18);
    start->setVerticalSpacing(8);
    start->addWidget(words(tr("Say what you want in your own words, and watch it being modelled here step by step. Every step can be "
                              "undone. BrokenLiquid brings no AI of its own: choose whose to use."), m_aiStart), 0, 0, 1, 2);
    const auto way = [&](int at, const QString& text, const QString& about, const char* name) {
        auto* button = new QPushButton(text, m_aiStart);
        button->setObjectName(QString::fromLatin1(name));
        start->addWidget(words(about, m_aiStart), 1, at, Qt::AlignTop);
        start->addWidget(button, 2, at, Qt::AlignLeft);
        start->setColumnStretch(at, 1);
        return button;
    };
    connect(way(0, tr("Connect an AI App…"), tr("<b>An AI app you already have.</b> If it can use MCP servers, it can work in this "
                                                 "window. You go on writing in that app."), "HomePrimary"),
            &QPushButton::clicked, this, [this] { m_registry.trigger(QStringLiteral("help.assistant")); });
    connect(way(1, tr("Choose a Model…"), tr("<b>A model on this PC or online.</b> Give the address of a model server, with a key if it "
                                              "needs one, and write to it right here."), "HomeSecondary"),
            &QPushButton::clicked, this, &HomePage::aiSetupRequested);
    column->addWidget(m_aiStart);
    return frame;
}

void HomePage::showAi() {
    const bool open = Settings::global().get<bool>("home.ai", false);
    const auto config = assistant::Config::read(Settings::global());
    const bool ready = config.problem().isEmpty();
    m_aiButton->setChecked(open);
    m_ai->setVisible(open);
    m_aiAsk->setVisible(ready);
    m_aiStart->setVisible(!ready);
    if (ready) {
        m_aiModel->setText(tr("%1 · %2").arg(config.model, config.local() ? tr("on this PC") : config.base.host()));
    }
}

void HomePage::askAi(const QString& text) {
    Settings::global().set("home.ai", true);
    showAi();
    if (!text.isEmpty()) {
        m_prompt->setPlainText(text);
    }
}

void HomePage::sendPrompt() {
    const QString text = m_prompt->toPlainText().trimmed();
    if (text.isEmpty()) {
        return;
    }
    m_prompt->clear();
    emit aiPrompt(text);
}

// Enter sends, Shift+Enter begins a new line, as in the Assistant panel.
bool HomePage::eventFilter(QObject* target, QEvent* event) {
    if (target == m_prompt && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !key->modifiers().testFlag(Qt::ShiftModifier)) {
            sendPrompt();
            return true;
        }
    }
    return QWidget::eventFilter(target, event);
}

QWidget* HomePage::makeRecent() {
    QFrame* frame = card(tr("Recent"), this);
    m_recent = new RecentList(frame);
    m_recent->setObjectName(QStringLiteral("HomeRecent"));
    m_recent->setViewMode(QListView::IconMode);
    m_recent->setMovement(QListView::Static);
    m_recent->setResizeMode(QListView::Adjust);
    m_recent->setUniformItemSizes(true);
    m_recent->setWordWrap(true);
    m_recent->setTextElideMode(Qt::ElideMiddle);
    m_recent->setIconSize(kPicture);
    m_recent->setGridSize(QSize(kPicture.width() + 22, kPicture.height() + 46));
    m_recent->setFrameShape(QFrame::NoFrame);
    m_recent->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_recent->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_recent->setContextMenuPolicy(Qt::CustomContextMenu);
    m_recent->setAccessibleName(tr("Recent files"));
    // One click, or Enter; not itemActivated, which a double click would send after its first click.
    connect(m_recent, &QListWidget::itemClicked, this, [this](const QListWidgetItem* item) { emit openRecentRequested(item->data(kPath).toString()); });
    connect(new QShortcut(QKeySequence(Qt::Key_Return), m_recent, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this, [this] {
        if (const QListWidgetItem* item = m_recent->currentItem()) {
            emit openRecentRequested(item->data(kPath).toString());
        }
    });
    connect(m_recent, &QListWidget::customContextMenuRequested, this, &HomePage::showRecentMenu);
    frame->layout()->addWidget(m_recent);
    m_noRecent = new QLabel(tr("Files you open appear here. Drop a part, a drawing or a STEP file anywhere on the window to open it."), frame);
    m_noRecent->setWordWrap(true);
    m_noRecent->setObjectName(QStringLiteral("PaneHint"));
    m_noRecent->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    frame->layout()->addWidget(m_noRecent);
    static_cast<QVBoxLayout*>(frame->layout())->addStretch(1); // the cards beside it may be taller
    return frame;
}

void HomePage::showRecentMenu(const QPoint& pos) {
    const QListWidgetItem* item = m_recent->itemAt(pos);
    if (!item) {
        return;
    }
    const QString path = item->data(kPath).toString();
    const bool pinned = item->data(kPinned).toBool();
    QMenu menu(this);
    connect(menu.addAction(icon(QStringLiteral("open")), tr("Open")), &QAction::triggered, this, [this, path] { emit openRecentRequested(path); });
    connect(menu.addAction(icon(QStringLiteral("pin")), pinned ? tr("Unpin") : tr("Pin to the list")), &QAction::triggered, this, [this, path, pinned] {
        auto files = Settings::global().get<std::vector<std::string>>("files.pinned", {});
        std::erase(files, path.toStdString());
        if (!pinned) {
            files.push_back(path.toStdString());
        }
        Settings::global().set("files.pinned", files);
        refresh();
    });
    connect(menu.addAction(icon(QStringLiteral("tree-folder")), tr("Open Folder")), &QAction::triggered, this,
            [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath())); });
    menu.addSeparator();
    connect(menu.addAction(tr("Remove from the list")), &QAction::triggered, this, [this, path] {
        for (const char* list : {"files.recent", "files.pinned"}) {
            auto files = Settings::global().get<std::vector<std::string>>(list, {});
            std::erase(files, path.toStdString());
            Settings::global().set(list, files);
        }
        refresh();
    });
    menu.exec(m_recent->viewport()->mapToGlobal(pos));
}

QWidget* HomePage::makeLearn() {
    QFrame* frame = card(tr("Learn"), this);
    m_learn = new QVBoxLayout();
    m_learn->setSpacing(2);
    static_cast<QVBoxLayout*>(frame->layout())->addLayout(m_learn);
    return frame;
}

QWidget* HomePage::makeTips() {
    QFrame* tips = card(tr("Getting around"), this);
    auto* text = new QLabel(tips);
    text->setObjectName(QStringLiteral("HomeTips"));
    text->setWordWrap(true);
    text->setTextFormat(Qt::RichText);
#ifdef Q_OS_MACOS // with a trackpad, or with a mouse of three buttons
    const QString view = tr("<tr><td><b>Two fingers, or middle drag</b></td><td>&nbsp; turn</td></tr>"
                            "<tr><td><b>The same with Cmd</b></td><td>&nbsp; move</td></tr>"
                            "<tr><td><b>Pinch, or wheel</b></td><td>&nbsp; zoom at the pointer</td></tr>");
#else
    const QString view = tr("<tr><td><b>Middle drag</b></td><td>&nbsp; turn</td></tr>"
                            "<tr><td><b>Ctrl + middle drag</b></td><td>&nbsp; move</td></tr>"
                            "<tr><td><b>Wheel</b></td><td>&nbsp; zoom at the pointer</td></tr>");
#endif
    text->setText(QStringLiteral("<table cellspacing='3'>") + view +
                  keyNames(tr(
                     "<tr><td><b>F</b></td><td>&nbsp; zoom to fit</td></tr>"
                     "<tr><td><b>S</b></td><td>&nbsp; the commands you need most</td></tr>"
                     "<tr><td><b>Space</b></td><td>&nbsp; view directions</td></tr>"
                     "<tr><td><b>Ctrl+K</b></td><td>&nbsp; search commands</td></tr>"
                     "<tr><td><b>Enter / Esc</b></td><td>&nbsp; OK / Cancel a command</td></tr>")) +
                  QStringLiteral("</table>"));
    tips->layout()->addWidget(text);
    static_cast<QVBoxLayout*>(tips->layout())->addStretch(1);
    return tips;
}

QWidget* HomePage::makeFirstRun() {
    QFrame* frame = card(tr("Welcome! Set up a few things first"), this);
    frame->setObjectName(QStringLiteral("HomeCardAccent"));
    auto* form = new QFormLayout();
    auto* units = new QComboBox(frame);
    for (UnitSystem s : {UnitSystem::Millimetre, UnitSystem::Centimetre, UnitSystem::Metre, UnitSystem::Inch}) {
        units->addItem(QStringLiteral("%1 (%2)").arg(QString::fromLatin1(units::systemName(s)),
                                                     QString::fromLatin1(units::systemDescription(s))),
                       QString::fromLatin1(units::systemName(s)));
    }
    auto* standard = new QComboBox(frame);
    standard->addItems({QStringLiteral("ISO"), QStringLiteral("ANSI")});
    standard->setToolTip(tr("How new drawings are laid out: A sizes and first angle, or letter sizes and third angle"));
    auto* theme = new QComboBox(frame);
    theme->addItem(tr("Light"), QStringLiteral("light"));
    theme->addItem(tr("Dark"), QStringLiteral("dark"));
    form->addRow(tr("Units for new parts"), units);
    form->addRow(tr("Drafting standard"), standard);
    form->addRow(tr("Theme"), theme);
    static_cast<QVBoxLayout*>(frame->layout())->addLayout(form);

    auto* updates = new QCheckBox(tr("Look for a new version once a day"), frame);
    updates->setToolTip(tr("Asks GitHub for the number of the latest version. Nothing about you or your work is sent."));
    form->addRow(QString(), updates);

    auto* done = new QPushButton(tr("Get started"), frame);
    done->setObjectName(QStringLiteral("HomePrimary"));
    done->setDefault(true);
    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(done);
    static_cast<QVBoxLayout*>(frame->layout())->addLayout(buttons);

    m_units = units;
    m_standard = standard;
    m_theme = theme;
    m_updates = updates;
    showChoices();

    connect(done, &QPushButton::clicked, this, [this] {
        Settings& s = Settings::global();
        s.set("units.default", m_units->currentData().toString().toStdString());
        s.set("drawing.standard", m_standard->currentText().toStdString());
        s.set("ui.theme", m_theme->currentData().toString().toStdString());
        s.set("updates.check", m_updates->isChecked());
        s.set("app.firstRunDone", true);
        s.save();
        m_firstRun->hide();
        emit settingsChanged();
    });
    return frame;
}

void HomePage::showChoices() {
    const Settings& s = Settings::global();
    const auto show = [](QComboBox* box, int index) { box->setCurrentIndex(std::max(index, 0)); };
    show(m_units, m_units->findData(QString::fromStdString(s.get<std::string>("units.default", "mm"))));
    show(m_standard, m_standard->findText(QString::fromStdString(s.get<std::string>("drawing.standard", "ISO"))));
    show(m_theme, m_theme->findData(QString::fromStdString(s.get<std::string>("ui.theme", "light"))));
    m_updates->setChecked(s.get<bool>("updates.check", false));
}

void HomePage::settingsWereChanged() {
    showChoices();
    refresh();
}

void HomePage::refresh() {
    m_firstRun->setVisible(!Settings::global().get<bool>("app.firstRunDone", false));
    showAi();

    // Pinned files first, then the others.
    const auto pinned = Settings::global().get<std::vector<std::string>>("files.pinned", {});
    std::vector<std::string> files = pinned;
    for (const std::string& file : Settings::global().get<std::vector<std::string>>("files.recent", {})) {
        if (std::find(files.begin(), files.end(), file) == files.end()) {
            files.push_back(file);
        }
    }
    m_recent->clear();
    for (size_t i = 0; i < files.size(); ++i) {
        const QString path = QString::fromStdString(files[i]);
        const QFileInfo info(path);
        auto* item = new QListWidgetItem(info.completeBaseName(), m_recent);
        item->setData(kPath, path);
        item->setData(kPinned, i < pinned.size());
        item->setToolTip(QDir::toNativeSeparators(path));
        item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        item->setIcon(QIcon(tile(QImage(), info, i < pinned.size(), devicePixelRatioF())));
    }
    static_cast<RecentList*>(m_recent)->fit();
    m_recent->setVisible(!files.empty());
    m_noRecent->setVisible(files.empty());
    loadPictures();

    while (QLayoutItem* item = m_learn->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const auto learnt = Settings::global().get<std::vector<std::string>>("learn.done", {});
    for (const char* id : {"learn.part", "learn.assembly", "learn.drawing", "help.basics", "help.keys"}) {
        QAction* action = m_registry.action(QString::fromLatin1(id));
        if (!action) {
            continue;
        }
        auto* button = new QToolButton(this);
        button->setObjectName(QStringLiteral("HomeLearn"));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setIconSize(QSize(20, 20));
        button->setAutoRaise(true);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setDefaultAction(action);
        if (std::find(learnt.begin(), learnt.end(), id) != learnt.end()) {
            button->setIcon(icon(QStringLiteral("done")));
        }
        m_learn->addWidget(button);
    }
}

// Reads the pictures in the files without holding up the window: a drive may be slow or gone.
void HomePage::loadPictures() {
    const int run = ++m_pictureRun;
    for (int i = 0; i < m_recent->count(); ++i) {
        const QString path = m_recent->item(i)->data(kPath).toString();
        QThreadPool::globalInstance()->start([home = QPointer<HomePage>(this), run, i, path] {
            const bool there = QFileInfo::exists(path);
            const QImage picture = there && isNative(path) ? doc::thumbnailIn(path) : QImage();
            QMetaObject::invokeMethod(qApp, [home, run, i, path, there, picture] {
                if (!home || home->m_pictureRun != run) {
                    return;
                }
                QListWidgetItem* item = home->m_recent->item(i);
                if (!there) {
                    item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
                    item->setToolTip(tr("%1 is not there any more.").arg(QDir::toNativeSeparators(path)));
                } else if (!picture.isNull()) {
                    item->setIcon(QIcon(tile(picture, QFileInfo(path), item->data(kPinned).toBool(), home->devicePixelRatioF())));
                }
            });
        });
    }
}

} // namespace bl::ui
