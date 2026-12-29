#include "ui/OptionsDialog.h"

#include "core/Settings.h"
#include "render/Navigation.h"
#include "ui/KeyboardPage.h"
#include "ui/Controller.h"
#include "ui/AssistantOptions.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <string>
#include <vector>

namespace bl::ui {
namespace {

constexpr UnitSystem kSystems[] = {UnitSystem::Millimetre, UnitSystem::Centimetre, UnitSystem::Metre, UnitSystem::Inch};

QComboBox* unitCombo(QWidget* parent) {
    auto* combo = new QComboBox(parent);
    for (UnitSystem s : kSystems) {
        combo->addItem(QStringLiteral("%1 (%2)").arg(QString::fromLatin1(units::systemName(s)),
                                                     QString::fromLatin1(units::systemDescription(s))),
                       static_cast<int>(s));
    }
    return combo;
}

void selectUnit(QComboBox* combo, UnitSystem s) { combo->setCurrentIndex(combo->findData(static_cast<int>(s))); }

// A list of page names on the left, the pages on the right.
struct PagedWidget {
    QWidget* widget;
    QListWidget* list;
    QStackedWidget* stack;

    explicit PagedWidget(QWidget* parent)
        : widget(new QWidget(parent)), list(new QListWidget(widget)), stack(new QStackedWidget(widget)) {
        auto* layout = new QHBoxLayout(widget);
        list->setFixedWidth(170);
        list->setObjectName(QStringLiteral("OptionsPages"));
        layout->addWidget(list);
        layout->addWidget(stack, 1);
        QObject::connect(list, &QListWidget::currentRowChanged, stack, &QStackedWidget::setCurrentIndex);
    }

    QFormLayout* addPage(const QString& name, const QString& intro = {}) {
        auto* page = new QWidget(stack);
        auto* column = new QVBoxLayout(page);
        auto* title = new QLabel(QStringLiteral("<b>%1</b>").arg(name.toHtmlEscaped()), page);
        column->addWidget(title);
        if (!intro.isEmpty()) {
            auto* text = new QLabel(intro, page);
            text->setWordWrap(true);
            text->setObjectName(QStringLiteral("PaneHint"));
            column->addWidget(text);
        }
        auto* form = new QFormLayout();
        column->addLayout(form);
        column->addStretch(1);
        stack->addWidget(page);
        list->addItem(name);
        return form;
    }

