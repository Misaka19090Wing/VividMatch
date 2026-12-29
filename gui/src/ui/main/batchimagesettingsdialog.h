#ifndef BATCHIMAGESETTINGSDIALOG_H
#define BATCHIMAGESETTINGSDIALOG_H

#include <QDialog>

#include "batchcompareworker.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QSpinBox;

class BatchImageSettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit BatchImageSettingsDialog(const BatchCompareOptions& options,
                                      bool minimizeToTray,
                                      QWidget* parent = nullptr);

    BatchCompareOptions options() const;
    bool minimizeToTray() const;

private:
    void updateEnabledState();

    QComboBox* m_method;
    QDoubleSpinBox* m_threshold;
    QSpinBox* m_discard;
    QCheckBox* m_fastCheck;
    QDoubleSpinBox* m_prefilter;
    QCheckBox* m_lowPriority;
    QCheckBox* m_minimize;
};

#endif // BATCHIMAGESETTINGSDIALOG_H
