# Notifications and web view

All of these are switched on in **Workspace > Settings**. They are sent from the severity that is set there.

## E-mail

Events of ten seconds are collected into one mail. The password is stored in the settings file of the user, not encrypted.

## Web hook

An HTTP POST for the beginning and the end of every alarm:

```json
{"time": "2026-12-29T19:15:01.005Z", "stream": "News One", "streamId": "4f1c02a9d3be", "alarm": "black",
 "state": "raised", "severity": "error", "text": "Black picture", "seconds": 0}
```

`state` is `raised` or `cleared`; `seconds` is how long the alarm lasted. The names of the alarms are the ids in
[Alarm.cpp](../core/Alarm.cpp).

## SNMP

Traps of version 2c. There is no registered enterprise number, so the objects are below `netSnmpPlaypen`,
`B = 1.3.6.1.4.1.8072.9999.9999.7001`:

| OID | |
|---|---|
| `B.0.1`, `B.0.2` | Trap: alarm raised, alarm cleared |
| `B.1.1.0` | Name of the stream |
| `B.1.2.0` | Id of the alarm |
| `B.1.3.0` | Severity: 0 info, 1 warning, 2 error, 3 critical |
| `B.1.4.0` | Text |
| `B.1.5.0` | Duration in seconds |

## Web view

Read-only, by default on port 8090 and only for the same computer:

| | |
|---|---|
| `/` | The wall and a table of the streams |
| `/wall.jpg?wall=0` | Picture of a wall, 0 is the one in the main window |
| `/api/status` | All measurements and alarms as JSON |

With a password the user name is `monitor`. The connection is not encrypted: use it from other computers only
in a network that you trust, or behind a proxy with HTTPS.

## Event files

One CSV file per day, in `~/.local/share/MultiStreamMonitor/logs` or `%LOCALAPPDATA%\MultiStreamMonitor\logs`.
