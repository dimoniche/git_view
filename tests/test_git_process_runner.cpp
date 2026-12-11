#include "git/GitProcessRunner.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

class TestGitProcessRunner : public QObject {
    Q_OBJECT

private slots:
    void ignoresInheritedRepositoryEnv();
    void passesStdinToGit();
#if defined(Q_OS_UNIX)
    void cancelStopsRunningGit();
#endif
};

void TestGitProcessRunner::ignoresInheritedRepositoryEnv()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    GitProcessRunner runner;
    QVERIFY(runner.run(temp.path(), {QStringLiteral("init")}).success());

    // Simulates starting git_view from a hook or an IDE terminal that points
    // git at a completely different repository.
    qputenv("GIT_DIR", QByteArray(temp.path().toUtf8()) + "/other.git");
    qputenv("GIT_WORK_TREE", "/");
    const GitProcessResult result =
        runner.run(temp.path(), {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
    qunsetenv("GIT_DIR");
    qunsetenv("GIT_WORK_TREE");

    QVERIFY2(result.success(), qPrintable(result.stderrText));
    QCOMPARE(QFileInfo(result.stdoutText.trimmed()).canonicalFilePath(),
             QFileInfo(temp.path()).canonicalFilePath());
}

void TestGitProcessRunner::passesStdinToGit()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    GitProcessRunner runner;
    QVERIFY(runner.run(temp.path(), {QStringLiteral("init")}).success());

    const GitProcessResult result = runner.runWithInput(
        temp.path(), {QStringLiteral("hash-object"), QStringLiteral("--stdin")},
        QByteArray("hello\n"));

    QVERIFY2(result.success(), qPrintable(result.stderrText));
    QCOMPARE(result.stdoutText.trimmed().size(), 40);
}

#if defined(Q_OS_UNIX)
void TestGitProcessRunner::cancelStopsRunningGit()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    GitProcessRunner runner;
    const auto cancel = std::make_shared<std::atomic_bool>(false);
    std::thread canceller([cancel]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        cancel->store(true);
    });

    QElapsedTimer timer;
    timer.start();
    const GitProcessResult result =
        runner.run(temp.path(),
                   {QStringLiteral("-c"), QStringLiteral("alias.wait=!sleep 30"),
                    QStringLiteral("wait")},
                   cancel, 5000);
    canceller.join();

    QVERIFY(!result.success());
    QVERIFY2(result.stderrText.contains(QStringLiteral("cancelled")),
             qPrintable(result.stderrText));
    QVERIFY2(timer.elapsed() < 5000, "git was not stopped by the cancel flag");
}
#endif

QTEST_GUILESS_MAIN(TestGitProcessRunner)
#include "test_git_process_runner.moc"
