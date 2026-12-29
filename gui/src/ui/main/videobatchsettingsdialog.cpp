#include "videobatchsettingsdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>
#include <QVBoxLayout>

VideoBatchSettingsDialog::VideoBatchSettingsDialog(const VideoBatchOptions& options,
                                                   bool minimizeToTray,
                                                   QWidget* parent)
    : QDialog(parent)
    , m_method(new QComboBox(this))
    , m_frameThreshold(new QDoubleSpinBox(this))
    , m_signatureThreshold(new QDoubleSpinBox(this))
    , m_workers(new QSpinBox(this))
    , m_samplesPerSecond(new QDoubleSpinBox(this))
    , m_audio(new QCheckBox(this))
    , m_lowPriority(new QCheckBox(this))
    , m_minimize(new QCheckBox(this))
{
    setWindowTitle(tr("Batch video advanced settings"));
    setMinimumWidth(520);

    m_method->addItem(tr("Standard"));
    m_method->addItem(tr("Fast"));
    m_method->addItem(tr("Custom"));
    m_method->setCurrentIndex(qBound(0, options.method, 2));

    for (QDoubleSpinBox* spin : {m_frameThreshold, m_signatureThreshold}) {
        spin->setRange(50.0, 99.0);
        spin->setDecimals(2);
        spin->setSingleStep(1.0);
        spin->setSuffix(QStringLiteral("%"));
    }
    m_frameThreshold->setValue(options.frameThreshold * 100.0);
    m_signatureThreshold->setValue(options.signatureThreshold * 100.0);

    m_workers->setRange(1, 16);
    m_workers->setValue(static_cast<int>(qBound(1u, options.workers, 16u)));

    m_samplesPerSecond->setRange(0.25, 2.0);
    m_samplesPerSecond->setDecimals(2);
    m_samplesPerSecond->setSingleStep(0.25);
    m_samplesPerSecond->setValue(options.samplesPerSecond);

    m_audio->setText(tr("Compare the audio track"));
    m_audio->setChecked(options.audioEnabled);
    m_lowPriority->setText(tr("Run at low priority (slower, lower CPU impact)"));
    m_lowPriority->setChecked(options.lowPriority);
    m_minimize->setText(tr("Minimize to tray when comparison starts"));
    m_minimize->setChecked(minimizeToTray);

    QFormLayout* form = new QFormLayout;
    form->addRow(tr("Comparison method"), m_method);
    form->addRow(tr("Frame threshold"), m_frameThreshold);
    form->addRow(tr("Signature threshold"), m_signatureThreshold);
    form->addRow(tr("Worker threads"), m_workers);
    form->addRow(tr("Frames sampled per second"), m_samplesPerSecond);
    form->addRow(QString(), m_audio);
    form->addRow(QString(), m_lowPriority);
    form->addRow(QString(), m_minimize);

    QLabel* hint = new QLabel(
        tr("Fast mode samples half as many frames, raises the signature threshold and "
           "skips the audio layer, which is faster but can miss matches. Custom lets "
           "you set all of the parameters yourself."),
        this);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color:#6b7280;"));

    QDialogButtonBox* buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    QVBoxLayout* root = new QVBoxLayout(this);
    root->addLayout(form);
    root->addWidget(hint);
    root->addWidget(buttons);

    connect(m_method, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateEnabledState(); });
    updateEnabledState();
}

void VideoBatchSettingsDialog::updateEnabledState()
{
    const int method = m_method->currentIndex();
    const bool custom = method == 2;
    m_frameThreshold->setEnabled(custom);
    m_signatureThreshold->setEnabled(custom);
    m_workers->setEnabled(custom);
    m_samplesPerSecond->setEnabled(custom);
    m_audio->setEnabled(custom);
    if (method == 0) {
        m_frameThreshold->setValue(78.0);
        m_signatureThreshold->setValue(85.0);
        m_workers->setValue(4);
        m_samplesPerSecond->setValue(1.0);
        m_audio->setChecked(true);
    } else if (method == 1) {
        m_frameThreshold->setValue(78.0);
        m_signatureThreshold->setValue(90.0);
        m_workers->setValue(4);
        m_samplesPerSecond->setValue(0.5);
        m_audio->setChecked(false);
    }
}

VideoBatchOptions VideoBatchSettingsDialog::options() const
{
    VideoBatchOptions result;
    result.method = m_method->currentIndex();
    result.frameThreshold = m_frameThreshold->value() / 100.0;
    result.signatureThreshold = m_signatureThreshold->value() / 100.0;
    result.lowPriority = m_lowPriority->isChecked();

    if (result.method == 0) {
        result.workers = 4;
        result.samplesPerSecond = 1.0;
        result.audioEnabled = true;
    } else if (result.method == 1) {
        result.workers = 4;
        result.samplesPerSecond = 0.5;
        result.audioEnabled = false;
    } else {
        result.workers = static_cast<unsigned>(m_workers->value());
        result.samplesPerSecond = m_samplesPerSecond->value();
        result.audioEnabled = m_audio->isChecked();
    }
    return result;
}

bool VideoBatchSettingsDialog::minimizeToTray() const
{
    return m_minimize->isChecked();
}
