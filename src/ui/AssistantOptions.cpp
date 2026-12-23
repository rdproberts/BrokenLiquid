#include "ui/AssistantOptions.h"

#include "core/Settings.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>

namespace bl::ui {

AssistantOptions::AssistantOptions(QWidget* parent) : QWidget(parent) {
    auto* form = new QFormLayout(this);
    form->setContentsMargins(0, 0, 0, 0);
    form->addRow(tr("Base address"), m_address = new QLineEdit);
    form->addRow(tr("Model"), m_model = new QComboBox);
    m_model->setEditable(true);
    m_model->lineEdit()->setAccessibleName(tr("Model"));
    m_model->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_model->setMinimumContentsLength(16);
    form->addRow(tr("Key (optional)"), m_key = new QLineEdit);
    m_key->setEchoMode(QLineEdit::Password);
    m_key->setClearButtonEnabled(true);
#ifndef Q_OS_WIN
    auto* hint = new QLabel(tr("Your key is stored in a private file in your settings folder."));
    hint->setWordWrap(true);
    form->addRow(hint);
#endif
    form->addRow(m_pictures = new QCheckBox(tr("The model accepts pictures")));
    form->addRow(m_reset = new QCheckBox(tr("Ask again before sharing with this server")));
    form->addRow(tr("Tool steps per message"), m_limit = new QSpinBox);
    m_limit->setRange(1, 200);
    form->addRow(tr("Request timeout"), m_timeout = new QSpinBox);
    m_timeout->setRange(1, 3600);
    m_timeout->setSuffix(tr(" s"));
    form->addRow(m_test = new QPushButton(tr("Test")));
    form->addRow(m_status = new QLabel);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    connect(m_address, &QLineEdit::textChanged, this, [this] {
        m_connection.stop();
        m_test->setEnabled(true);
        m_status->clear();
        m_model->clear();
        m_key->setText({});
        m_reset->setChecked(false);
    });
    connect(m_address, &QLineEdit::editingFinished, this, [this] {
        if (!m_key->isModified() && config().problem(false).isEmpty()) {
            m_key->setText(QString::fromUtf8(assistant::keyFor(config().base)));
        }
    });
    connect(m_test, &QPushButton::clicked, this, &AssistantOptions::test);
}

void AssistantOptions::load(const Settings& settings) {
    const auto c = assistant::Config::read(settings);
    m_address->setText(c.base.toString());
    m_key->setText(c.base.isEmpty() ? QString() : QString::fromUtf8(assistant::keyFor(c.base)));
    m_model->setCurrentText(c.model);
    m_limit->setValue(c.limit);
    m_timeout->setValue(c.timeout);
    m_pictures->setChecked(c.pictures);
    m_reset->setChecked(false);
}

assistant::Config AssistantOptions::config() const {
    return {QUrl(m_address->text().trimmed()), m_model->currentText().trimmed(), m_limit->value(),
            m_timeout->value(), m_pictures->isChecked()};
}

bool AssistantOptions::save(Settings& settings) {
    const auto c = config();
    if (!m_address->text().trimmed().isEmpty()) {
        if (const auto why = c.problem(false); !why.isEmpty()) {
            QMessageBox::warning(this, tr("Assistant"), why);
            return false;
        }
        if (m_key->isModified() && !assistant::saveKey(c.base, m_key->text().toUtf8())) {
            QMessageBox::warning(this, tr("Assistant"), tr("Cannot store the key. Check your account permissions."));
            return false;
        }
    }
    if (m_reset->isChecked()) c.remember(settings, 0);
    c.write(settings);
    return true;
}

void AssistantOptions::test() {
    m_test->setEnabled(false);
    m_status->setText(tr("Checking the server…"));
    m_connection.models(config(), m_key->text().toUtf8(), [this](QStringList models, QString error) {
        m_test->setEnabled(true);
        if (!error.isEmpty()) {
            m_status->setText(error + tr(" You can also enter the model name yourself."));
            return;
        }
        const auto name = m_model->currentText();
        m_model->clear();
        m_model->addItems(models);
        if (!name.isEmpty()) m_model->setCurrentText(name);
        m_status->setText(tr("Connected. Models listed: %1.").arg(models.size()));
    });
}

} // namespace bl::ui
