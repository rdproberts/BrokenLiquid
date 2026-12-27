#include "ui/RenderingDialog.h"

#include "assembly/AssemblyDocument.h"
#include "doc/Document.h"
#include "ui/DocumentView.h"

#include <TopoDS.hxx>

#include <QColorDialog>
#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPixmap>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

QString triple(const doc::Triple& v) {
    return QStringLiteral("%1, %2, %3").arg(v[0], 0, 'g', 15).arg(v[1], 0, 'g', 15).arg(v[2], 0, 'g', 15);
}

bool parse(const QString& text, doc::Triple& v) {
    const auto fields = text.split(',');
    if (fields.size() != 3) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        bool ok;
        v[i] = fields[i].toDouble(&ok);
        if (!ok) {
            return false;
        }
    }
    return true;
}

class Rendering : public QDialog {
public:
    explicit Rendering(DocumentView* view)
        : QDialog(view), m_view(view),
          m_scene(view->document() ? view->document()->model().scene : view->assembly()->model().scene) {
        setWindowTitle(tr("Rendering"));
        resize(640, 440);
        auto* layout = new QVBoxLayout(this);
        auto* tabs = new QTabWidget;
        layout->addWidget(tabs);
        if (view->document()) {
            appearance(tabs);
        }
        auto* page = new QWidget;
        tabs->addTab(page, tr("Scene"));
        auto* form = new QFormLayout(page);
        m_environment = new QComboBox;
        m_environment->addItem(tr("Engineering"), "engineering");
        m_environment->addItem(tr("Studio"), "studio");
        m_environment->addItem(tr("Outdoor"), "outdoor");
        m_environment->addItem(tr("Dark"), "dark");
        m_environment->setCurrentIndex(m_environment->findData(m_scene.environment));
        form->addRow(tr("Lighting"), m_environment);
        m_ground = new QCheckBox(tr("Ground with shadows"));
        m_ground->setChecked(m_scene.ground);
        form->addRow(m_ground);
        m_camera = new QComboBox;
        m_camera->addItem(tr("Current view"));
        for (const auto& c : m_scene.cameras) {
            m_camera->addItem(c.name);
        }
        if (m_scene.activeCamera()) {
            m_camera->setCurrentText(m_scene.camera);
        }
        form->addRow(tr("Camera"), m_camera);
        auto* save = new QPushButton(tr("Save current view…"));
        auto* remove = new QPushButton(tr("Remove camera"));
        form->addRow(save, remove);
        connect(save, &QPushButton::clicked, this, [this] {
            const auto name = QInputDialog::getText(this, tr("Save Camera"), tr("Name")).trimmed();
            if (name.isEmpty()) {
                return;
            }
            if (m_camera->findText(name) >= 0) {
                warn(tr("Choose a different camera name."));
                return;
            }
            m_scene.cameras.push_back(m_view->viewer()->camera(name));
            m_camera->addItem(name);
            m_camera->setCurrentText(name);
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            const int i = m_camera->currentIndex();
            if (i > 0) {
                m_scene.cameras.erase(m_scene.cameras.begin() + i - 1);
                m_camera->removeItem(i);
            }
        });
        lights(tabs);
        auto* image = new QWidget;
        tabs->addTab(image, tr("Image"));
        auto* size = new QFormLayout(image);
        const auto box = [size](QString label, int value, int max) {
            auto* b = new QSpinBox;
            b->setRange(1, max);
            b->setValue(value);
            size->addRow(label, b);
            return b;
        };
        m_width = box(tr("Width (px)"), 1920, 16384);
        m_height = box(tr("Height (px)"), 1080, 16384);
        m_samples = box(tr("Samples"), 64, 4096);
        m_transparent = new QCheckBox(tr("Transparent background"));
        size->addRow(m_transparent);
        m_fit = new QComboBox;
        m_fit->addItems({tr("All of the view"), tr("The whole model"), tr("The view, cut at the sides")});
        m_fit->setToolTip(tr("What an image shows that is narrower or wider than the window"));
        size->addRow(tr("Shows"), m_fit);

        auto* progress = new QProgressBar;
        progress->setFormat(tr("Samples %v / %m"));
        progress->setValue(0);
        layout->addWidget(progress);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        layout->addWidget(buttons);
        auto* apply = buttons->addButton(tr("Apply"), QDialogButtonBox::ApplyRole);
        auto* start = buttons->addButton(tr("Trace view"), QDialogButtonBox::ActionRole);
        auto* stop = buttons->addButton(tr("Stop"), QDialogButtonBox::ActionRole);
        auto* png = buttons->addButton(tr("Export PNG…"), QDialogButtonBox::ActionRole);
        auto* viewer = view->viewer();
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(apply, &QPushButton::clicked, this, [this] { commit(); });
        connect(start, &QPushButton::clicked, this, [this, viewer] {
            if (commit()) {
                warn(viewer->startTracing(m_samples->value()));
            }
        });
        connect(stop, &QPushButton::clicked, viewer, &render::OcctViewer::stopTracing);
        connect(viewer, &render::OcctViewer::renderProgress, this, [progress](int sample, int total) {
            progress->setMaximum(total);
            progress->setValue(sample);
            if (sample == total || sample % 4 == 0) {
                progress->repaint();
            }
        });
        connect(png, &QPushButton::clicked, this, [this, viewer] {
            if (commit()) {
                const auto path = QFileDialog::getSaveFileName(this, tr("Render Image"), {}, tr("PNG (*.png)"));
                if (!path.isEmpty()) {
                    warn(viewer->renderImage(path, {m_width->value(), m_height->value(), m_samples->value(),
                                                    m_transparent->isChecked(), static_cast<doc::ImageFit>(m_fit->currentIndex())}));
                }
            }
        });
    }

private:
    void warn(const QString& message) {
        if (!message.isEmpty()) {
            QMessageBox::warning(this, windowTitle(), message);
        }
    }

