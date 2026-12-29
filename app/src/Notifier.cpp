#include "Notifier.h"

#include "AudioOutput.h"
#include "EventLog.h"
#include "Theme.h"

#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QNetworkReply>
#include <QSslSocket>
#include <QUuid>

// ---- Mail -------------------------------------------------------------------------------

static QByteArray addressOf(const QString &text) // "Name <a@b>" or "a@b"
{
    QString address = text.trimmed();
    if (const auto open = address.lastIndexOf(QLatin1Char('<')); open >= 0)
        address = address.mid(open + 1).section(QLatin1Char('>'), 0, 0);
    return address.remove(QLatin1Char('\r')).remove(QLatin1Char('\n')).toUtf8();
}

MailJob::MailJob(const AppSettings::Mail &settings, const QString &subject, const QString &body, QObject *parent)
    : QObject(parent), settings_(settings), subject_(subject), body_(body),
      recipients_(settings.to.split(QLatin1Char(','), Qt::SkipEmptyParts)), socket_(new QSslSocket(this))
{
    connect(socket_, &QSslSocket::readyRead, this, &MailJob::read);
    connect(socket_, &QSslSocket::errorOccurred, this, [this] { finish(socket_->errorString()); });
    connect(socket_, &QSslSocket::encrypted, this, [this] {
        encrypted_ = true;
        if (step_ == Step::StartTls) { // introduce ourselves again, now in private
            step_ = Step::Hello;
            send("EHLO multistreammonitor");
        }
    });
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] { finish(QStringLiteral("The mail server does not answer")); });
    timeout_.start(30000);
    if (settings.security == AppSettings::Mail::Tls)
        socket_->connectToHostEncrypted(settings.host, quint16(settings.port));
    else
        socket_->connectToHost(settings.host, quint16(settings.port));
}

void MailJob::finish(const QString &error)
{
    if (done_)
        return;
    done_ = true;
    emit finished(error);
    deleteLater();
}

void MailJob::send(const QByteArray &line)
{
    socket_->write(line + "\r\n");
}

void MailJob::read()
{
    buffer_ += socket_->readAll();
    for (qsizetype end; !done_ && (end = buffer_.indexOf('\n')) >= 0;) {
        const QByteArray line = buffer_.left(end).trimmed();
        buffer_.remove(0, end + 1);
        if (line.size() >= 4 && line[3] == '-') // more lines follow
            continue;
        const int code = line.left(3).toInt();
        if (code >= 400 || code < 200) {
            if (step_ != Step::Quit)
                finish(QStringLiteral("The mail server said: %1").arg(QString::fromUtf8(line)));
            return;
        }
        reply(code);
    }
}

void MailJob::reply(int)
{
    const auto nextRecipient = [&] {
        step_ = Step::To;
        send("RCPT TO:<" + addressOf(recipients_.value(recipient_++)) + ">");
    };
    switch (step_) {
    case Step::Greeting:
        step_ = Step::Hello;
        send("EHLO multistreammonitor");
        break;
    case Step::Hello:
        if (settings_.security == AppSettings::Mail::StartTls && !encrypted_) {
            step_ = Step::StartTls;
            send("STARTTLS");
        } else if (!settings_.user.isEmpty()) {
            step_ = Step::Auth;
            send("AUTH PLAIN " + (QByteArray(1, '\0') + settings_.user.toUtf8() + '\0' + settings_.password.toUtf8()).toBase64());
        } else {
            step_ = Step::From;
            send("MAIL FROM:<" + addressOf(settings_.from) + ">");
        }
        break;
    case Step::StartTls:
        buffer_.clear(); // nothing that came before the encryption counts
        socket_->startClientEncryption();
        break;
    case Step::Auth:
        step_ = Step::From;
        send("MAIL FROM:<" + addressOf(settings_.from) + ">");
        break;
    case Step::From:
        nextRecipient();
        break;
    case Step::To:
        if (recipient_ < recipients_.size()) {
            nextRecipient();
        } else {
            step_ = Step::Data;
            send("DATA");
        }
        break;
    case Step::Data:
        step_ = Step::Body;
        socket_->write(message() + "\r\n.\r\n");
        break;
    case Step::Body:
        step_ = Step::Quit;
        send("QUIT");
        finish({});
        break;
    case Step::Quit:
        break;
    }
}

