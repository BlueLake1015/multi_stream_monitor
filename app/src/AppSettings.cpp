#include "AppSettings.h"

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

QString AppSettings::dataDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
}

static QString settingsFile()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath(QStringLiteral("settings.ini"));
}

AppSettings AppSettings::load()
{
    AppSettings a;
    const QSettings s(settingsFile(), QSettings::IniFormat);
    const auto severity = [&](const char *key, msm::Severity standard) {
        return msm::Severity(std::clamp(s.value(QLatin1String(key), int(standard)).toInt(), 0, 3));
    };
    const auto port = [&](const char *key, int standard) { return std::clamp(s.value(QLatin1String(key), standard).toInt(), 1, 65535); };
    a.sound = s.value("alarm/sound", a.sound).toBool();
    a.soundFrom = severity("alarm/soundFrom", a.soundFrom);
    a.notifyFrom = severity("alarm/notifyFrom", a.notifyFrom);
    a.alarmPictures = s.value("alarm/pictures", a.alarmPictures).toBool();
    a.mail = {s.value("mail/enabled").toBool(), s.value("mail/host").toString(), port("mail/port", 587),
              std::clamp(s.value("mail/security", Mail::StartTls).toInt(), 0, 2), s.value("mail/user").toString(),
              s.value("mail/password").toString(), s.value("mail/from").toString(), s.value("mail/to").toString()};
    a.snmp = {s.value("snmp/enabled").toBool(), s.value("snmp/host").toString(), port("snmp/port", 162),
              s.value("snmp/community", a.snmp.community).toString()};
    a.hook = {s.value("hook/enabled").toBool(), s.value("hook/url").toString()};
    a.web = {s.value("web/enabled").toBool(), port("web/port", 8090), s.value("web/everywhere").toBool(), s.value("web/password").toString()};
    a.logFiles = s.value("files/log", true).toBool();
    const QString pictures = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    a.folder = s.value("files/folder", QDir(pictures.isEmpty() ? QDir::homePath() : pictures).filePath(QStringLiteral("MultiStreamMonitor"))).toString();
    return a;
}

void AppSettings::save() const
{
    const QString path = settingsFile();
    QSettings s(path, QSettings::IniFormat);
    s.setValue("alarm/sound", sound);
    s.setValue("alarm/soundFrom", int(soundFrom));
    s.setValue("alarm/notifyFrom", int(notifyFrom));
    s.setValue("alarm/pictures", alarmPictures);
    s.setValue("mail/enabled", mail.enabled);
    s.setValue("mail/host", mail.host);
    s.setValue("mail/port", mail.port);
    s.setValue("mail/security", mail.security);
    s.setValue("mail/user", mail.user);
    s.setValue("mail/password", mail.password);
    s.setValue("mail/from", mail.from);
    s.setValue("mail/to", mail.to);
    s.setValue("snmp/enabled", snmp.enabled);
    s.setValue("snmp/host", snmp.host);
    s.setValue("snmp/port", snmp.port);
    s.setValue("snmp/community", snmp.community);
    s.setValue("hook/enabled", hook.enabled);
    s.setValue("hook/url", hook.url);
    s.setValue("web/enabled", web.enabled);
    s.setValue("web/port", web.port);
    s.setValue("web/everywhere", web.everywhere);
    s.setValue("web/password", web.password);
    s.setValue("files/log", logFiles);
    s.setValue("files/folder", folder);
    s.sync();
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner); // there are passwords in it
}
