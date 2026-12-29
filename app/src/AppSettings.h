#pragma once

#include "Alarm.h"

#include <QString>

// What belongs to this computer and not to a workspace: notifications, folders, web access
struct AppSettings {
    bool sound = true;
    msm::Severity soundFrom = msm::Severity::Error;
    msm::Severity notifyFrom = msm::Severity::Error; // mail, SNMP and web hook

    struct Mail {
        enum Security { None, StartTls, Tls };
        bool enabled = false;
        QString host;
        int port = 587;
        int security = StartTls;
        QString user, password, from, to; // several recipients: separated by commas
    } mail;
    struct Snmp {
        bool enabled = false;
        QString host;
        int port = 162;
        QString community = QStringLiteral("public");
    } snmp;
    struct Hook {
        bool enabled = false;
        QString url;
    } hook;
    struct Web {
        bool enabled = false;
        int port = 8090;
        bool everywhere = false; // otherwise only from this computer
        QString password;        // empty: none; user name "monitor"
    } web;

    QString folder; // for recordings and pictures
    bool logFiles = true;
    bool alarmPictures = false;

    static AppSettings load();
    void save() const;
    static QString dataDirectory(); // for logs and the automatic workspace
};
