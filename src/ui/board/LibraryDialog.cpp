#include "ui/board/LibraryDialog.h"

#include "board/BoardDocument.h"
#include "board/LibraryReview.h"
#include "ui/board/FootprintDialog.h"
#include "ui/board/PartPicture.h"
#include "ui/electrical/SymbolEditor.h"

#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QTabWidget>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
using namespace board;

QTreeWidget* table(const QStringList& headings) {
    auto* tree = new QTreeWidget;
    tree->setColumnCount(headings.size());
    tree->setHeaderLabels(headings);
    tree->setAlternatingRowColors(true);
    tree->setTextElideMode(Qt::ElideMiddle);
    tree->setWordWrap(true);
    tree->setColumnWidth(0, 185);
    tree->setColumnWidth(1, 145);
    tree->setColumnWidth(2, 190);
    return tree;
}

QTreeWidgetItem* row(QTreeWidgetItem* parent, const QStringList& fields) {
    auto* item = new QTreeWidgetItem(parent, fields);
    for (int i = 0; i < fields.size(); ++i)
        item->setToolTip(i, fields[i]);
    return item;
}

class ReviewDialog final : public QDialog {
public:
    ReviewDialog(QWidget* parent, BoardDocument* board, const QString& demo) : QDialog(parent), doc(board) {
        setWindowTitle(tr("Library Review (Preview)"));
        setAttribute(Qt::WA_DeleteOnClose);
        resize(1000, 760);
        auto* main = new QVBoxLayout(this);
        auto* tabs = new QTabWidget;
        main->addWidget(tabs);
        auto* checks = new QWidget;
        tabs->addTab(checks, tr("Check Library"));
        auto* column = new QVBoxLayout(checks);
        auto* bar = new QHBoxLayout;
        column->addLayout(bar);
        bar->addWidget(source);
        button(bar, tr("Folder…"), [this] {
            auto path = QFileDialog::getExistingDirectory(this, tr("Library folder"));
            if (path.isEmpty())
                return;
            if (!QFileInfo::exists(path + "/library.json") && !QDir(path + "/components").exists()) {
                QMessageBox::warning(this, windowTitle(), tr("Choose a library folder with components."));
                return;
            }
            source->addItem(QDir::toNativeSeparators(path), path);
            source->setCurrentIndex(source->count() - 1);
        });
        bar->addWidget(part, 1);
        button(bar, tr("Check"), [this] { check(); });
        problems->setRootIsDecorated(false);
        column->addWidget(problems, 1);
        column->addWidget(pictures);
        auto* bottom = new QHBoxLayout;
        column->addLayout(bottom);
        bottom->addWidget(status, 1);
        go = button(bottom, tr("Go to"), [this] { goTo(); });
        connect(problems, &QTreeWidget::currentItemChanged, this, [this] { preview(); });
        connect(problems, &QTreeWidget::itemDoubleClicked, this, [this] { goTo(); });
        libraries.refresh();
        libraries.wait();
        if (doc) {
            connect(doc, &QObject::destroyed, this, &QDialog::reject);
            source->addItem(tr("This design"));
            auto* changes = new QWidget;
            tabs->addTab(changes, tr("Update from Library"));
            auto* list = new QVBoxLayout(changes);
            auto* note = new QLabel(
                tr("Tick the components whose copies in this design are to be replaced. Parts that are placed "
                   "on the board already follow with Update from Schematic."));
            note->setWordWrap(true);
            list->addWidget(note);
            details = table({tr("Component"), tr("What"), tr("In this design"), tr("In the library")});
            details->setColumnWidth(2, 290);
            list->addWidget(details, 1);
            auto* beside = new QGridLayout;
            list->addLayout(beside);
            beside->addWidget(new QLabel(tr("In this design")), 0, 0);
            beside->addWidget(new QLabel(tr("In the library")), 0, 1);
            beside->addWidget(ours = new PartPictures(this), 1, 0);
            beside->addWidget(theirs = new PartPictures(this), 1, 1);
            connect(details, &QTreeWidget::currentItemChanged, this, [this] { showChange(); });
            auto* actions = new QHBoxLayout;
            list->addLayout(actions);
            button(actions, tr("Compare again"), [this] { compare(); });
            summary = new QLabel;
            actions->addWidget(summary, 1);
            selected = button(actions, tr("Apply selected"), [this] { apply(false); });
            all = button(actions, tr("Apply all"), [this] { apply(true); });
            connect(details, &QTreeWidget::itemChanged, this, [this] { enableSelected(); });
            connect(tabs, &QTabWidget::currentChanged, this, [this](int i) {
                if (i == 1)
                    compare();
            });
            auto* send = new QWidget;
            tabs->addTab(send, tr("Save to Library"));
            auto* save = new QVBoxLayout(send);
            auto* line = new QHBoxLayout;
            save->addWidget(
                new QLabel(tr("Copy a saved component without changing which library this design follows.")));
            save->addLayout(line);
            copy = new QComboBox;
            destination = new QComboBox;
            line->addWidget(copy, 1);
            copy->addItems(doc->design().parts.keys());
            line->addWidget(new QLabel(tr("to")));
            line->addWidget(destination, 1);
            button(line, tr("Save copy"), [this] { publish(); })->setEnabled(copy->count() > 0);
            save->addStretch();
        }
        for (const auto& entry : libraries.all()) {
            source->addItem(entry->name(), entry->folder());
            if (doc && !entry->readOnly())
                destination->addItem(entry->name(), entry->id());
        }
        connect(source, &QComboBox::currentIndexChanged, this, [this] { choose(); });
        connect(part, &QComboBox::currentIndexChanged, this, [this] { clear(); });
        choose();
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        main->addWidget(buttons);
        if (!demo.isEmpty()) {
            check();
            compare();
            if (!demo.endsWith("check"))
                tabs->setCurrentIndex(1);
            details->expandAll();
            int pads = 0, tracks = 0, pins = 0;
            for (const auto& change : review->changes())
                for (const auto& d : change.differences) {
                    pads += d.area == "pad";
                    tracks += d.area == "track";
                    pins += d.area == "wire";
                }
            spdlog::info("demo library-review: {} findings, {} components, {} moved pads, {} track ends, {} pins",
                         problems->topLevelItemCount(), details->topLevelItemCount(), pads, tracks, pins);
        }
    }

private:
    template <class F> QPushButton* button(QHBoxLayout* bar, const QString& name, F action) {
        auto* b = new QPushButton(name);
        b->setAutoDefault(false);
        bar->addWidget(b);
        connect(b, &QPushButton::clicked, this, [this, action] {
            try {
                action();
            } catch (const std::exception& e) {
                QMessageBox::warning(this, windowTitle(), QString::fromUtf8(e.what()));
            }
        });
        return b;
    }
    static QString areaName(const QString& area) {
        if (area == "component")
            return tr("Component");
        if (area == "symbol")
            return tr("Symbol");
        if (area == "footprint")
            return tr("Footprint");
        if (area == "body")
            return tr("Body");
        if (area == "pins")
            return tr("Pin table");
        if (area == "fields")
            return tr("Fields");
        if (area == "pad")
            return tr("Pad");
        if (area == "track")
            return tr("Track");
        if (area == "wire")
            return tr("Wire");
        if (area == "file")
            return tr("File");
        return tr("Library");
    }
    void clear() {
        problems->clear();
        status->clear();
        preview();
    }
    void read() {
        const auto folder = source->currentData().toString();
        lib.reset();
        if (folder.startsWith(":/"))
            lib = Library::program();
        else if (!folder.isEmpty()) {
            const auto& own = libraries.entries().at(1);
            lib = folder == own.folder && !QDir(folder).exists() && own.id.isNull() ? own.library
                                                                                    : Library::read(folder);
        }
    }
    void choose() {
        read();
        const QSignalBlocker block(part);
        part->clear();
        part->addItem(tr("All components"));
        if (lib) {
            for (const auto& p : lib->parts())
                part->addItem(p->name, p->name);
        } else if (doc) {
            for (const auto& p : doc->design().parts)
                part->addItem(p->name, p->name);
        }
        clear();
    }
    WholePart component(const QString& name) const {
        if (lib) {
            if (auto p = lib->find(name))
                return lib->whole(*p);
        } else if (doc) {
            const auto& design = doc->design();
            if (auto p = design.parts.value(name))
                return wholePart(design, *p);
        }
        return {};
    }
    void check() {
        const QString before = problems->currentItem() ? problems->currentItem()->text(2) : QString();
        clear();
        read();
        // Hundreds of components with their bodies take a moment.
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const auto restore = qScopeGuard([] { QApplication::restoreOverrideCursor(); });
        LibraryIssues issues;
        if (part->currentIndex() > 0) {
            const auto whole = component(part->currentData().toString());
            if (whole.part.name.isEmpty()) {
                status->setText(tr("This entry has gone. Choose the folder again."));
                return;
            }
            issues = checkPart(whole);
        } else
            issues = lib ? checkLibrary(*lib) : checkCopies(doc->design());
        for (const auto& i : issues)
            row(problems->invisibleRootItem(), {i.part, areaName(i.area), i.item, i.reason})
                ->setData(1, Qt::UserRole, i.area);
        status->setText(issues.empty() ? tr("No problems found.") : tr("%1 findings").arg(issues.size()));
        if (issues.empty())
            return;
        int at = 0; // where it was before a correction
        for (int i = problems->topLevelItemCount() - 1; i >= 0; --i)
            if (problems->topLevelItem(i)->text(2) == before)
                at = i;
        problems->setCurrentItem(problems->topLevelItem(at));
    }
    static void draw(PartPictures* on, const WholePart& whole, const QString& footprint) {
        on->symbol = whole.symbol;
        on->footprint = whole.footprints.value(footprint);
        on->body = bodyPicture(whole, footprint, on->bodySize());
        on->update();
    }
    void showChange() {
        auto* item = details->currentItem();
        auto* group = item;
        while (group && group->parent())
            group = group->parent();
        WholePart was, is;
        QPoint which(0, 0);
        if (group) {
            const auto& change = review->changes()[details->indexOfTopLevelItem(group)];
            const auto& design = doc->design();
            if (const auto held = design.parts.value(change.name))
                was = wholePart(design, *held);
            is = change.source;
            which = item->data(0, Qt::UserRole).value<QPoint>();
        }
        draw(ours, was, was.part.footprints.value(which.x()).footprint);
        draw(theirs, is, is.part.footprints.value(which.y()).footprint);
    }
    void preview() {
        auto* item = problems->currentItem();
        shown = component(item ? item->text(0) : part->currentData().toString());
        const QString area = item ? item->data(1, Qt::UserRole).toString() : QString();
        auto name = item ? item->text(2) : QString();
        if (!shown.footprints.contains(name))
            name = shown.part.footprints.value(0).footprint;
        pictures->symbol = shown.symbol;
        pictures->footprint = shown.footprints.value(name);
        if (item && !lib && doc) {
            const auto& d = doc->design();
            if (area == "symbol" && !pictures->symbol) {
                if (auto* symbol = d.symbols->find(item->text(2)))
                    pictures->symbol = std::make_shared<electrical::Symbol>(*symbol);
            } else if (area == "footprint" && !pictures->footprint)
                pictures->footprint = d.footprints.value(item->text(2));
        }
        pictures->body = bodyPicture(shown, name, 200);
        pictures->update();
        go->setEnabled(item != nullptr);
    }
    void goTo() {
        const auto* item = problems->currentItem();
        if (!item)
            return;
        auto area = item->data(1, Qt::UserRole).toString();
        if ((area == "file" || area == "library") && lib && !lib->readOnly() &&
            QDir(lib->folder()).exists()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(lib->folder()));
        } else if (pictures->symbol && (area == "symbol" || !pictures->footprint)) {
            auto* editor = new SymbolEditor(this);
            editor->setAttribute(Qt::WA_DeleteOnClose);
            // Only one of the user's libraries gets it back. Otherwise a copy goes to their own.
            const bool listed = lib && !lib->readOnly() && libraries.entry(lib->id());
            editor->start(*pictures->symbol, listed ? lib->id() : QUuid());
            connect(editor, &QDialog::finished, this, [this] { check(); });
            editor->open();
        } else if (auto fp = pictures->footprint) {
            FootprintWork work{.drawing = *fp, .symbol = shown.part.symbol};
            if (const auto* choice = shown.part.choice(fp->name)) {
                work.package = choice->package;
                work.pins = choice->pins;
                if (fp->seat)
                    work.model = shown.models.value(choice->model);
            }
            auto* editor = editFootprint(this, lib ? nullptr : doc, work, shown.symbol,
                                         lib && !lib->readOnly() ? lib->folder() : QString());
            connect(editor, &QDialog::finished, this, [this] { check(); });
        } else if (lib && !lib->readOnly() && QDir(lib->folder()).exists()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(lib->folder()));
        } else
            QMessageBox::information(this, item->text(2), item->text(3));
    }
    void enableSelected() {
        for (int i = 0; i < details->topLevelItemCount(); ++i)
            if (details->topLevelItem(i)->checkState(0) == Qt::Checked) {
                selected->setEnabled(true);
                return;
            }
        selected->setEnabled(false);
    }
    void compare() {
        libraries.refresh();
        libraries.wait();
        review.emplace(doc->design(), libraries);
        details->clear();
        int count = 0;
        for (const auto& change : review->changes()) {
            auto* group = row(details->invisibleRootItem(),
                              {change.name, change.references.join(", "), {}, change.problem});
            if (change.problem.isEmpty()) {
                group->setCheckState(0, Qt::Unchecked);
                ++count;
            }
            QTreeWidgetItem* effects = nullptr;
            int pads = 0, ends = 0, pins = 0;
            for (const auto& d : change.differences) {
                const bool effect = d.area == "pad" || d.area == "track" || d.area == "wire";
                if (effect && !effects)
                    effects = new QTreeWidgetItem(group, {tr("What it does")});
                auto* line = row(effect ? effects : group, {areaName(d.area), d.item, d.before, d.after});
                line->setData(0, Qt::UserRole, QPoint(std::max(0, d.oldFootprint), std::max(0, d.newFootprint)));
                pads += d.area == "pad";
                ends += d.area == "track";
                pins += d.area == "wire";
            }
            if (effects) {
                QStringList said;
                if (pins)
                    said << tr("pins off their wire: %1").arg(pins);
                if (pads)
                    said << tr("pads that move: %1").arg(pads);
                if (ends)
                    said << tr("track ends that miss: %1").arg(ends);
                effects->setText(3, said.join(", "));
                effects->setToolTip(3, effects->text(3));
            }
        }
        if (auto* first = details->topLevelItem(0)) {
            first->setExpanded(true);
            details->setCurrentItem(first);
        }
        summary->setText(
            review->changes().empty()
                ? tr("Up to date")
                : tr("%1 available, %2 unavailable").arg(count).arg(review->changes().size() - count));
        enableSelected();
        all->setEnabled(count > 0);
    }
    void apply(bool every) {
        std::optional<QSet<QString>> only;
        if (!every) {
            only.emplace();
            for (int i = 0; i < details->topLevelItemCount(); ++i) {
                const auto* group = details->topLevelItem(i);
                if (group->checkState(0) == Qt::Checked)
                    only->insert(group->text(0));
            }
        }
        const int count = review->apply(*doc, only);
        choose();
        compare();
        summary->setText(tr("%1 updated. Placed parts follow with Update from Schematic.").arg(count));
    }
    void publish() {
        auto save = [&](bool replace) {
            return publishCopy(doc->design(), copy->currentText(), libraries,
                               destination->currentData().toUuid(), replace);
        };
        bool written = false;
        try {
            written = save(false);
        } catch (const ReplacementRequired& e) {
            if (QMessageBox::warning(
                    this, tr("Replace component?"),
                    tr("%1\n\nReplace it in %2?").arg(QString::fromUtf8(e.what()), destination->currentText()),
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
                return;
            written = save(true);
        }
        choose();
        QMessageBox::information(this, windowTitle(),
                                 written ? tr("Saved the component.")
                                         : tr("The same component is already there."));
    }

    BoardDocument* doc;
    Libraries& libraries = Libraries::global();
    std::shared_ptr<const Library> lib;
    WholePart shown;
    std::optional<LibraryReview> review;
    QComboBox *source = new QComboBox, *part = new QComboBox, *copy = nullptr, *destination = nullptr;
    QTreeWidget *problems = table({tr("Component"), tr("Area"), tr("Item"), tr("Reason")}),
                *details = nullptr;
    QLabel *status = new QLabel, *summary = nullptr;
    PartPictures *pictures = new PartPictures(this), *ours = nullptr, *theirs = nullptr;
    QPushButton *go = nullptr, *selected = nullptr, *all = nullptr;
};

void example(BoardDocument& doc) {
    const auto library = Library::program();
    const auto part = library->find("Capacitor 0603");
    if (!part)
        return;
    auto old = library->whole(*part);
    old.part.description = QObject::tr("First issue");
    const auto key = old.part.footprints.first().footprint;
    auto fp = std::make_shared<Footprint>(*old.footprints.value(key));
    fp->pads[0].at.y += 2'000'000;
    old.footprints[key] = fp;
    auto symbol = std::make_shared<electrical::Symbol>(*old.symbol);
    symbol->units[0].pins[0].at.x -= electrical::kGrid;
    old.symbol = symbol;
    doc.transact(QObject::tr("Example"), [&](Design& d) {
        const auto c = take(d, old, "100n");
        if (d.circuit.pages.empty())
            d.circuit.pages.append(Page{.id = QUuid::createUuid(), .name = "Example"});
        d.circuit.pages[0].symbols.append({QUuid::createUuid(), c.id, 1, {{50'800'000, 50'800'000}}});
        const Point at{10'000'000, 10'000'000};
        d.layout.placements.put({.id = QUuid::createUuid(), .component = c.id, .place = {at}});
        const auto tip = fp->pads[0].at + at;
        // Its first pin stood further out, where the wire is.
        const auto pin = Point{50'800'000, 50'800'000} + old.symbol->units[0].pins[0].at;
        d.circuit.pages[0].lines.append({QUuid::createUuid(), pin, pin + Point{-10'160'000, 0}});
        d.circuit.pages[0].labels.append({QUuid::createUuid(), pin + Point{-10'160'000, 0}, "OUT"});
        d.layout.tracks.put({.id = QUuid::createUuid(), .from = tip, .to = tip + Point{0, 3'000'000}});
        return true;
    });
}
} // namespace

void showLibraryReview(QWidget* parent, BoardDocument* target, const QString& demo) {
    if (!demo.isEmpty() && target)
        example(*target);
    (new ReviewDialog(parent, target, demo))->open();
}
} // namespace bl::ui