QByteArray MailJob::message() const
{
    const auto header = [](QString text) { return text.remove(QLatin1Char('\r')).remove(QLatin1Char('\n')).toUtf8(); };
    QByteArray m;
    m += "From: " + header(settings_.from) + "\r\n";
    m += "To: " + header(settings_.to) + "\r\n";
    m += "Subject: =?utf-8?B?" + header(subject_).toBase64() + "?=\r\n";
    m += "Date: " + QLocale::c().toString(QDateTime::currentDateTimeUtc(), QStringLiteral("ddd, dd MMM yyyy HH:mm:ss")).toUtf8() + " +0000\r\n";
    m += "Message-ID: <" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces) + "@multistreammonitor>\r\n";
    m += "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Transfer-Encoding: base64\r\n\r\n";
    const QByteArray body = body_.toUtf8().toBase64();
    for (qsizetype i = 0; i < body.size(); i += 76)
        m += body.mid(i, 76) + "\r\n";
    return m;
}

// ---- SNMP -------------------------------------------------------------------------------

namespace {

QByteArray element(char tag, const QByteArray &content)
{
    QByteArray length;
    if (content.size() < 128) {
        length = QByteArray(1, char(content.size()));
    } else {
        for (qsizetype n = content.size(); n; n >>= 8)
            length.prepend(char(n & 255));
        length.prepend(char(uint8_t(0x80 | length.size())));
    }
    return tag + length + content;
}

QByteArray integer(qint64 value, char tag = 0x02)
{
    QByteArray bytes;
    do {
        bytes.prepend(char(value & 255));
        value >>= 8;
    } while (value != 0 && value != -1);
    if (value == 0 && uint8_t(bytes[0]) & 0x80)
        bytes.prepend('\0');
    return element(tag, bytes);
}

QByteArray objectId(const QList<quint32> &numbers)
{
    QByteArray bytes(1, char(numbers[0] * 40 + numbers[1]));
    for (qsizetype i = 2; i < numbers.size(); ++i) {
        QByteArray part(1, char(numbers[i] & 127));
        for (quint32 n = numbers[i] >> 7; n; n >>= 7)
            part.prepend(char(uint8_t(0x80 | (n & 127))));
        bytes += part;
    }
    return element(0x06, bytes);
}

} // namespace

// SNMPv2c. The objects are below netSnmpPlaypen, which is meant for unregistered use:
// docs/NOTIFICATIONS.md lists them.
QByteArray Notifier::trap(const LogEvent &event, const QByteArray &community, quint32 upTime, qint32 requestId)
{
    const QList<quint32> base{1, 3, 6, 1, 4, 1, 8072, 9999, 9999, 7001};
    const auto below = [&](std::initializer_list<quint32> more) { return base + QList<quint32>(more); };
    const auto text = [](const QString &t) { return element(0x04, t.toUtf8().left(400)); };
    const auto binding = [](const QByteArray &id, const QByteArray &value) { return element(0x30, id + value); };
    const bool raised = event.kind == LogEvent::Kind::Raised;
    const QByteArray bindings =
        binding(objectId({1, 3, 6, 1, 2, 1, 1, 3, 0}), integer(upTime, 0x43)) +
        binding(objectId({1, 3, 6, 1, 6, 3, 1, 1, 4, 1, 0}), objectId(below({0, raised ? 1u : 2u}))) +
        binding(objectId(below({1, 1, 0})), text(event.stream)) +
        binding(objectId(below({1, 2, 0})), text(event.alarm)) +
        binding(objectId(below({1, 3, 0})), integer(int(event.severity))) +
        binding(objectId(below({1, 4, 0})), text(event.text)) +
        binding(objectId(below({1, 5, 0})), integer(qint64(event.seconds)));
    const QByteArray pdu = element('\xA7', integer(requestId) + integer(0) + integer(0) + element(0x30, bindings));
    return element(0x30, integer(1) + element(0x04, community) + pdu);
}

