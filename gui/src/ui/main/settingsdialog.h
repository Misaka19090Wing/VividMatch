#ifndef SETTINGSDIALOG_H
#define SETTINGSDIALOG_H

#include <QDialog>

class QCheckBox;

class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SettingsDialog(bool loggingEnabled, QWidget* parent = nullptr);

    bool loggingEnabled() const;

private:
    QCheckBox* m_logging;
};

#endif // SETTINGSDIALOG_H
