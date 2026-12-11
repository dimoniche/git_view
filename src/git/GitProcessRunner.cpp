#include "git/GitProcessRunner.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

QString GitProcessRunner::findGitExecutable()
{
    const QString fromPath = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (!fromPath.isEmpty()) {
        return fromPath;
    }
    for (const QString &candidate :
         {QStringLiteral("/usr/bin/git"), QStringLiteral("/usr/local/bin/git")}) {
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return QStringLiteral("git");
}

namespace {

QStringList buildCommand(const QString &repoPath, const QStringList &args)
{
    QStringList command;
    if (!repoPath.isEmpty()) {
        command << QStringLiteral("-C") << repoPath;
    }
    command << QStringLiteral("-c") << QStringLiteral("core.quotepath=false") << args;
    return command;
}

QProcessEnvironment gitEnvironment()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();

    // Variables that make git ignore -C and operate on another repository.
    // They leak in when git_view is started from a git hook or an IDE terminal.
    for (const char *name : {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE",
                             "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
                             "GIT_COMMON_DIR", "GIT_PREFIX", "GIT_NAMESPACE"}) {
        env.remove(QLatin1String(name));
    }

    // "C" exists everywhere (unlike C.UTF-8 on macOS) and keeps messages stable.
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    env.insert(QStringLiteral("LANG"), QStringLiteral("C"));
    env.insert(QStringLiteral("GIT_PAGER"), QString());
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    return env;
}

GitProcessResult runProcess(const QString &repoPath,
                            const QStringList &args,
                            const QByteArray *stdinData,
                            int timeoutMs,
                            GitProcessRunner::CancelFlag cancel)
{
    GitProcessResult result;

    QProcess process;
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.setProcessEnvironment(gitEnvironment());
    process.start(GitProcessRunner::findGitExecutable(), buildCommand(repoPath, args));

    if (!process.waitForStarted()) {
        result.stderrText =
            QStringLiteral("Failed to start git: %1").arg(process.errorString());
        return result;
    }

    if (stdinData && !stdinData->isEmpty()) {
        process.write(*stdinData);
    }
    process.closeWriteChannel();

    constexpr int kCancelPollMs = 200;
    const auto finish = [&process](GitProcessResult *out) {
        out->exitCode = process.exitCode();
        out->stdoutText = QString::fromUtf8(process.readAllStandardOutput());
        out->stderrText = QString::fromUtf8(process.readAllStandardError());
        if (process.exitStatus() != QProcess::NormalExit) {
            out->exitCode = -1;
            if (out->stderrText.isEmpty()) {
                out->stderrText = QStringLiteral("git crashed: %1").arg(process.errorString());
            }
        }
    };

    const auto killAndWait = [&process]() {
        process.kill();
        process.waitForFinished(5000);
    };

    if (cancel) {
        QElapsedTimer elapsed;
        elapsed.start();
        while (!process.waitForFinished(kCancelPollMs)) {
            if (cancel->load()) {
                killAndWait();
                result.exitCode = -1;
                result.stderrText = QStringLiteral("git cancelled");
                return result;
            }
            if (elapsed.elapsed() > timeoutMs) {
                killAndWait();
                result.exitCode = -1;
                result.stderrText = QStringLiteral("git timed out");
                return result;
            }
        }
    } else if (!process.waitForFinished(timeoutMs)) {
        killAndWait();
        result.exitCode = -1;
        result.stderrText = QStringLiteral("git timed out");
        return result;
    }

    finish(&result);
    return result;
}

} // namespace

GitProcessResult GitProcessRunner::run(const QString &repoPath,
                                       const QStringList &args,
                                       int timeoutMs) const
{
    return runProcess(repoPath, args, nullptr, timeoutMs, {});
}

GitProcessResult GitProcessRunner::run(const QString &repoPath,
                                       const QStringList &args,
                                       CancelFlag cancel,
                                       int timeoutMs) const
{
    return runProcess(repoPath, args, nullptr, timeoutMs, std::move(cancel));
}

GitProcessResult GitProcessRunner::runWithInput(const QString &repoPath,
                                                const QStringList &args,
                                                const QByteArray &stdinData,
                                                int timeoutMs) const
{
    return runProcess(repoPath, args, &stdinData, timeoutMs, {});
}

GitProcessResult GitProcessRunner::runWithInput(const QString &repoPath,
                                                const QStringList &args,
                                                const QByteArray &stdinData,
                                                CancelFlag cancel,
                                                int timeoutMs) const
{
    return runProcess(repoPath, args, &stdinData, timeoutMs, std::move(cancel));
}
