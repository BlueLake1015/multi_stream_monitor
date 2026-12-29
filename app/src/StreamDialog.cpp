#include "StreamDialog.h"

#include "RulesEditor.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

StreamDialog::StreamDialog(const StreamConfig &config, const msm::AlarmRules &standard, QWidget *parent)
    : QDialog(parent), config_(config), address_(new QLineEdit(config.url)), name_(new QLineEdit(config.name)), options_(new QLineEdit(config.options)),
      services_(new QListWidget), lookUp_(new QPushButton(tr("Find services"))), message_(new QLabel), track_(new QSpinBox),
      loop_(new QCheckBox(tr("Repeat files"))), ownRules_(new QCheckBox(tr("Limits only for this stream"))), rules_(new RulesEditor)
{
    const bool adding = config.id.isEmpty();
    setWindowTitle(adding ? tr("Add stream") : tr("Stream properties"));
    resize(640, 560);

    auto *browse = new QPushButton(tr("File…"));
    auto *addressRow = new QHBoxLayout;
    addressRow->addWidget(address_);
    addressRow->addWidget(browse);
    address_->setPlaceholderText(QStringLiteral("udp://239.1.1.1:1234"));
    address_->setMinimumWidth(380);
    auto *hint = new QLabel(tr("udp://interface@group:port, rtp://, srt://, https:// (HLS, DASH, TS), rtsp://, rtmp://, a file, "
                               "or a device such as v4l2:/dev/video0 and lavfi:testsrc2"));
    hint->setWordWrap(true);
    hint->setEnabled(false);
    name_->setPlaceholderText(tr("Name of the service"));
    options_->setPlaceholderText(tr("user_agent=…  rtsp_transport=udp"));
    options_->setToolTip(tr("Options for FFmpeg's protocols and formats: key=value, separated by spaces"));
    track_->setRange(1, 32);
    track_->setValue(config.audioTrack + 1);
    track_->setToolTip(tr("The track that is heard, and watched by the audio alarms"));
    loop_->setChecked(config.loop);
    services_->setSelectionMode(adding ? QAbstractItemView::NoSelection : QAbstractItemView::SingleSelection);
    message_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    auto *general = new QWidget;
    auto *form = new QFormLayout(general);
    form->addRow(tr("Address"), addressRow);
    form->addRow(QString(), hint);
    form->addRow(tr("Name"), name_);
    auto *serviceBox = new QVBoxLayout;
    serviceBox->addWidget(services_);
    auto *lookRow = new QHBoxLayout;
    lookRow->addWidget(lookUp_);
    lookRow->addWidget(message_, 1);
    serviceBox->addLayout(lookRow);
    form->addRow(tr("Service"), serviceBox);
    form->addRow(tr("Audio track"), track_);
    form->addRow(tr("FFmpeg options"), options_);
    form->addRow(QString(), loop_);

    auto *alarms = new QWidget;
    auto *alarmLayout = new QVBoxLayout(alarms);
    alarmLayout->addWidget(ownRules_);
    alarmLayout->addWidget(rules_);
    rules_->setRules(config.ownRules ? config.rules : standard);
    ownRules_->setChecked(config.ownRules);
    rules_->setEnabled(config.ownRules);
    connect(ownRules_, &QCheckBox::toggled, rules_, &QWidget::setEnabled);

    auto *tabs = new QTabWidget;
    tabs->addTab(general, tr("General"));
    tabs->addTab(alarms, tr("Alarms"));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(tabs);
    layout->addWidget(buttons);

    showServices({}, {});
    const auto validate = [this, buttons] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!address_->text().trimmed().isEmpty());
        lookUp_->setEnabled(!address_->text().trimmed().isEmpty() && !finder_);
    };
    connect(address_, &QLineEdit::textChanged, this, validate);
    connect(address_, &QLineEdit::textEdited, this, [this] {
        config_.program = 0;
        showServices({}, {});
    });
    validate();
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Open file"), address_->text());
        if (!path.isEmpty()) {
            config_.program = 0;
            address_->setText(path);
            showServices({}, {});
        }
    });
    connect(lookUp_, &QPushButton::clicked, this, &StreamDialog::lookUp);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void StreamDialog::lookUp()
{
    lookUp_->setEnabled(false);
    message_->setText(tr("Looking…"));
    finder_ = new ServiceFinder(address_->text().trimmed(), options_->text(), this);
    connect(finder_, &ServiceFinder::finished, this, [this](const std::vector<msm::ProgramInfo> &services, const QString &error) {
        finder_ = nullptr;
        lookUp_->setEnabled(true);
        showServices(services, error);
    });
}

void StreamDialog::showServices(const std::vector<msm::ProgramInfo> &services, const QString &error)
{
    const bool adding = config_.id.isEmpty();
    message_->setToolTip(error);
    message_->setText(!error.isEmpty() ? error : services.empty() ? QString() : services.size() == 1 ? tr("1 service") : tr("%1 services").arg(services.size()));
    services_->clear();
    const auto add = [&](int program, const QString &text) {
        auto *item = new QListWidgetItem(text, services_);
        item->setData(Qt::UserRole, program);
        if (adding)
            item->setCheckState(program || services.empty() ? Qt::Checked : Qt::Unchecked);
        else if (program == config_.program)
            services_->setCurrentItem(item);
    };
    add(0, tr("Automatic: the first one with video"));
    bool known = !config_.program;
    for (const msm::ProgramInfo &s : services) {
        if (!s.id)
            continue;
        known |= s.id == config_.program;
        add(s.id, QStringLiteral("%1  %2  (%3)").arg(s.id).arg(QString::fromStdString(s.name), QString::fromStdString(s.description)));
    }
    if (!known)
        add(config_.program, tr("%1 (chosen before)").arg(config_.program));
}

QList<StreamConfig> StreamDialog::result() const
{
    StreamConfig base = config_;
    base.url = address_->text().trimmed();
    base.name = name_->text().trimmed();
    base.options = options_->text().simplified();
    base.audioTrack = track_->value() - 1;
    base.loop = loop_->isChecked();
    base.ownRules = ownRules_->isChecked();
    if (base.ownRules)
        base.rules = rules_->rules();
    if (!config_.id.isEmpty()) {
        if (const QListWidgetItem *item = services_->currentItem())
            base.program = item->data(Qt::UserRole).toInt();
        return {base};
    }
    QList<StreamConfig> all;
    for (int i = 0; i < services_->count(); ++i) {
        if (services_->item(i)->checkState() != Qt::Checked)
            continue;
        StreamConfig one = base;
        one.id = StreamConfig::newId();
        one.program = services_->item(i)->data(Qt::UserRole).toInt();
        all.append(one);
    }
    if (all.size() > 1)
        for (StreamConfig &one : all)
            one.name.clear(); // each has the name of its service
    return all;
}
