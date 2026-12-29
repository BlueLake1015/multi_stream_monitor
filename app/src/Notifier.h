#pragma once

#include "AppSettings.h"
#include "Monitor.h"

#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QObject>
#include <QQueue>
#include <QTimer>
#include <QUdpSocket>

class QSslSocket;

// Sends one mail over SMTP and deletes itself
class MailJob : public QObject {
    Q_OBJECT

public:
    MailJob(const AppSettings::Mail &settings, const QString &subject, const QString &body, QObject *parent);

signals:
    void finished(const QString &error); // empty: sent

private:
    void read();
    void reply(int code);
    void send(const QByteArray &line);
    void finish(const QString &error);
    QByteArray message() const;

    enum class Step { Greeting, Hello, StartTls, Auth, From, To, Data, Body, Quit };
    const AppSettings::Mail settings_;
    const QString subject_, body_;
    QStringList recipients_;
    QSslSocket *socket_;
    Step step_ = Step::Greeting;
    bool encrypted_ = false, done_ = false;
    int recipient_ = 0;
    QByteArray buffer_;
    QTimer timeout_;
};

// Tells people and other systems about alarms: sound, mail, SNMP and HTTP
class Notifier : public QObject {
    Q_OBJECT

public:
    explicit Notifier(Monitor *monitor, QObject *parent = nullptr);

    void setSettings(const AppSettings &settings);
    void handle(const LogEvent &event);
    void setSilenced(bool silenced); // the sound, by the button in the tool bar

    static QByteArray trap(const LogEvent &event, const QByteArray &community, quint32 upTime, qint32 requestId);
    static QByteArray hookBody(const LogEvent &event);

signals:
    void failed(const QString &message);

private:
    void updateSound();
    void sendMail();

    Monitor *monitor_;
    AppSettings settings_;
    bool silenced_ = false;
    QNetworkAccessManager network_;
    QUdpSocket udp_;
    QElapsedTimer upTime_;
    qint32 requestId_ = 1;
    QList<LogEvent> mailEvents_; // several alarms at the same time make one mail
    QTimer mailTimer_;
};
