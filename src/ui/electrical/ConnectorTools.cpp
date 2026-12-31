#include "ui/electrical/ConnectorTools.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/Plug.h"
#include "ui/DocumentView.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineF>
#include <QMessageBox>
#include <QPushButton>
#include <QPlainTextEdit>

namespace bl::ui {
namespace {

QString join(assembly::AssemblyDocument& doc, QUuid plug, QUuid socket) {
    QString why;
    QUuid id;
    try {
        doc.transact(
            QObject::tr("Plug connectors"),
            [&](assembly::AssemblyModel& m) {
                id = assembly::plug(m, plug, socket);
                return true;
            },
            [&](const assembly::AssemblyModel& m) {
                const auto& mate = *m.mate(id);
                if (mate.state == assembly::MateState::Ok || mate.state == assembly::MateState::Redundant)
                    return true;
                why = mate.message.isEmpty()
                          ? QObject::tr("These parts are held by other mates. Release them first.")
                          : mate.message;
                return false;
            });
    } catch (const std::exception& e) {
        why = QString::fromUtf8(e.what());
    }
    return why;
}

} // namespace

bool dropPlug(DocumentView& view, QUuid moving, QPointF at, QString& why) {
    auto& doc = *view.assembly();
    const auto& model = doc.model();
    const auto* plug = model.component(moving);
    if (!plug || !plug->part || plug->part->electrical.spec.kind != "plug" || !model.exploded.isNull())
        return false;
    const auto joined = [&](QUuid id) {
        return std::ranges::any_of(model.mates, [&](const auto& m) {
            return !m.suppressed && !m.contacts.empty() && (m.refs[0].component == id || m.refs[1].component == id);
        });
    };
    if (joined(moving))
        return false; // the pair is moved, in one piece
    QUuid target;
    // A socket under the pointer may be covered by the plug being dragged.
    // Allow a short pick distance in logical pixels around its pins and centre.
    double nearest = 16;
    const auto hit = view.viewer()->detectAt(at);
    for (const auto& c : model.components) {
        if (c.id == moving || !c.part || c.hidden || c.suppressed || c.part->electrical.spec.kind != "socket")
            continue;
        if (hit && view.bodyOf(hit->object) == c.id) {
            target = c.id;
            break;
        }
        const auto nearPin = [&](gp_Pnt p) {
            const auto d = QLineF(view.viewer()->toWidget(p.Transformed(c.shown())), at).length();
            if (d < nearest) {
                nearest = d;
                target = c.id;
            }
        };
        for (const auto& g : c.part->connections) {
            if (g.pins.empty() || (!c.part->electrical.point.isNull() && g.id != c.part->electrical.point))
                continue;
            gp_XYZ sum(0, 0, 0);
            for (const auto& pin : g.pins) {
                nearPin(pin.at);
                sum += pin.at.XYZ();
            }
            nearPin(gp_Pnt(sum / double(g.pins.size())));
        }
    }
    if (target.isNull())
        return false;
    try {
        auto trial = model;
        assembly::plug(trial, moving, target);
    } catch (const std::exception& e) {
        why = QString::fromUtf8(e.what());
        return false;
    }
    doc.cancelDrag(); // one step to undo: from where the drag began into the socket
    why = join(doc, moving, target);
    return true;
}

void choosePair(QWidget* parent, assembly::AssemblyDocument& doc) {
    QDialog dlg(parent);
    dlg.setWindowTitle(QObject::tr("Plug connectors"));
    auto* layout = new QFormLayout(&dlg);
    QComboBox plugs, sockets;
    layout->addRow(QObject::tr("Plug"), &plugs);
    layout->addRow(QObject::tr("Socket"), &sockets);
    for (const auto& c : doc.model().components) {
        if (!c.part || c.suppressed)
            continue;
        const auto& d = c.part->electrical;
        if (d.spec.kind != "plug" && d.spec.kind != "socket")
            continue;
        auto& box = d.spec.kind == "plug" ? plugs : sockets;
        box.addItem(c.name + "  " + d.number, c.id);
    }
    if (!plugs.count() || !sockets.count()) {
        QMessageBox::information(
            parent, dlg.windowTitle(),
            QObject::tr("Insert a plug and a socket. Set their kinds in Electrical Data."));
        return;
    }
    QPlainTextEdit contacts;
    contacts.setReadOnly(true);
    contacts.setMaximumHeight(140);
    layout->addRow(&contacts);
    QDialogButtonBox buttons(QDialogButtonBox::Cancel);
    auto* apply = buttons.addButton(QObject::tr("Plug"), QDialogButtonBox::AcceptRole);
    auto* release = buttons.addButton(QObject::tr("Unplug"), QDialogButtonBox::ActionRole);
    layout->addRow(&buttons);
    auto select = [&] {
        const auto id = plugs.currentData().toUuid();
        const auto* plug = doc.model().component(id);
        if (!plug || !plug->part)
            return;
        for (const auto& m : doc.model().mates) {
            if (!m.contacts.empty() && !m.suppressed && m.refs[1].component == id) {
                sockets.setCurrentIndex(sockets.findData(m.refs[0].component));
                sockets.setEnabled(false);
                release->setEnabled(true);
                apply->setEnabled(false);
                QStringList pairs;
                if (m.state == assembly::MateState::Ok || m.state == assembly::MateState::Redundant) {
                    pairs << QObject::tr("Plug pin → socket pin");
                    for (const auto& [socket, pin] : m.contacts)
                        pairs << QObject::tr("%1 → %2").arg(pin, socket);
                } else {
                    pairs << m.message;
                }
                contacts.setPlainText(pairs.join(u'\n'));
                contacts.show();
                return;
            }
        }
        contacts.hide();
        sockets.setEnabled(true);
        release->setEnabled(false);
        apply->setEnabled(true);
        sockets.setCurrentIndex(0);
        for (int i = 0; i < sockets.count(); ++i) {
            const auto* socket = doc.model().component(sockets.itemData(i).toUuid());
            const auto& wanted = plug->part->electrical.spec.matingNumber;
            if (socket && socket->part && !wanted.isEmpty() && socket->part->electrical.number == wanted) {
                sockets.setCurrentIndex(i);
                break;
            }
        }
    };
    select();
    QObject::connect(&plugs, &QComboBox::currentIndexChanged, &dlg, select);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(apply, &QPushButton::clicked, &dlg, [&] {
        const auto why = join(doc, plugs.currentData().toUuid(), sockets.currentData().toUuid());
        if (why.isEmpty())
            dlg.accept();
        else
            QMessageBox::warning(&dlg, dlg.windowTitle(), why);
    });
    QObject::connect(release, &QPushButton::clicked, &dlg, [&] {
        try {
            doc.transact(QObject::tr("Unplug"), [&](assembly::AssemblyModel& m) {
                assembly::unplug(m, plugs.currentData().toUuid());
                return true;
            });
            dlg.accept();
        } catch (const std::exception& e) {
            QMessageBox::warning(&dlg, dlg.windowTitle(), QString::fromUtf8(e.what()));
        }
    });
    dlg.exec();
}

} // namespace bl::ui
