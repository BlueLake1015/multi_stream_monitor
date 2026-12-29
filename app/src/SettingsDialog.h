#pragma once

#include "AppSettings.h"
#include "Workspace.h"

#include <QDialog>

#include <functional>
#include <vector>

class RulesEditor;
class QFormLayout;

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    SettingsDialog(const Workspace &workspace, const AppSettings &settings, QWidget *parent);
    // Writes what was entered into both
    void apply(Workspace &workspace, AppSettings &settings) const;

private:
    void check(QFormLayout *form, const QString &text, bool &value, const QString &help = {});
    void number(QFormLayout *form, const QString &text, int &value, int least, int most, const QString &unit = {});
    void line(QFormLayout *form, const QString &text, QString &value, bool secret = false);
    void choice(QFormLayout *form, const QString &text, int &value, const QStringList &names);
    void severity(QFormLayout *form, const QString &text, msm::Severity &value);

    // The widgets work on copies
    Workspace workspace_;
    AppSettings settings_;
    RulesEditor *rules_;
};
