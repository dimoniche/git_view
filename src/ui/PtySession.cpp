#include "ui/PtySession.h"

#include <QFile>
#include <QFileInfo>
#include <QSocketNotifier>
#include <QThread>
#include <QtGlobal>

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>

#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

extern char **environ;

namespace {

constexpr int kChildPollStepMs = 10;
constexpr int kChildGracefulPollAttempts = 20; // ~200 ms per signal

QString defaultShell()
{
    const QByteArray shell = qgetenv("SHELL");
    if (!shell.isEmpty()) {
        return QString::fromLocal8Bit(shell);
    }
    return QStringLiteral("/bin/bash");
}

// Everything the child needs is resolved before forkpty(), because in a
// multi-threaded process the forked child may only use async-signal-safe calls.
struct ChildExecPlan {
    QByteArray cwd;
    QByteArray shellPath;
    std::vector<QByteArray> envStorage;
    std::vector<char *> argv;
    std::vector<char *> envp;

    void build(const QString &shell, const QString &workingDirectory, bool interactive)
    {
        cwd = QFile::encodeName(QFileInfo(workingDirectory).canonicalFilePath());
        shellPath = QFile::encodeName(shell);

        argv = {shellPath.data(), const_cast<char *>("-l")};
        if (interactive) {
            argv.push_back(const_cast<char *>("-i"));
        }
        argv.push_back(nullptr);

        envStorage.reserve(32);
        for (char **entry = environ; entry && *entry; ++entry) {
            if (qstrncmp(*entry, "TERM=", 5) == 0 || qstrncmp(*entry, "COLORTERM=", 10) == 0) {
                continue;
            }
            envStorage.emplace_back(*entry);
        }
        envStorage.emplace_back("TERM=xterm-256color");
        envStorage.emplace_back("COLORTERM=truecolor");

        envp.clear();
        envp.reserve(envStorage.size() + 1);
        for (QByteArray &entry : envStorage) {
            envp.push_back(entry.data());
        }
        envp.push_back(nullptr);
    }
};

} // namespace

PtySession::PtySession(QObject *parent)
    : QObject(parent)
{
}

PtySession::~PtySession()
{
    stop();
}

void PtySession::stop()
{
    closeMaster();

    if (m_childPid > 0) {
        int status = 0;
        if (!waitForChild(&status, kChildGracefulPollAttempts)) {
            signalChild(SIGHUP);
            if (!waitForChild(&status, kChildGracefulPollAttempts)) {
                signalChild(SIGKILL);
                reapChildBlocking(&status);
            }
        }
    }

    m_running = false;
}

bool PtySession::start(const QString &workingDirectory, const QString &shellProgram)
{
    stop();

    const QString shell = shellProgram.isEmpty() ? defaultShell() : shellProgram;
    const QString shellBase = QFileInfo(shell).fileName();
    const bool interactiveShell =
        shellBase == QStringLiteral("bash") || shellBase == QStringLiteral("zsh")
        || shellBase == QStringLiteral("fish");

    ChildExecPlan plan;
    plan.build(shell, workingDirectory, interactiveShell);

    struct winsize ws{};
    ws.ws_col = 80;
    ws.ws_row = 24;

    int masterFd = -1;
    m_childPid = forkpty(&masterFd, nullptr, nullptr, &ws);
    if (m_childPid < 0) {
        m_childPid = -1;
        return false;
    }

    if (m_childPid == 0) {
        // Only async-signal-safe calls here: another thread may hold the
        // malloc/Qt locks that a QString or setenv() would need.
        if (!plan.cwd.isEmpty() && chdir(plan.cwd.constData()) != 0) {
            _exit(126);
        }
        execve(plan.shellPath.constData(), plan.argv.data(), plan.envp.data());
        _exit(127);
    }

    m_masterFd = masterFd;
    m_readNotifier = new QSocketNotifier(m_masterFd, QSocketNotifier::Read, this);
    connect(m_readNotifier, &QSocketNotifier::activated, this, &PtySession::onReadyRead);

    m_running = true;
    return true;
}

