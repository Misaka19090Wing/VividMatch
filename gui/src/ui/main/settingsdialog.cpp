#include "settingsdialog.h"

#include "applog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QVBoxLayout>

SettingsDialog::SettingsDialog(bool loggingEnabled, QWidget* parent)
    : QDialog(parent)
    , m_logging(new QCheckBox(tr("Enable logging"), this))
{
    setWindowTitle(tr("Settings"));
    setMinimumWidth(460);

    m_logging->setChecked(loggingEnabled);

    QLabel* pathLabel = new QLabel(
        tr("Log files are written to:\n%1").arg(applog::filePath()), this);
    pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pathLabel->setWordWrap(true);

    QLabel* hint = new QLabel(
        tr("Logging is off by default. When enabled, application and comparison "
           "events are appended to the file above. The log folder is created inside "
           "the application folder."),
        this);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color:#6b7280;"));

    QDialogButtonBox* buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    QVBoxLayout* root = new QVBoxLayout(this);
    root->addWidget(m_logging);
    root->addWidget(pathLabel);
    root->addWidget(hint);
    root->addStretch(1);
    root->addWidget(buttons);
}

bool SettingsDialog::loggingEnabled() const
{
    return m_logging->isChecked();
}