    void appearance(QTabWidget* tabs) {
        auto* page = new QWidget;
        tabs->addTab(page, tr("Appearance"));
        auto* form = new QFormLayout(page);
        auto* targets = new QComboBox;
        targets->addItem(tr("Part"));
        const auto& model = m_view->document()->model();
        std::vector<doc::Finish> choices(1);
        for (const auto& body : model.bodies) {
            targets->addItem(body.name);
            choices.push_back({body.id, {}, {}});
        }
        for (const auto& pick : m_view->viewer()->selection()) {
            const auto* b = model.body(m_view->bodyOf(pick.object));
            if (b && !pick.shape.IsNull() && pick.shape.ShapeType() == TopAbs_FACE) {
                choices.push_back({b->id, kernel::referenceTo(b->named, TopoDS::Face(pick.shape)), {}});
                targets->addItem(tr("Selected face of %1").arg(b->name));
                targets->setCurrentIndex(targets->count() - 1);
                break;
            }
        }
        form->addRow(tr("Apply to"), targets);
        m_enabled = new QCheckBox(tr("Override appearance"));
        form->addRow(m_enabled);
        const auto library = doc::appearanceLibrary();
        auto* preset = new QComboBox;
        preset->addItems(library.keys());
        preset->setCurrentIndex(-1);
        preset->setPlaceholderText(tr("Choose a preset"));
        form->addRow(tr("Preset"), preset);
        m_color = new QPushButton;
        form->addRow(tr("Base colour"), m_color);
        const auto number = [form](QString label, double lo, double hi) {
            auto* field = new QDoubleSpinBox;
            field->setRange(lo, hi);
            field->setDecimals(3);
            field->setSingleStep(0.05);
            form->addRow(label, field);
            return field;
        };
        m_metal = number(tr("Metalness"), 0, 1);
        m_rough = number(tr("Roughness"), 0, 1);
        m_trans = number(tr("Transparency"), 0, 1);
        m_ior = number(tr("Refractive index"), 1, 3);
        m_emit = number(tr("Emission"), 0, 10000);
        const auto select = [this, choices, preset](int i) {
            m_target = choices.at(i);
            const auto* a = m_scene.appearance(m_target.body, m_target.face);
            setLook(a ? *a : doc::Appearance{});
            m_enabled->setChecked(a);
            preset->setCurrentIndex(-1);
        };
        connect(targets, &QComboBox::currentIndexChanged, this, select);
        select(targets->currentIndex());
        for (auto* field : {m_metal, m_rough, m_trans, m_ior, m_emit}) {
            connect(field, &QDoubleSpinBox::valueChanged, this, [this] { m_enabled->setChecked(true); });
        }
        connect(preset, &QComboBox::activated, this, [this, preset, library] {
            setLook(library.value(preset->currentText()));
            m_enabled->setChecked(true);
        });
        connect(m_color, &QPushButton::clicked, this, [this] {
            const auto color = QColorDialog::getColor(QColor(m_color->text()), this);
            if (color.isValid()) {
                auto a = look();
                a.color = color;
                setLook(a);
                m_enabled->setChecked(true);
            }
        });
        auto* save = new QPushButton(tr("Save as preset…"));
        form->addRow(save);
        connect(save, &QPushButton::clicked, this, [this] {
            const auto name = QInputDialog::getText(this, tr("Save Appearance"), tr("Name")).trimmed();
            if (!name.isEmpty()) {
                warn(doc::saveAppearance(name, look()));
            }
        });
    }

