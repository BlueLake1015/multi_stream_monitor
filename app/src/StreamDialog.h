#pragma once

#include "ServiceFinder.h"
#include "Workspace.h"

#include <QDialog>
#include <QPointer>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class RulesEditor;

// Adds streams, or changes one
class StreamDialog : public QDialog {
    Q_OBJECT

public:
    // Without an id in the config new streams are added
    StreamDialog(const StreamConfig &config, const msm::AlarmRules &standard, QWidget *parent);
    QList<StreamConfig> result() const; // one per chosen service

private:
    void lookUp();
    void showServices(const std::vector<msm::ProgramInfo> &services, const QString &error);

    StreamConfig config_;
    QLineEdit *address_, *name_, *options_;
    QListWidget *services_;
    QPushButton *lookUp_;
    QLabel *message_;
    QSpinBox *track_;
    QCheckBox *loop_, *ownRules_;
    RulesEditor *rules_;
    QPointer<ServiceFinder> finder_;
};
