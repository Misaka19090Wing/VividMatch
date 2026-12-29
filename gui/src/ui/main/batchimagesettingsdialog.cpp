#include "batchimagesettingsdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>
#include <QVBoxLayout>

BatchImageSettingsDialog::BatchImageSettingsDialog(const BatchCompareOptions& options,
                                                   bool minimizeToTray,
                                                   QWidget* parent)
    : QDialog(parent)
    , m_method(new QComboBox(this))
    , m_threshold(new QDoubleSpinBox(this))
    , m_discard(new QSpinBox(this))
    , m_fastCheck(new QCheckBox(this))
    , m_prefilter(new QDoubleSpinBox(this))
    , m_lowPriority(new QCheckBox(this))
    , m_minimize(new QCheckBox(this))
{
    setWindowTitle(tr("Batch image advanced settings"));
    setMinimumWidth(520);

    m_method->addItem(tr("Standard"));
    m_method->addItem(tr("Fast"));
    m_method->addItem(tr("Custom"));
    m_method->setCurrentIndex(qBound(0, options.method, 2));

    m_threshold->setRange(50.0, 99.0);
    m_threshold->setDecimals(2);
    m_threshold->setSingleStep(1.0);
    m_threshold->setSuffix(QStringLiteral("%"));
    m_threshold->setValue(options.threshold * 100.0);

    m_discard->setRange(0, 15);
    m_discard->setValue(qBound(0, options.discardBlocks, 15));

    m_fastCheck->setText(tr("Use fast signature prefilter"));
    m_fastCheck->setChecked(options.fastMode);

    m_prefilter->setRange(50.0, 99.0);
    m_prefilter->setDecimals(2);
    m_prefilter->setSingleStep(1.0);
    m_prefilter->setSuffix(QStringLiteral("%"));
    m_prefilter->setValue(options.fastPrefilter * 100.0);

    m_lowPriority->setText(tr("Run at low priority (slower, lower CPU impact)"));
    m_lowPriority->setChecked(options.lowPriority);
    m_minimize->setText(tr("Minimize to tray when comparison starts"));
    m_minimize->setChecked(minimizeToTray);

    QFormLayout* form = new QFormLayout;
    form->addRow(tr("Comparison method"), m_method);
    form->addRow(tr("Match threshold"), m_threshold);
    form->addRow(tr("Discard worst blocks"), m_discard);
    form->addRow(QString(), m_fastCheck);
    form->addRow(tr("Fast prefilter threshold"), m_prefilter);
    form->addRow(QString(), m_lowPriority);
    form->addRow(QString(), m_minimize);

    QLabel* hint = new QLabel(tr(
        "Fast mode decodes at half resolution and skips pairs whose compact signature is "
        "below the prefilter threshold, which is faster but can miss similar images. "
        "Custom lets you set all of the parameters yourself."), this);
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
    connect(m_fastCheck, &QCheckBox::toggled, this,
            [this](bool) { updateEnabledState(); });
    updateEnabledState();
}

void BatchImageSettingsDialog::updateEnabledState()
{
    const int method = m_method->currentIndex();
    const bool custom = method == 2;
    m_discard->setEnabled(custom);
    m_fastCheck->setEnabled(custom);
    if (method == 1) {
        m_fastCheck->setChecked(true);
        m_discard->setValue(4);
        m_prefilter->setValue(80.0);
    } else if (method == 0) {
        m_fastCheck->setChecked(false);
        m_discard->setValue(4);
        m_prefilter->setValue(80.0);
    }
    m_prefilter->setEnabled(custom && m_fastCheck->isChecked());
}

BatchCompareOptions BatchImageSettingsDialog::options() const
{
    BatchCompareOptions result;
    result.method = m_method->currentIndex();
    result.threshold = m_threshold->value() / 100.0;
    result.lowPriority = m_lowPriority->isChecked();

    if (result.method == 0) {
        result.discardBlocks = 4;
        result.fastMode = false;
        result.fastPrefilter = 0.80;
    } else if (result.method == 1) {
        result.discardBlocks = 4;
        result.fastMode = true;
        result.fastPrefilter = 0.80;
    } else {
        result.discardBlocks = m_discard->value();
        result.fastMode = m_fastCheck->isChecked();
        result.fastPrefilter = m_prefilter->value() / 100.0;
    }
    return result;
}

bool BatchImageSettingsDialog::minimizeToTray() const
{
    return m_minimize->isChecked();
}