    doc::Appearance look() const {
        return {QColor(m_color->text()), m_metal->value(), m_rough->value(), m_trans->value(), m_ior->value(),
                m_emit->value()};
    }

    void setLook(const doc::Appearance& a) {
        m_color->setText(a.color.name());
        QPixmap swatch(30, 16);
        swatch.fill(a.color);
        m_color->setIcon(QIcon(swatch));
        m_metal->setValue(a.metalness);
        m_rough->setValue(a.roughness);
        m_trans->setValue(a.transparency);
        m_ior->setValue(a.refraction);
        m_emit->setValue(a.emission);
    }

    void lights(QTabWidget* tabs) {
        auto* page = new QWidget;
        tabs->addTab(page, tr("Lights"));
        auto* layout = new QVBoxLayout(page);
        layout->addWidget(new QLabel(tr("Positions in mm. Enter three coordinates separated by commas.")));
        m_lights = new QTableWidget(0, 6);
        layout->addWidget(m_lights);
        m_lights->setHorizontalHeaderLabels({tr("Type"), tr("Colour"), tr("Intensity"), tr("Position"),
                                             tr("Direction"), tr("Cone (°)")});
        m_lights->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        const auto add = [this](const doc::Light& l) {
            const int i = m_lights->rowCount();
            m_lights->insertRow(i);
            auto* type = new QComboBox;
            type->addItem(tr("Directional"), "directional");
            type->addItem(tr("Point"), "point");
            type->addItem(tr("Spot"), "spot");
            type->setCurrentIndex(type->findData(l.type));
            m_lights->setCellWidget(i, 0, type);
            int j = 1;
            for (const auto& v : {l.color.name(), QString::number(l.intensity, 'g', 15), triple(l.position),
                                  triple(l.direction), QString::number(l.angle, 'g', 15)}) {
                m_lights->setItem(i, j++, new QTableWidgetItem(v));
            }
            m_lights->setCurrentCell(i, 1);
        };
        for (const auto& l : m_scene.lights) {
            add(l);
        }
        auto* plus = new QPushButton(tr("Add light"));
        auto* minus = new QPushButton(tr("Remove light"));
        layout->addWidget(plus);
        layout->addWidget(minus);
        connect(plus, &QPushButton::clicked, this, [add] { add({}); });
        connect(minus, &QPushButton::clicked, this, [this] { m_lights->removeRow(m_lights->currentRow()); });
    }

    bool commit() {
        auto next = m_scene;
        next.environment = m_environment->currentData().toString();
        next.ground = m_ground->isChecked();
        next.camera = m_camera->currentIndex() > 0 ? m_camera->currentText() : QString();
        if (m_enabled) {
            next.paint(m_target.body, m_target.face, m_enabled->isChecked() ? std::optional(look()) : std::nullopt);
        }
        next.lights.clear();
        for (int i = 0; i < m_lights->rowCount(); ++i) {
            const auto cell = [&](int j) { return m_lights->item(i, j)->text(); };
            auto& l = next.lights.emplace_back();
            l.type = static_cast<QComboBox*>(m_lights->cellWidget(i, 0))->currentData().toString();
            l.color = QColor(cell(1));
            l.intensity = cell(2).toDouble();
            l.angle = cell(5).toDouble();
            if (!parse(cell(3), l.position) || !parse(cell(4), l.direction)) {
                warn(tr("Give the light position and direction as x, y, z."));
                return false;
            }
        }
        if (const auto why = doc::validate(next); !why.isEmpty()) {
            warn(why);
            return false;
        }
        m_view->viewer()->stopTracing();
        const auto change = [&](auto& model) {
            model.scene = next;
            return true;
        };
        if (auto* d = m_view->document()) {
            d->transact(windowTitle(), change);
        } else {
            m_view->assembly()->transact(windowTitle(), change);
        }
        m_scene = std::move(next);
        return true;
    }

    DocumentView* m_view;
    doc::Scene m_scene;
    doc::Finish m_target;
    QComboBox *m_environment, *m_camera;
    QCheckBox *m_enabled = nullptr, *m_ground, *m_transparent;
    QComboBox* m_fit = nullptr;
    QSpinBox *m_width, *m_height, *m_samples;
    QDoubleSpinBox *m_metal, *m_rough, *m_trans, *m_ior, *m_emit;
    QPushButton* m_color;
    QTableWidget* m_lights;
};

} // namespace

void editRendering(DocumentView* view) {
    if (view && view->viewer()) {
        Rendering dialog(view);
        dialog.exec();
        view->viewer()->stopTracing();
    }
}

} // namespace bl::ui
