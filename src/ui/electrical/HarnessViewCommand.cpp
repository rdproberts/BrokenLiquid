#include "ui/electrical/HarnessViewCommand.h"

#include "doc/Route.h"
#include "drawing/HarnessArrange.h"
#include "drawing/Annotations.h"
#include "drawing/Arrange.h"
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
        if (!m_edit.isNull()) { // what an existing view is opened for
            auto* edit = m_host.panel().addGroup(tr("Arrange and Measure"));
            m_action = edit->addChoice(tr("Tool"), {tr("Move or Turn"), tr("Bend"), tr("Turn Connector"),
                tr("Flip Branches"), tr("Arrange Branch Again"), tr("Dimension")});
            m_action->setObjectName(QStringLiteral("HarnessTool"));
            m_snap = edit->addCheck(tr("Snap to 15° and other runs"), true);
            auto* again = new QPushButton(tr("Arrange All Again"));
            again->setObjectName(QStringLiteral("HarnessAgain"));
            edit->addRow({}, again);
            m_tolerance = edit->addLength(tr("Tolerance ±"), 0, m_host.units());
            m_tolerance->setToolTip(tr("Of the dimensions that are made from now on. 0: none is written."));
            connect(again, &QPushButton::clicked, this, [this] { apply({drawing::HarnessAction::Again, {}}); });
            auto* all = new QPushButton(tr("Dimension Everything"));
            all->setToolTip(tr("The length of every run and the longest way from end to end, all of them in clear places"));
            all->setObjectName(QStringLiteral("HarnessDimensions"));
            edit->addRow({}, all);
            connect(all, &QPushButton::clicked, this, [this] { dimensions({}, {}); });
            connect(m_action, &QComboBox::currentIndexChanged, this, [this] {
                m_first.clear();
                m_host.panel().setMessage(instruction());
            });
        }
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
    int wanted() const override { return m_action ? Lines : Nothing; }
    bool ignores(const QUuid& id) const override { return !m_action && SheetCommand::ignores(id); }
    void sheetMoved(const SheetHit& hit) override {
        if (m_drag) {
            if (sketch::length(hit.at - m_press) < .1) return;
            m_drag->target = hit.at;
            m_view = m_before.view;
            apply(*m_drag, false);
        } else if (m_edit.isNull()) {
            m_view.at = hit.at;
            if (m_valid) show();
        }
    }
    void sheetReleased(const SheetHit& hit) override {
        if (!m_drag) return;
        sheetMoved(hit);
        m_drag.reset();
        if (m_view.harness.edits != m_before.view.harness.edits) {
            remember(std::move(m_before));
            if (m_clear) show();
        }
    }
    // Every arrangement is a step of its own while the panel is open. For the drawing all of it is one.
    bool handlesUndo() const override { return m_action; }
    bool canUndo() const override { return !m_undo.empty(); }
    bool canRedo() const override { return !m_redo.empty(); }
    void undo() override { step(m_undo, m_redo); }
    void redo() override { step(m_redo, m_undo); }
    void sheetClicked(const SheetHit& hit) override {
        if (!m_action) {
            sheetMoved(hit);
            if (m_valid) emit finishRequested();
            return;
        }
        if (!m_view.picture || !m_valid) return;
        std::string branch, node;
        if (hit.view == m_view.id && hit.line >= 0 && size_t(hit.line) < m_view.picture->lines.size()) {
            const auto& name = m_view.picture->lines[hit.line].name;
            if (name.starts_with("node/")) {
                node = name.substr(5, name.rfind('/') - 5);
            } else {
                for (auto& [id, run] : m_view.picture->runs)
                    if ((name == id || name.starts_with(id + "/")) && id.size() > branch.size()) branch = id;
            }
        }
        for (auto& [id, n] : m_view.picture->nodes)
            if (sketch::length(m_view.toSheet(n.at) - hit.at) < 2) node = id;
        const int action = m_action->currentIndex();
        if (action == 5 && !node.empty()) {
            if (m_first.empty()) {
                m_first = node;
                m_host.panel().setMessage(tr("Pick the second node."));
            } else {
                dimensions(m_first, node);
                m_first.clear();
            }
            return;
        }
        const bool onNode = action == 2 || (action == 0 && !node.empty());
        if (action == 5 || (onNode ? node : branch).empty()) {
            m_host.panel().setMessage(instruction());
            return;
        }
        using Step = drawing::HarnessAction;
        if (action == 3 || action == 4) {
            apply({action == 3 ? Step::Flip : Step::Again, branch});
            return;
        }
        m_press = hit.at;
        m_before = state();
        m_drag = drawing::HarnessEdit{action == 1 ? Step::Bend : action == 2 ? Step::Rotate :
                                     onNode ? Step::Move : Step::Turn, onNode ? node : branch};
        m_drag->snap = m_snap->isChecked();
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
    QString instruction() const {
        switch (m_action->currentIndex()) {
        case 0: return tr("Drag a node to move it or a run to turn its branch about the junction.");
        case 1: return tr("Drag a run to put a bend in it.");
        case 2: return tr("Drag a connector towards the direction it should face.");
        case 3: return tr("Click one of the branches leaving a junction.");
        case 4: return tr("Click the branch to lay out again.");
        default: return tr("Pick two nodes to measure along the harness.");
        }
    }
    struct State {
        drawing::View view;
        std::vector<drawing::Annotation> sizes;
        bool isClear = false;
    };
    State state() const { return {m_view, m_sizes, m_clear}; }
    void remember(State before) {
        m_undo.push_back(std::move(before));
        m_redo.clear();
        emit stateChanged();
    }
    void step(std::vector<State>& from, std::vector<State>& to) {
        if (from.empty() || m_drag) return;
        to.push_back(state());
        m_view = std::move(from.back().view);
        m_sizes = std::move(from.back().sizes);
        m_clear = from.back().isClear;
        from.pop_back();
        show();
        emit stateChanged();
    }
    void apply(const drawing::HarnessEdit& action, bool isStep = true) {
        const auto before = state();
        try {
            drawing::arrangeHarness(m_view, action);
            m_clear = m_clear || (action.action == drawing::HarnessAction::Again && action.id.empty());
            show();
            if (m_valid) {
                if (isStep) {
                    remember(before);
                    if (m_clear) show(); // now the new layout is known
                }
                return;
            }
            m_view = before.view;
            m_clear = before.isClear;
            show();
            m_host.panel().setMessage(tr("This arrangement does not fit. Leave more room between branches."));
        } catch (const std::exception& e) {
            m_view = before.view;
            m_clear = before.isClear;
            show();
            m_host.panel().setMessage(QString::fromUtf8(e.what()));
        }
    }
    void dimensions(const std::string& first, const std::string& second) {
        try {
            auto there = committed().annotations;
            there.insert(there.end(), m_sizes.begin(), m_sizes.end());
            auto made = drawing::harnessDimensions(m_view, first, second, m_tolerance->value(), true, there);
            remember(state());
            m_clear = m_clear || first.empty();
            for (auto& n : made) {
                m_new.push_back(n.id);
                m_sizes.push_back(std::move(n));
            }
            show();
        } catch (const std::exception& e) {
            m_host.panel().setMessage(QString::fromUtf8(e.what()));
        }
    }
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
        if (m_view.harness.feature != m_routes->currentData().toUuid()) {
            m_view.harness.edits.reset();
            m_sizes.clear();
            m_view.picture.reset();
        }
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
        if (auto* existing = sheet.view(m_edit)) {
            if (existing->picture && m_view.picture)
                drawing::turnDimensions(sheet, m_edit, *existing->picture, *m_view.picture);
            *existing = m_view;
        } else {
            drawing::addView(model, sheet, m_view);
        }
        sheet.annotations.insert(sheet.annotations.end(), m_sizes.begin(), m_sizes.end());
        const auto places = m_clear && !m_drag ? drawing::lengthsOf(sheet, m_view.id) : m_new;
        if (!places.empty() && m_view.projection) {
            drawing::resolveAnnotations(model, sheet);
            drawing::arrange(model, sheet, places);
        }
    }
    // The layout stays while the view only moves on the sheet.
    void show(bool afresh = false) {
        m_valid = false;
        if (afresh) {
            m_undo.clear(); // laid out in another way
            m_redo.clear();
            emit stateChanged();
            if (m_view.picture) {
                auto copy = std::make_shared<drawing::HarnessPicture>(*m_view.picture);
                copy->angles.clear();
                m_view.picture = copy;
            }
            m_view.projection.reset();
            m_clear = true; // nothing is where it was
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
            m_view.drawnScale = v->drawnScale;
            m_view.picture = v->picture;
            m_view.projection = v->projection;
            m_new.clear();
            if (afresh && m_action) show();
            for (auto& n : m_sizes) {
                if (auto* shown = document().sheet().annotation(n.id)) n.place = shown->place;
            }
        }
        panel.setMessage(m_valid ? (m_edit.isNull() ? tr("Click the sheet to place the harness.")
                                                    : instruction())
                         : v     ? v->message
                                 : tr("Check the route."));
    }
    State m_before;
    std::vector<State> m_undo, m_redo;
    drawing::P2 m_press;
    std::optional<drawing::HarnessEdit> m_drag;
    std::vector<drawing::Annotation> m_sizes; // made here, placed for the layout of m_view
    std::vector<QUuid> m_new;                 // of them: without a place yet
    bool m_clear = false;                     // all of the view's lengths get a clear place for each new layout
    std::string m_first;
    QComboBox* m_action = nullptr;
    QCheckBox* m_snap = nullptr;
    LengthField* m_tolerance = nullptr;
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
