#include "ui/board/PropertyRows.h"

#include "ui/PropertyPanel.h"
#include "ui/board/QuietBox.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>

#include <algorithm>

namespace bl::ui {

using board::Property;

PropertyRows::PropertyRows(PanelGroup* group, std::function<board::BoardUnit()> unit) : QObject(group), m_group(group), m_unit(std::move(unit)) {}

QWidget* PropertyRows::editorFor(const Property& p) {
    const auto set = [this](const QString& key, const QVariant& value) {
        if (const auto it = std::ranges::find(m_shown, key, &Property::key); it != m_shown.end() && it->value != value) {
            const Property of = *it; // the rows may be others when this is done
            emit changed(of, value);
        }
    };
    if (p.fixed) {
        auto* label = new QLabel(m_group);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(true);
        return label;
    }
    switch (p.kind) {
    case Property::Kind::Flag: {
        auto* box = new QCheckBox(m_group);
        connect(box, &QCheckBox::clicked, this, [set, box, key = p.key](bool on) {
            box->setTristate(false);
            set(key, on);
        });
        return box;
    }
    case Property::Kind::Choice: {
        auto* box = new Quiet<QComboBox>(m_group);
        for (const auto& [key, label] : p.choices) {
            box->addItem(label, key);
        }
        box->setPlaceholderText(tr("Several"));
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        connect(box, &QComboBox::activated, this, [set, box, key = p.key] { set(key, box->currentData().toString()); });
        return box;
    }
    case Property::Kind::Length:
    case Property::Kind::Angle:
    case Property::Kind::Count:
    case Property::Kind::Text: break;
    }
    auto* edit = new QLineEdit(m_group);
    edit->setPlaceholderText(tr("Several"));
    connect(edit, &QLineEdit::editingFinished, this, [this, set, edit, key = p.key, kind = p.kind] {
        if (!edit->isModified()) {
            return;
        }
        edit->setModified(false);
        const QString text = edit->text().trimmed();
        std::optional<QVariant> value;
        bool ok = false;
        if (kind == Property::Kind::Length) {
            if (const auto length = board::readLength(text, m_unit())) {
                value = QVariant::fromValue<qint64>(*length);
            }
        } else if (kind == Property::Kind::Angle) {
            const double degrees = QString(text).remove(QChar(0x00B0)).replace(QLatin1Char(','), QLatin1Char('.')).trimmed().toDouble(&ok);
            value = ok ? std::optional<QVariant>(degrees) : std::nullopt;
        } else if (kind == Property::Kind::Count) {
            const int count = text.toInt(&ok);
            value = ok ? std::optional<QVariant>(count) : std::nullopt;
        } else {
            value = text;
        }
        if (value) {
            set(key, *value);
        } else {
            emit said(tr("\"%1\" is not a number.").arg(text));
        }
        QMetaObject::invokeMethod(this, [this] { show(QList<Property>(m_shown)); }, Qt::QueuedConnection); // as it is, if that was refused
    });
    return edit;
}

void PropertyRows::fill(QWidget* editor, const Property& p) {
    QString text;
    if (!p.value.isValid()) {
        text = p.fixed ? tr("Several") : QString();
    } else if (p.kind == Property::Kind::Length) {
        text = board::shown(p.value.toLongLong(), m_unit());
    } else if (p.kind == Property::Kind::Angle) {
        text = QString::number(p.value.toDouble(), 'g', 8) + QChar(0x00B0);
    } else if (p.kind == Property::Kind::Flag) {
        text = p.value.toBool() ? tr("Yes") : tr("No");
    } else if (p.kind == Property::Kind::Choice) {
        const auto it = std::ranges::find(p.choices, p.value.toString(), &std::pair<QString, QString>::first);
        text = it == p.choices.end() ? p.value.toString() : it->second;
    } else {
        text = p.value.toString();
    }
    if (auto* label = qobject_cast<QLabel*>(editor)) {
        label->setText(text);
    } else if (auto* box = qobject_cast<QCheckBox*>(editor)) {
        box->setTristate(!p.value.isValid());
        box->setCheckState(!p.value.isValid() ? Qt::PartiallyChecked : p.value.toBool() ? Qt::Checked : Qt::Unchecked);
    } else if (auto* choice = qobject_cast<QComboBox*>(editor)) {
        choice->setCurrentIndex(p.value.isValid() ? choice->findData(p.value) : -1);
    } else if (auto* edit = qobject_cast<QLineEdit*>(editor); edit && !edit->isModified()) {
        edit->setText(text);
    }
}

void PropertyRows::show(const QList<Property>& now) {
    const auto shape = [](const Property& p) { return std::tuple(p.key, p.kind, p.fixed, p.choices); };
    if (!std::ranges::equal(now, m_shown, {}, shape, shape)) {
        for (QWidget* editor : m_editors) {
            m_group->form()->removeRow(editor);
        }
        m_editors.clear();
        for (const Property& p : now) {
            QWidget* editor = editorFor(p);
            m_group->addRow(p.label, editor);
            m_editors.push_back(editor);
        }
    }
    m_shown = now;
    for (std::size_t i = 0; i < m_editors.size(); ++i) {
        fill(m_editors[i], now[static_cast<qsizetype>(i)]);
    }
}

} // namespace bl::ui