QByteArray Notifier::hookBody(const LogEvent &event)
{
    return QJsonDocument(QJsonObject{{"time", event.time.toUTC().toString(Qt::ISODateWithMs)},
                                     {"stream", event.stream},
                                     {"streamId", event.streamId},
                                     {"alarm", event.alarm},
                                     {"state", event.kind == LogEvent::Kind::Raised ? "raised" : "cleared"},
                                     {"severity", Theme::severityName(event.severity).toLower()},
                                     {"text", event.text},
                                     {"seconds", event.seconds}})
        .toJson(QJsonDocument::Compact);
}

// ---- Notifier ---------------------------------------------------------------------------

Notifier::Notifier(Monitor *monitor, QObject *parent) : QObject(parent), monitor_(monitor)
{
    upTime_.start();
    connect(monitor, &Monitor::ticked, this, &Notifier::updateSound);
    connect(monitor, &Monitor::logged, this, &Notifier::handle);
    mailTimer_.setSingleShot(true);
    connect(&mailTimer_, &QTimer::timeout, this, &Notifier::sendMail);
    network_.setTransferTimeout(15000);
}

void Notifier::setSettings(const AppSettings &settings)
{
    settings_ = settings;
    updateSound();
}

void Notifier::setSilenced(bool silenced)
{
    silenced_ = silenced;
    updateSound();
}

void Notifier::updateSound()
{
    monitor_->audio().setAlarmTone(settings_.sound && !silenced_ && monitor_->unacknowledged(settings_.soundFrom));
}

void Notifier::handle(const LogEvent &event)
{
    if (event.kind == LogEvent::Kind::Note || event.severity < settings_.notifyFrom)
        return;
    if (settings_.hook.enabled) {
        const QUrl url(settings_.hook.url);
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        QNetworkReply *reply = network_.post(request, hookBody(event));
        connect(reply, &QNetworkReply::finished, this, [this, reply] {
            if (reply->error() != QNetworkReply::NoError)
                emit failed(QStringLiteral("Web hook: %1").arg(reply->errorString()));
            reply->deleteLater();
        });
    }
    if (settings_.snmp.enabled) {
        const QByteArray packet = trap(event, settings_.snmp.community.toUtf8(), quint32(upTime_.elapsed() / 10), requestId_++);
        QHostInfo::lookupHost(settings_.snmp.host, this, [this, packet, port = quint16(settings_.snmp.port)](const QHostInfo &host) {
            if (host.addresses().isEmpty() || udp_.writeDatagram(packet, host.addresses().first(), port) < 0)
                emit failed(QStringLiteral("SNMP: %1").arg(host.addresses().isEmpty() ? host.errorString() : udp_.errorString()));
        });
    }
    if (settings_.mail.enabled) {
        mailEvents_.append(event);
        if (!mailTimer_.isActive())
            mailTimer_.start(10000);
    }
}

void Notifier::sendMail()
{
    if (mailEvents_.isEmpty())
        return;
    QString body;
    for (const LogEvent &e : std::as_const(mailEvents_))
        body += QStringLiteral("%1  %2  %3: %4%5\n")
                    .arg(e.time.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")), Theme::severityName(e.severity), e.stream, EventLog::textOf(e),
                         e.kind == LogEvent::Kind::Cleared ? QStringLiteral(" (lasted %1)").arg(formatSeconds(e.seconds)) : QString());
    const LogEvent &first = mailEvents_.first();
    const QString subject = mailEvents_.size() == 1
                                ? QStringLiteral("[Monitor] %1: %2").arg(first.stream, EventLog::textOf(first))
                                : QStringLiteral("[Monitor] %1 events, first %2: %3").arg(mailEvents_.size()).arg(first.stream, EventLog::textOf(first));
    mailEvents_.clear();
    auto *job = new MailJob(settings_.mail, subject, body, this);
    connect(job, &MailJob::finished, this, [this](const QString &error) {
        if (!error.isEmpty())
            emit failed(QStringLiteral("E-mail: %1").arg(error));
    });
}
