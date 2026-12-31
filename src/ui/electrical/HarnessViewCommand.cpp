#include "ui/electrical/HarnessViewCommand.h"

#include "doc/Route.h"
#include "route/Path.h"
#include "ui/DrawingCommands.h"
#include "ui/PropertyPanel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>

namespace bl::ui {
namespace {
class HarnessViewCommand final : public SheetCommand {
public:
    HarnessViewCommand(CommandHost& host, QStringList parts, QUuid edit)
        : SheetCommand(host), m_files(std::move(parts)), m_edit(edit) {}
    QString id() const override { return QStringLiteral("drawing.harness"); }
    QString title() const override { return tr("Harness View (Preview)"); }
    QString iconName() const override { return QStringLiteral("pipe"); }
    void begin() override {
        if (auto* existing = committed().view(m_edit)) {
            m_view = *existing; // with its layout: opening the panel turns no branch
            m_files = {existing->file};
        }
        m_view.kind = drawing::ViewKind::Harness;
        m_placing = m_view.id;
        if (m_edit.isNull())
            m_view.at = drawing::formatOf(document().model(), committed()).area.middle();
        auto* source = m_host.panel().addGroup(tr("Harness"));
        m_parts = source->addChoice(tr("Part"), {});
        for (auto& file : m_files)
            m_parts->addItem(QFileInfo(file).fileName(), file);
        auto* browse = new QPushButton(tr("Browse…"));
        source->addRow({}, browse);
        connect(browse, &QPushButton::clicked, this, [this] {
            const auto path =
                QFileDialog::getOpenFileName(&m_host.panel(), tr("Harness part"), {}, tr("Parts (*.blpart)"));
            if (path.isEmpty())
                return;
            const QSignalBlocker quiet(m_parts);
            m_parts->addItem(QFileInfo(path).fileName(), path);
            m_parts->setCurrentIndex(m_parts->count() - 1);
            load();
        });
        m_routes = source->addChoice(tr("Route"), {});
        auto* group = m_host.panel().addGroup(tr("Layout"));
        m_style = group->addChoice(tr("Style"), {tr("Compact diagram"), tr("True lengths")});
        m_scale = group->addChoice(tr("Scale"), {tr("Sheet scale"), "1:1", "1:2", "1:5", "1:10", "2:1"});
        m_scale->setEditable(true);
        m_trunk = group->addChoice(tr("Trunk"), {});
        m_direction = group->addChoice(tr("Direction"), {tr("Right"), tr("Up"), tr("Left"), tr("Down")});
        m_reverse = group->addCheck(tr("Start at other end"), false);
        m_single = group->addCheck(tr("Single lines"), false);
        if (!m_edit.isNull()) {
            m_style->setCurrentIndex(m_view.harness.compact ? 0 : 1);
            m_reverse->setChecked(m_view.harness.reverse);
            m_single->setChecked(m_view.harness.single);
            m_direction->setCurrentIndex(m_view.turns);
            if (m_view.scale)
                m_scale->setEditText(drawing::scaleText(*m_view.scale));
        }
        connect(m_parts, &QComboBox::currentIndexChanged, this, [this] { load(); });
        connect(m_routes, &QComboBox::currentIndexChanged, this, [this] { choose(); });
        for (auto* combo : {m_style, m_direction, m_trunk, m_scale})
            connect(combo, &QComboBox::currentTextChanged, this, [this] { show(true); });
        connect(m_reverse, &QCheckBox::toggled, this, [this] { show(true); });
        connect(m_single, &QCheckBox::toggled, this, [this] { show(); });
        if (m_files.empty())
            QTimer::singleShot(0, browse, &QPushButton::click);
        else
            load();
    }
    void sheetMoved(const SheetHit& hit) override {
        if (!m_edit.isNull())
            return;
        m_view.at = hit.at;
        if (m_valid)
            show();
    }
    void sheetClicked(const SheetHit& hit) override {
        sheetMoved(hit);
        if (m_valid)
            emit finishRequested();
    }
    bool accept() override {
        if (!m_valid)
            return false;
        document().cancelPreview();
        auto index = document().sheetIndex();
        bool failed = false;
        bool accepted = document().transact(
            tr("Harness View"),
            [&](drawing::DrawingModel& model) {
                place(model, model.sheets[index]);
                return true;
            },
            [&](const drawing::DrawingModel& m) {
                auto* view = m.sheets[index].view(m_view.id);
                if (view->projection)
                    return true;
                m_host.panel().setMessage(view->message);
                failed = true;
                return false;
            });
        return accepted || (!m_edit.isNull() && !failed);
    }

private:
    void load() {
        auto path = m_parts->currentData().toString();
        const bool another = path != m_view.file;
        if (another) {
            m_view.configuration.clear();
            m_view.fileId = {};
        }
        m_view.file = path;
        auto& entry = document().cache().get(m_view.file, m_view.configuration);
        m_view.part = entry.assembly ? nullptr : entry.part;
        const QSignalBlocker quiet(m_routes);
        m_routes->clear();
        if (m_view.part)
            for (const auto& f : m_view.part->features)
                if (f.routed)
                    m_routes->addItem(f.name, f.id);
        int selected = m_routes->findData(m_view.harness.feature);
        if (selected >= 0)
            m_routes->setCurrentIndex(selected);
        choose(another);
    }
    void choose(bool afresh = true) {
        m_view.harness.feature = m_routes->currentData().toUuid();
        const QSignalBlocker quiet(m_trunk);
        m_trunk->clear();
        auto* f = m_view.part ? m_view.part->feature(m_view.harness.feature) : nullptr;
        if (f && f->routed)
            for (auto& s : f->route->segments) {
                auto path = f->routed->paths.value(s.id);
                m_trunk->addItem(tr("S%1   %2 mm").arg(m_trunk->count() + 1).arg(path->length, 0, 'f', 1),
                                 s.id);
            }
        int selected = m_trunk->findData(m_view.harness.trunk);
        if (selected >= 0)
            m_trunk->setCurrentIndex(selected);
        show(afresh);
    }
    void place(drawing::DrawingModel& model, drawing::Sheet& sheet) {
        if (auto* existing = sheet.view(m_edit))
            *existing = m_view;
        else
            drawing::addView(model, sheet, m_view);
    }
    // The layout stays while the view only moves on the sheet.
    void show(bool afresh = false) {
        m_valid = false;
        if (afresh) {
            m_view.picture.reset();
            m_view.projection.reset();
        }
        auto& panel = m_host.panel();
        if (m_trunk->currentIndex() < 0) {
            document().cancelPreview();
            panel.setMessage(tr("Choose a saved part with a built route."));
            return;
        }
        auto& options = m_view.harness;
        options.trunk = m_trunk->currentData().toUuid();
        options.reverse = m_reverse->isChecked();
        options.single = m_single->isChecked();
        options.compact = m_style->currentIndex() == 0;
        m_view.turns = m_direction->currentIndex();
        m_view.scale.reset();
        if (m_scale->currentText() != m_scale->itemText(0)) {
            m_view.scale = drawing::scaleFrom(m_scale->currentText());
            if (!m_view.scale) {
                document().cancelPreview();
                panel.setMessage(tr("Enter a scale such as 1:2."));
                return;
            }
        }
        preview([&](drawing::DrawingModel& model, drawing::Sheet& sheet) { place(model, sheet); });
        auto* v = document().sheet().view(m_view.id);
        m_valid = v && v->projection;
        if (m_valid) {
            m_view.picture = v->picture;
            m_view.projection = v->projection;
        }
        panel.setMessage(m_valid ? (m_edit.isNull() ? tr("Click the sheet to place the harness.")
                                                    : tr("Check the updated layout."))
                         : v     ? v->message
                                 : tr("Check the route."));
    }
    drawing::View m_view;
    QStringList m_files;
    QUuid m_edit;
    QComboBox *m_parts = nullptr, *m_routes = nullptr, *m_style = nullptr, *m_trunk = nullptr,
              *m_direction = nullptr, *m_scale = nullptr;
    QCheckBox *m_reverse = nullptr, *m_single = nullptr;
    bool m_valid = false;
};
} // namespace
std::unique_ptr<InteractiveCommand> harnessViewCommand(CommandHost& host, QStringList parts, QUuid edit) {
    return std::make_unique<HarnessViewCommand>(host, std::move(parts), edit);
}
} // namespace bl::ui
