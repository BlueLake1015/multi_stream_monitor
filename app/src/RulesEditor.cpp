#include "RulesEditor.h"

#include "Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHeaderView>
#include <QWheelEvent>

namespace {

// In a table the wheel has to scroll, not to change limits by accident
template <typename Base> class Calm : public Base {
public:
    using Base::Base;

protected:
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
};

QDoubleSpinBox *makeSeconds(QWidget *parent)
{
    auto *box = new Calm<QDoubleSpinBox>(parent);
    box->setRange(0, 3600);
    box->setDecimals(1);
    box->setSuffix(QStringLiteral(" s"));
    return box;
}

} // namespace

QComboBox *makeSeverityBox(msm::Severity severity)
{
    auto *box = new Calm<QComboBox>;
    for (int i = 0; i < 4; ++i) {
        QPixmap mark(10, 10);
        mark.fill(Theme::severityColor(msm::Severity(i)));
        box->addItem(QIcon(mark), Theme::severityName(msm::Severity(i)));
    }
    box->setCurrentIndex(int(severity));
    return box;
}

RulesEditor::RulesEditor(QWidget *parent) : QTableWidget(msm::kAlarms, 5, parent)
{
    setHorizontalHeaderLabels({tr("Alarm"), tr("Severity"), tr("Limit"), tr("Raise after"), tr("End after")});
    verticalHeader()->hide();
    verticalHeader()->setDefaultSectionSize(30);
    horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    setSelectionMode(QAbstractItemView::NoSelection);
    setShowGrid(false);
    for (int i = 0; i < msm::kAlarms; ++i) {
        const msm::AlarmInfo &info = msm::alarmInfo(msm::AlarmType(i));
        Row &row = rows_[size_t(i)];
        row = {};
        row.enabled = new QCheckBox(QLatin1String(info.title));
        row.enabled->setToolTip(QLatin1String(info.help));
        setCellWidget(i, 0, row.enabled);
        row.severity = makeSeverityBox(info.standard.severity);
        setCellWidget(i, 1, row.severity);
        if (info.thresholdUnit[0]) {
            row.threshold = new Calm<QDoubleSpinBox>;
            row.threshold->setRange(info.minimum, info.maximum);
            row.threshold->setDecimals(info.counted || info.maximum > 1000 ? 0 : 1);
            row.threshold->setSuffix(QStringLiteral(" ") + QLatin1String(info.thresholdUnit));
            setCellWidget(i, 2, row.threshold);
        }
        if (!info.counted) {
            row.raise = makeSeconds(nullptr);
            setCellWidget(i, 3, row.raise);
        }
        row.clear = makeSeconds(nullptr);
        setCellWidget(i, 4, row.clear);
        const auto enable = [row](bool on) {
            for (QWidget *w : std::initializer_list<QWidget *>{row.severity, row.threshold, row.raise, row.clear})
                if (w)
                    w->setEnabled(on);
        };
        connect(row.enabled, &QCheckBox::toggled, this, enable);
    }
    setRules({});
}

void RulesEditor::setRules(const msm::AlarmRules &rules)
{
    for (size_t i = 0; i < rows_.size(); ++i) {
        const Row &row = rows_[i];
        row.enabled->setChecked(!rules[i].enabled); // so that toggled() comes in any case
        row.enabled->setChecked(rules[i].enabled);
        row.severity->setCurrentIndex(int(rules[i].severity));
        if (row.threshold)
            row.threshold->setValue(rules[i].threshold);
        if (row.raise)
            row.raise->setValue(rules[i].raiseAfter);
        row.clear->setValue(rules[i].clearAfter);
    }
}

msm::AlarmRules RulesEditor::rules() const
{
    msm::AlarmRules rules;
    for (size_t i = 0; i < rows_.size(); ++i) {
        const Row &row = rows_[i];
        rules[i].enabled = row.enabled->isChecked();
        rules[i].severity = msm::Severity(row.severity->currentIndex());
        if (row.threshold)
            rules[i].threshold = row.threshold->value();
        if (row.raise)
            rules[i].raiseAfter = row.raise->value();
        rules[i].clearAfter = row.clear->value();
    }
    return rules;
}
