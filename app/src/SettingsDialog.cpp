#include "SettingsDialog.h"

#include "Notifier.h"
#include "RulesEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

void SettingsDialog::check(QFormLayout *form, const QString &text, bool &value, const QString &help)
{
    auto *box = new QCheckBox(text);
    box->setChecked(value);
    box->setToolTip(help);
    connect(box, &QCheckBox::toggled, this, [&value](bool on) { value = on; });
    form->addRow(box);
}

void SettingsDialog::number(QFormLayout *form, const QString &text, int &value, int least, int most, const QString &unit)
{
    auto *box = new QSpinBox;
    box->setRange(least, most);
    box->setValue(value);
    if (!unit.isEmpty())
        box->setSuffix(QStringLiteral(" ") + unit);
    connect(box, &QSpinBox::valueChanged, this, [&value](int v) { value = v; });
    form->addRow(text, box);
}

void SettingsDialog::line(QFormLayout *form, const QString &text, QString &value, bool secret)
{
    auto *edit = new QLineEdit(value);
    if (secret)
        edit->setEchoMode(QLineEdit::Password);
    connect(edit, &QLineEdit::textChanged, this, [&value, secret](const QString &t) { value = secret ? t : t.trimmed(); });
    form->addRow(text, edit);
}

void SettingsDialog::choice(QFormLayout *form, const QString &text, int &value, const QStringList &names)
{
    auto *box = new QComboBox;
    box->addItems(names);
    box->setCurrentIndex(value);
    connect(box, &QComboBox::currentIndexChanged, this, [&value](int v) { value = v; });
    form->addRow(text, box);
}

void SettingsDialog::severity(QFormLayout *form, const QString &text, msm::Severity &value)
{
    QComboBox *box = makeSeverityBox(value);
    connect(box, &QComboBox::currentIndexChanged, this, [&value](int v) { value = msm::Severity(v); });
    form->addRow(text, box);
}

