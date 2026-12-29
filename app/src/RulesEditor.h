#pragma once

#include "Alarm.h"

#include <QTableWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

// Table for editing alarm rules
class RulesEditor : public QTableWidget {
    Q_OBJECT

public:
    explicit RulesEditor(QWidget *parent = nullptr);
    void setRules(const msm::AlarmRules &rules);
    msm::AlarmRules rules() const;

private:
    struct Row {
        QCheckBox *enabled;
        QComboBox *severity;
        QDoubleSpinBox *threshold, *raise, *clear; // null where it makes no sense
    };
    std::array<Row, size_t(msm::kAlarms)> rows_;
};

QComboBox *makeSeverityBox(msm::Severity severity);
