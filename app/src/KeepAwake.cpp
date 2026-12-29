#include "KeepAwake.h"

#include <QtGlobal>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <timeapi.h>

void keepAwake()
{
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    timeBeginPeriod(1); // pictures are due at certain milliseconds
}
#elif defined(MSM_HAVE_DBUS)
#include <QDBusConnection>
#include <QDBusMessage>

void keepAwake()
{
    QDBusMessage m = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("/org/freedesktop/ScreenSaver"),
                                                    QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("Inhibit"));
    m << QStringLiteral("Multi Stream Monitor") << QStringLiteral("Monitoring video streams");
    QDBusConnection::sessionBus().send(m);
}
#else
void keepAwake() {}
#endif