SettingsDialog::SettingsDialog(const Workspace &workspace, const AppSettings &settings, QWidget *parent)
    : QDialog(parent), workspace_(workspace), settings_(settings), rules_(new RulesEditor)
{
    setWindowTitle(tr("Settings"));
    resize(680, 620);
    auto *tabs = new QTabWidget;
    const auto page = [&](const QString &title) {
        auto *content = new QWidget;
        auto *box = new QVBoxLayout(content);
        auto *scroll = new QScrollArea;
        scroll->setWidget(content);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        tabs->addTab(scroll, title);
        return box;
    };
    const auto group = [&](QVBoxLayout *box, const QString &title) {
        auto *g = new QGroupBox(title);
        box->addWidget(g);
        return new QFormLayout(g);
    };

    auto *alarms = new QWidget;
    auto *alarmBox = new QVBoxLayout(alarms);
    rules_->setRules(workspace.rules);
    alarmBox->addWidget(rules_);
    auto *standard = new QPushButton(tr("Restore standard limits"));
    connect(standard, &QPushButton::clicked, this, [this] { rules_->setRules({}); });
    alarmBox->addWidget(standard, 0, Qt::AlignLeft);
    tabs->addTab(alarms, tr("Alarms"));

    auto *notify = page(tr("Notifications"));
    QFormLayout *f = group(notify, tr("Sound"));
    check(f, tr("Beep until the alarm is acknowledged"), settings_.sound);
    severity(f, tr("From"), settings_.soundFrom);
    f = group(notify, tr("Messages"));
    severity(f, tr("Send from"), settings_.notifyFrom);
    f = group(notify, tr("E-mail"));
    check(f, tr("Send e-mail"), settings_.mail.enabled);
    line(f, tr("Server"), settings_.mail.host);
    number(f, tr("Port"), settings_.mail.port, 1, 65535);
    choice(f, tr("Security"), settings_.mail.security, {tr("None"), QStringLiteral("STARTTLS"), QStringLiteral("TLS")});
    line(f, tr("User"), settings_.mail.user);
    line(f, tr("Password"), settings_.mail.password, true);
    line(f, tr("From"), settings_.mail.from);
    line(f, tr("To"), settings_.mail.to);
    auto *test = new QPushButton(tr("Send a test mail"));
    auto *result = new QLabel;
    result->setWordWrap(true);
    connect(test, &QPushButton::clicked, this, [this, test, result] {
        test->setEnabled(false);
        result->setText(tr("Sending…"));
        auto *job = new MailJob(settings_.mail, tr("[Monitor] Test"), tr("This is a test of Multi Stream Monitor."), this);
        connect(job, &MailJob::finished, this, [test, result](const QString &error) {
            test->setEnabled(true);
            result->setText(error.isEmpty() ? tr("Sent") : error);
        });
    });
    f->addRow(test, result);
    f = group(notify, tr("SNMP traps (version 2c)"));
    check(f, tr("Send traps"), settings_.snmp.enabled);
    line(f, tr("Receiver"), settings_.snmp.host);
    number(f, tr("Port"), settings_.snmp.port, 1, 65535);
    line(f, tr("Community"), settings_.snmp.community);
    f = group(notify, tr("Web hook"));
    check(f, tr("Send a JSON message with HTTP POST"), settings_.hook.enabled);
    line(f, tr("Address"), settings_.hook.url);
    notify->addStretch();

    auto *decoding = page(tr("Decoding"));
    f = group(decoding, tr("Decoding"));
    choice(f, tr("Quality"), workspace_.decoding.mode, {tr("Full"), tr("Faster: less filtering"), tr("Only key pictures: least load")});
    check(f, tr("Decode with the GPU where possible"), workspace_.decoding.hardware);
    check(f, tr("Deinterlace"), workspace_.decoding.deinterlace);
    number(f, tr("Delay of live streams"), workspace_.decoding.latencyMs, 100, 10000, QStringLiteral("ms"));
    f = group(decoding, tr("Tiles"));
    check(f, tr("Fill tiles completely, without keeping the aspect ratio"), workspace_.display.stretch);
    check(f, tr("Level meters for all audio tracks"), workspace_.display.allTracks);
    check(f, tr("Play the sound of the enlarged tile"), workspace_.display.soundFollowsZoom);
    decoding->addStretch();

    auto *files = page(tr("Files and web"));
    f = group(files, tr("Files"));
    auto *folder = new QLineEdit(settings_.folder);
    connect(folder, &QLineEdit::textChanged, this, [this](const QString &t) { settings_.folder = t.trimmed(); });
    auto *browse = new QPushButton(tr("Browse…"));
    connect(browse, &QPushButton::clicked, this, [this, folder] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Folder for recordings"), folder->text());
        if (!path.isEmpty())
            folder->setText(path);
    });
    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(folder);
    folderRow->addWidget(browse);
    f->addRow(tr("Recordings and pictures"), folderRow);
    check(f, tr("Save a picture for every new alarm"), settings_.alarmPictures);
    check(f, tr("Write events to a CSV file per day"), settings_.logFiles, AppSettings::dataDirectory());
    f = group(files, tr("Web view"));
    check(f, tr("Show the wall in web browsers"), settings_.web.enabled);
    number(f, tr("Port"), settings_.web.port, 1, 65535);
    check(f, tr("Also from other computers"), settings_.web.everywhere, tr("Without encryption: use it only in a network that you trust"));
    line(f, tr("Password for user \"monitor\""), settings_.web.password, true);
    files->addStretch();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(tabs);
    layout->addWidget(buttons);
}

void SettingsDialog::apply(Workspace &workspace, AppSettings &settings) const
{
    workspace.rules = rules_->rules();
    workspace.decoding = workspace_.decoding;
    workspace.display = workspace_.display;
    settings = settings_;
}
