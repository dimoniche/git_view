#include "ui/PtySession.h"

#include <QDir>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QString testShell()
{
    for (const QString &candidate : {QStringLiteral("/bin/sh"), QStringLiteral("/bin/bash")}) {
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return {};
}

} // namespace

class TestPtySession : public QObject {
    Q_OBJECT

private slots:
    void emitsExitedWhenShellTerminates();
    void reportsCleanExitCode();
    void startsInRequestedDirectory();
    void stopReapsRunningShell();
};

void TestPtySession::emitsExitedWhenShellTerminates()
{
    const QString shell = testShell();
    QVERIFY2(!shell.isEmpty(), "no POSIX shell available");

    PtySession pty;
    QSignalSpy exited(&pty, &PtySession::exited);
    QVERIFY(pty.start(QDir::tempPath(), shell));
    QVERIFY(pty.isRunning());

    pty.write("exit\n");

    // Before the EIO fix the notifier kept firing on the closed pty and
    // exited() was never emitted.
    QVERIFY2(exited.wait(5000), "shell exit was not reported");
    QCOMPARE(exited.count(), 1);
    QVERIFY(!pty.isRunning());
}

void TestPtySession::reportsCleanExitCode()
{
    const QString shell = testShell();
    QVERIFY2(!shell.isEmpty(), "no POSIX shell available");

    PtySession pty;
    QSignalSpy exited(&pty, &PtySession::exited);
    QVERIFY(pty.start(QDir::tempPath(), shell));

    pty.write("exit 0\n");
    QVERIFY(exited.wait(5000));
    QCOMPARE(exited.count(), 1);
    QCOMPARE(exited.takeFirst().at(0).toInt(), 0);
}

void TestPtySession::startsInRequestedDirectory()
{
    const QString shell = testShell();
    QVERIFY2(!shell.isEmpty(), "no POSIX shell available");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    PtySession pty;
    QByteArray output;
    connect(&pty, &PtySession::readyRead, this,
            [&output](const QByteArray &data) { output.append(data); });

    QSignalSpy exited(&pty, &PtySession::exited);
    QVERIFY(pty.start(dir.path(), shell));

    pty.write("pwd\nexit\n");
    QVERIFY(exited.wait(5000));

    const QString expected = QFileInfo(dir.path()).canonicalFilePath();
    QVERIFY2(QString::fromLocal8Bit(output).contains(expected), output.constData());
}

void TestPtySession::stopReapsRunningShell()
{
    const QString shell = testShell();
    QVERIFY2(!shell.isEmpty(), "no POSIX shell available");

    PtySession pty;
    QVERIFY(pty.start(QDir::tempPath(), shell));

    QElapsedTimer timer;
    timer.start();
    pty.stop();
    QVERIFY2(timer.elapsed() < 5000, "stop() did not return promptly");
    QVERIFY(!pty.isRunning());

    pty.stop();
    QVERIFY(!pty.isRunning());
}

QTEST_GUILESS_MAIN(TestPtySession)
#include "test_pty_session.moc"
