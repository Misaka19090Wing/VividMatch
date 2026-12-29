#ifndef VIDEOBATCHSETTINGSDIALOG_H
#define VIDEOBATCHSETTINGSDIALOG_H

#include <QDialog>

#include "videobatchpage.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QSpinBox;

class VideoBatchSettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit VideoBatchSettingsDialog(const VideoBatchOptions& options,
                                      bool minimizeToTray,
                                      QWidget* parent = nullptr);

    VideoBatchOptions options() const;
    bool minimizeToTray() const;

private:
    void updateEnabledState();

    QComboBox* m_method;
    QDoubleSpinBox* m_frameThreshold;
    QDoubleSpinBox* m_signatureThreshold;
    QSpinBox* m_workers;
    QDoubleSpinBox* m_samplesPerSecond;
    QCheckBox* m_audio;
    QCheckBox* m_lowPriority;
    QCheckBox* m_minimize;
};

#endif // VIDEOBATCHSETTINGSDIALOG_H