void PtySession::write(const QByteArray &data)
{
    if (!m_running || m_masterFd < 0 || data.isEmpty()) {
        return;
    }

    ssize_t offset = 0;
    while (offset < data.size()) {
        const ssize_t written = ::write(m_masterFd, data.constData() + offset,
                                        static_cast<size_t>(data.size() - offset));
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EPIPE || errno == EIO) {
                onChildExited();
            }
            break;
        }
        offset += written;
    }
}

void PtySession::resize(int columns, int rows)
{
    if (!m_running || m_masterFd < 0 || columns < 1 || rows < 1) {
        return;
    }

    struct winsize ws{};
    ws.ws_col = static_cast<unsigned short>(columns);
    ws.ws_row = static_cast<unsigned short>(rows);
    ioctl(m_masterFd, TIOCSWINSZ, &ws);
}

void PtySession::onReadyRead()
{
    if (m_masterFd < 0) {
        return;
    }

    char buffer[4096];
    const ssize_t bytes = ::read(m_masterFd, buffer, sizeof(buffer));
    if (bytes > 0) {
        emit readyRead(QByteArray(buffer, static_cast<int>(bytes)));
        return;
    }

    if (bytes < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
        return;
    }

    // EOF (0) or EIO/EBADF: on Linux the master side of a pty reports EIO once
    // the last slave fd is closed. Without treating it as EOF the notifier
    // would fire again forever and spin the event loop.
    onChildExited();
}

void PtySession::onChildExited()
{
    if (!m_running) {
        return;
    }
    m_running = false;

    closeMaster();

    int status = 0;
    bool reaped = waitForChild(&status, kChildGracefulPollAttempts);
    if (!reaped && m_childPid > 0) {
        // The process kept holding the pty open (or closed it and daemonized):
        // terminate the session so it does not leak in the background.
        signalChild(SIGHUP);
        reaped = waitForChild(&status, kChildGracefulPollAttempts);
        if (!reaped && m_childPid > 0) {
            signalChild(SIGKILL);
            reaped = reapChildBlocking(&status);
        }
    }

    emit exited(reaped && WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

void PtySession::closeMaster()
{
    if (m_readNotifier) {
        m_readNotifier->setEnabled(false);
        m_readNotifier->deleteLater();
        m_readNotifier = nullptr;
    }

    if (m_masterFd >= 0) {
        ::close(m_masterFd);
        m_masterFd = -1;
    }
}

void PtySession::signalChild(int signalNumber)
{
    if (m_childPid <= 0) {
        return;
    }

    // forkpty() -> login_tty() makes the child a session and group leader, so
    // signalling the group also stops jobs started in the terminal.
    if (getpgid(m_childPid) == m_childPid) {
        kill(-m_childPid, signalNumber);
    } else {
        kill(m_childPid, signalNumber);
    }
}

bool PtySession::waitForChild(int *status, int maxAttempts)
{
    if (m_childPid <= 0) {
        return false;
    }

    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        const pid_t reaped = ::waitpid(m_childPid, status, WNOHANG);
        if (reaped == m_childPid) {
            m_childPid = -1;
            return true;
        }
        if (reaped < 0) {
            if (errno == EINTR) {
                continue;
            }
            // ECHILD: reaped elsewhere, nothing left to wait for.
            m_childPid = -1;
            return false;
        }
        QThread::msleep(kChildPollStepMs);
    }
    return false;
}

bool PtySession::reapChildBlocking(int *status)
{
    if (m_childPid <= 0) {
        return false;
    }

    pid_t reaped = 0;
    do {
        reaped = ::waitpid(m_childPid, status, 0);
    } while (reaped < 0 && errno == EINTR);

    const bool ok = (reaped == m_childPid);
    m_childPid = -1;
    return ok;
}
