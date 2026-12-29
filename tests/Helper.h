#pragma once

#include <QDebug>
#include <QProcess>
#include <QStringList>

#include <vector>

#ifndef Q_OS_WIN
#include <csignal>
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif

// A program that runs next to the test and ends with it
class Helper {
public:
#ifdef Q_OS_WIN
    Helper(const QString &program, const QStringList &arguments)
    {
        process_.setProcessChannelMode(QProcess::ForwardedChannels);
        process_.start(program, arguments);
        if (!process_.waitForStarted())
            qWarning() << program << process_.errorString();
    }
    ~Helper()
    {
        process_.kill();
        process_.waitForFinished();
    }

private:
    QProcess process_;
#else
    // Not QProcess: ThreadSanitizer cannot cope with its fork() next to running threads
    Helper(const QString &program, const QStringList &arguments)
    {
        std::vector<QByteArray> texts{program.toLocal8Bit()};
        for (const QString &a : arguments)
            texts.push_back(a.toLocal8Bit());
        std::vector<char *> pointers;
        for (QByteArray &t : texts)
            pointers.push_back(t.data());
        pointers.push_back(nullptr);
        if (posix_spawnp(&pid_, pointers[0], nullptr, nullptr, pointers.data(), environ))
            qWarning() << program << "could not be started";
    }
    ~Helper()
    {
        if (pid_ > 0) {
            kill(pid_, SIGKILL);
            waitpid(pid_, nullptr, 0);
        }
    }

private:
    pid_t pid_ = 0;
#endif
};