    void addPage(const QString& name, const QString& intro, QWidget* content) { // that fills the page
        QFormLayout* form = addPage(name, intro);
        form->deleteLater();
        auto* column = static_cast<QVBoxLayout*>(stack->widget(stack->count() - 1)->layout());
        while (column->count() > (intro.isEmpty() ? 1 : 2)) {
            column->takeAt(column->count() - 1);
        }
        column->addWidget(content, 1);
    }
};

} // namespace

OptionsDialog::OptionsDialog(CommandRegistry& registry, const Units* document, const QString& documentTitle, QWidget* parent)
    : QDialog(parent), m_registry(registry), m_tabs(new QTabWidget(this)) {
    setWindowTitle(tr("Options"));
    setObjectName(QStringLiteral("OptionsDialog"));
    resize(720, 460);

    m_tabs->addTab(makeAppSettings(), tr("Application"));
    if (document) {
        m_initialUnits = *document;
        m_tabs->addTab(makeDocumentSettings(*document), tr("Document: %1").arg(documentTitle));
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton* reset = buttons->addButton(tr("Reset"), QDialogButtonBox::ResetRole);
    auto* resets = new QMenu(reset);
    connect(resets->addAction(tr("This page")), &QAction::triggered, this, &OptionsDialog::resetPage);
    connect(resets->addAction(tr("All application settings…")), &QAction::triggered, this, &OptionsDialog::resetAll);
    reset->setMenu(resets);
    reset->setToolTip(tr("Put application settings back to their defaults"));
    connect(buttons, &QDialogButtonBox::accepted, this, &OptionsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &OptionsDialog::reject);
    connect(m_tabs, &QTabWidget::currentChanged, reset, [reset](int tab) { reset->setEnabled(tab == 0); });

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs, 1);
    layout->addWidget(buttons);
    loadAll(Settings::global());
}

QWidget* OptionsDialog::makeAppSettings() {
    PagedWidget paged(m_tabs);

    QFormLayout* general = paged.addPage(tr("General"));
    m_theme = new QComboBox(paged.widget);
    m_theme->addItem(tr("Light"), QStringLiteral("light"));
    m_theme->addItem(tr("Dark"), QStringLiteral("dark"));
    general->addRow(tr("Theme"), m_theme);
    m_scale = new QComboBox(paged.widget);
    for (const int percent : {100, 110, 125, 150, 175, 200}) {
        m_scale->addItem(percent == 100 ? tr("100% (as Windows has it)") : tr("%1%").arg(percent), percent);
    }
    m_scale->setToolTip(tr("Larger text and buttons, from the next start of BrokenLiquid"));
    general->addRow(tr("Size of text and buttons"), m_scale);
    m_splash = new QCheckBox(tr("Show the splash screen at start-up"), paged.widget);
    general->addRow(QString(), m_splash);
    m_updates = new QCheckBox(tr("Look for a new version once a day"), paged.widget);
    m_updates->setToolTip(tr("Asks GitHub for the number of the latest version. Nothing about you or your work is sent."));
    general->addRow(QString(), m_updates);
    m_boards = new QCheckBox(tr("Offer circuit boards (preview)"), paged.widget);
    m_boards->setToolTip(tr("Adds New Circuit Board. It is not finished: files made now may not open in later versions."));
    general->addRow(QString(), m_boards);
    m_electrical = new QCheckBox(tr("Offer electrical work (preview)"), paged.widget);
    m_electrical->setToolTip(tr("Adds the Electrical tab, New Wiring Project and electrical standard parts. "
                                "It is not finished: files made now may not open in later versions."));
    general->addRow(QString(), m_electrical);

    QFormLayout* view = paged.addPage(tr("View"));
    m_navigation = new QComboBox(paged.widget);
    for (const render::NavigationScheme scheme : render::navigationSchemes()) {
        m_navigation->addItem(render::schemeLabel(scheme), QString::fromLatin1(render::schemeKey(scheme)));
    }
    m_navigation->setToolTip(tr("Which mouse buttons turn, move and zoom the 3D view. Help > Keyboard and Mouse lists them."));
    view->addRow(tr("Turn, move and zoom with"), m_navigation);
    m_reverseZoom = new QCheckBox(tr("Reverse mouse wheel zoom direction"), paged.widget);
    view->addRow(QString(), m_reverseZoom);
    m_contextToolbar = new QCheckBox(tr("Show commands beside the pointer when something is selected"), paged.widget);
    view->addRow(QString(), m_contextToolbar);
    m_colorBlind = new QCheckBox(tr("Colours for colour-blind people in sketches and interference"), paged.widget);
    view->addRow(QString(), m_colorBlind);

    m_keyboard = new KeyboardPage(m_registry, paged.widget);
    paged.addPage(tr("Keyboard"), tr("Pick a command, then press the keys it should have."), m_keyboard);

    QFormLayout* units = paged.addPage(tr("Default Units"), tr("Used for new documents. Each document keeps its own "
                                                                "units on the Document tab."));
    m_defaultUnits = unitCombo(paged.widget);
    m_defaultDecimals = new QSpinBox(paged.widget);
    m_defaultDecimals->setRange(0, 8);
    units->addRow(tr("Unit system"), m_defaultUnits);
    units->addRow(tr("Decimal places"), m_defaultDecimals);

    QFormLayout* files = paged.addPage(tr("Files"));
    m_recentMax = new QSpinBox(paged.widget);
    m_recentMax->setRange(0, 30);
    files->addRow(tr("Recent files to remember"), m_recentMax);
    auto* clear = new QPushButton(tr("Clear recent files"), paged.widget);
    connect(clear, &QPushButton::clicked, this, [clear] {
        Settings::global().set("files.recent", std::vector<std::string>{});
        clear->setEnabled(false);
    });
    files->addRow(QString(), clear);
    m_autosaveMinutes = new QSpinBox(paged.widget);
    m_autosaveMinutes->setRange(0, 120);
    m_autosaveMinutes->setSuffix(tr(" min"));
    m_autosaveMinutes->setSpecialValueText(tr("Off"));
    m_autosaveMinutes->setToolTip(tr("Unsaved changes are kept this often, so they can be recovered after a crash."));
    files->addRow(tr("Autosave every"), m_autosaveMinutes);

    QFormLayout* exporting = paged.addPage(tr("Export"), tr("Used by File > Export for STL, OBJ, glTF and 3MF files. "
                                                              "STEP, IGES and BREP files keep the exact geometry."));
    m_meshQuality = new QComboBox(paged.widget);
    m_meshQuality->addItem(tr("Coarse (small files)"), QStringLiteral("coarse"));
    m_meshQuality->addItem(tr("Normal"), QStringLiteral("normal"));
    m_meshQuality->addItem(tr("Fine (smooth curves)"), QStringLiteral("fine"));
    exporting->addRow(tr("Mesh quality"), m_meshQuality);
    m_meshTolerance = new QDoubleSpinBox(paged.widget);
    m_meshTolerance->setRange(0.0, 100.0);
    m_meshTolerance->setDecimals(4);
    m_meshTolerance->setSingleStep(0.01);
    m_meshTolerance->setSuffix(tr(" mm"));
    m_meshTolerance->setSpecialValueText(tr("As the quality has it"));
    m_meshTolerance->setToolTip(tr("How far the triangles may be from the shape. The quality goes with the size of the part: "
                                   "on a large one that is more than on a small one."));
    exporting->addRow(tr("Largest deviation"), m_meshTolerance);
    m_stlFormat = new QComboBox(paged.widget);
    m_stlFormat->addItem(tr("Binary"), false);
    m_stlFormat->addItem(tr("Text (ASCII)"), true);
    exporting->addRow(tr("STL files"), m_stlFormat);

    m_controller = new ControllerPage(paged.widget);
    paged.addPage(tr("3D Mouse"), tr("Control the active view with a six-axis device."), m_controller);
    m_assistant = new AssistantOptions(paged.widget);
    paged.addPage(tr("Assistant"), tr("Choose your server. Test requests its model list."), m_assistant);

    m_pages = paged.list;
    paged.list->setCurrentRow(0);
    return paged.widget;
}

QWidget* OptionsDialog::makeDocumentSettings(const Units& u) {
    PagedWidget paged(m_tabs);
    QFormLayout* page = paged.addPage(tr("Units"), tr("Changing units only changes how values are shown and "
                                                      "typed; the model keeps its size. Undo with Ctrl+Z."));
    m_docUnits = unitCombo(paged.widget);
    selectUnit(m_docUnits, u.system);
    m_docDecimals = new QSpinBox(paged.widget);
    m_docDecimals->setRange(0, 8);
    m_docDecimals->setValue(u.decimals);
    m_docAngleDecimals = new QSpinBox(paged.widget);
    m_docAngleDecimals->setRange(0, 6);
    m_docAngleDecimals->setValue(u.angleDecimals);
    page->addRow(tr("Unit system"), m_docUnits);
    page->addRow(tr("Length decimals"), m_docDecimals);
    page->addRow(tr("Angle decimals"), m_docAngleDecimals);
    paged.list->setCurrentRow(0);
    return paged.widget;
}

void OptionsDialog::showDocumentSettings() {
    if (m_tabs->count() > 1) {
        m_tabs->setCurrentIndex(1);
    }
}

void OptionsDialog::showKeyboard() {
    m_tabs->setCurrentIndex(0);
    m_pages->setCurrentRow(Keyboard);
}

void OptionsDialog::showAssistant() {
    m_tabs->setCurrentIndex(0);
    m_pages->setCurrentRow(Assistant);
}

void OptionsDialog::loadAll(const Settings& settings) {
    for (const Page page : {General, View, DefaultUnits, Files, Export, Controller, Assistant}) {
        load(settings, page);
    }
}

void OptionsDialog::load(const Settings& s, Page page) {
    switch (page) {
    case Controller: m_controller->load(sixaxis::Options::read(s)); break;
    case Assistant: m_assistant->load(s); break;
    case General:
        m_theme->setCurrentIndex(m_theme->findData(QString::fromStdString(s.get<std::string>("ui.theme", "light"))));
        m_scale->setCurrentIndex(std::max(0, m_scale->findData(s.get<int>("ui.scale", 100))));
        m_splash->setChecked(s.get<bool>("app.showSplash", true));
        m_updates->setChecked(s.get<bool>("updates.check", false));
        m_boards->setChecked(s.get<bool>("ui.previewBoards", false));
        m_electrical->setChecked(s.get<bool>("ui.previewElectrical", false));
        break;
    case View:
        m_navigation->setCurrentIndex(std::max(0, m_navigation->findData(QString::fromStdString(s.get<std::string>("view.mouse.navigation", "middle")))));
        m_reverseZoom->setChecked(s.get<bool>("view.mouse.reverseZoom", false));
        m_contextToolbar->setChecked(s.get<bool>("ui.contextToolbar", true));
        m_colorBlind->setChecked(s.get<bool>("ui.colorBlind", false));
        break;
    case Keyboard: break; // it shows what the commands have
    case DefaultUnits: {
        const auto system = units::systemFromName(s.get<std::string>("units.default", "mm"));
        selectUnit(m_defaultUnits, system.value_or(UnitSystem::Millimetre));
        m_defaultDecimals->setValue(s.get<int>("units.decimals", 2));
        break;
    }
    case Files:
        m_recentMax->setValue(s.get<int>("files.recentMax", 10));
        m_autosaveMinutes->setValue(s.get<int>("files.autosaveMinutes", 5));
        break;
    case Export: {
        const int quality = m_meshQuality->findData(QString::fromStdString(s.get<std::string>("export.meshQuality", "normal")));
        m_meshQuality->setCurrentIndex(quality < 0 ? 1 : quality);
        m_meshTolerance->setValue(s.get<double>("export.meshTolerance", 0.0));
        m_stlFormat->setCurrentIndex(s.get<bool>("export.stlAscii", false) ? 1 : 0);
        break;
    }
    }
}

void OptionsDialog::resetPage() {
    const auto page = static_cast<Page>(m_pages->currentRow());
    if (page == Keyboard) {
        m_keyboard->resetAll();
    } else {
        load(Settings(), page);
    }
}

void OptionsDialog::resetAll() {
    if (QMessageBox::question(this, tr("Reset options"),
                              tr("Put all application settings and keys back to their defaults? Recent files and window "
                                 "layout are cleared too.")) != QMessageBox::Yes) {
        return;
    }
    Settings::global().reset();
    Settings::global().set("app.firstRunDone", true);
    loadAll(Settings::global());
    m_keyboard->resetAll();
    m_keyboard->apply();
}

void OptionsDialog::accept() {
    Settings& s = Settings::global();
    if (!m_assistant->save(s)) return;
    s.set("ui.theme", m_theme->currentData().toString().toStdString());
    s.set("ui.scale", m_scale->currentData().toInt());
    s.set("app.showSplash", m_splash->isChecked());
    s.set("updates.check", m_updates->isChecked());
    s.set("ui.previewBoards", m_boards->isChecked());
    s.set("ui.previewElectrical", m_electrical->isChecked());
    m_controller->options().write(s);
    s.set("view.mouse.navigation", m_navigation->currentData().toString().toStdString());
    s.set("view.mouse.reverseZoom", m_reverseZoom->isChecked());
    s.set("ui.contextToolbar", m_contextToolbar->isChecked());
    s.set("ui.colorBlind", m_colorBlind->isChecked());
    m_keyboard->apply();
    s.set("units.default",
          std::string(units::systemName(static_cast<UnitSystem>(m_defaultUnits->currentData().toInt()))));
    s.set("units.decimals", m_defaultDecimals->value());
    s.set("files.recentMax", m_recentMax->value());
    s.set("files.autosaveMinutes", m_autosaveMinutes->value());
    s.set("export.meshQuality", m_meshQuality->currentData().toString().toStdString());
    s.set("export.meshTolerance", m_meshTolerance->value());
    s.set("export.stlAscii", m_stlFormat->currentData().toBool());
    s.save();

    if (m_initialUnits && m_docUnits) {
        Units u = *m_initialUnits;
        u.system = static_cast<UnitSystem>(m_docUnits->currentData().toInt());
        u.decimals = m_docDecimals->value();
        u.angleDecimals = m_docAngleDecimals->value();
        if (!(u == *m_initialUnits)) {
            m_changedUnits = u;
        }
    }
    QDialog::accept();
}

} // namespace bl::ui
