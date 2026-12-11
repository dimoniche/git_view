#include "core/Stash.h"
#include "git/GitProcessRunner.h"
#include "git/GitService.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

namespace {

void writeFile(const QString &repo, const QString &name, const QString &content)
{
    QFile file(repo + QLatin1Char('/') + name);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Append));
    file.write(content.toUtf8());
    file.close();
}

} // namespace

class TestStash : public QObject {
    Q_OBJECT

private slots:
    void stashSaveAndPopRestoresChanges();
    void stashKeepsUntrackedOnlyWhenRequested();
    void stashDropRemovesEntry();
};

void TestStash::stashSaveAndPopRestoresChanges()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString repo = temp.path();

    GitProcessRunner runner;
    auto run = [&](const QStringList &args) {
        const GitProcessResult result = runner.run(repo, args);
        QVERIFY2(result.success(), qPrintable(result.stderrText));
    };

    run({QStringLiteral("init")});
    run({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@t")});
    run({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("t")});

    writeFile(repo, QStringLiteral("file.txt"), QStringLiteral("base\n"));
    run({QStringLiteral("add"), QStringLiteral("file.txt")});
    run({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")});

    writeFile(repo, QStringLiteral("file.txt"), QStringLiteral("change\n"));

    GitService git;
    QVERIFY(git.stashSave(repo, QStringLiteral("work in progress"), false).success());
    QVERIFY(!git.hasUncommittedChanges(repo));

    const std::vector<StashEntry> stashes = git.stashes(repo);
    QCOMPARE(stashes.size(), size_t(1));
    QCOMPARE(stashes.front().index, 0);
    QVERIFY(stashes.front().description.contains(QStringLiteral("work in progress")));

    QVERIFY(git.stashPop(repo, 0).success());
    QVERIFY(git.hasUncommittedChanges(repo));
    QVERIFY(git.stashes(repo).empty());
}

void TestStash::stashKeepsUntrackedOnlyWhenRequested()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString repo = temp.path();

    GitProcessRunner runner;
    auto run = [&](const QStringList &args) {
        const GitProcessResult result = runner.run(repo, args);
        QVERIFY2(result.success(), qPrintable(result.stderrText));
    };

    run({QStringLiteral("init")});
    run({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@t")});
    run({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("t")});

    writeFile(repo, QStringLiteral("tracked.txt"), QStringLiteral("base\n"));
    run({QStringLiteral("add"), QStringLiteral("tracked.txt")});
    run({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")});

    writeFile(repo, QStringLiteral("tracked.txt"), QStringLiteral("change\n"));
    writeFile(repo, QStringLiteral("untracked.txt"), QStringLiteral("new\n"));

    GitService git;
    QVERIFY(git.stashSave(repo, {}, false).success());

    // The untracked file stays because -u was not requested.
    QVERIFY(QFile::exists(repo + QStringLiteral("/untracked.txt")));
    QVERIFY(git.stashApply(repo, 0).success());
    QVERIFY(git.hasUncommittedChanges(repo));
}

void TestStash::stashDropRemovesEntry()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString repo = temp.path();

    GitProcessRunner runner;
    auto run = [&](const QStringList &args) {
        const GitProcessResult result = runner.run(repo, args);
        QVERIFY2(result.success(), qPrintable(result.stderrText));
    };

    run({QStringLiteral("init")});
    run({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@t")});
    run({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("t")});

    writeFile(repo, QStringLiteral("file.txt"), QStringLiteral("base\n"));
    run({QStringLiteral("add"), QStringLiteral("file.txt")});
    run({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")});

    writeFile(repo, QStringLiteral("file.txt"), QStringLiteral("change\n"));

    GitService git;
    QVERIFY(git.stashSave(repo, QStringLiteral("to drop"), false).success());
    QCOMPARE(git.stashes(repo).size(), size_t(1));

    QVERIFY(git.stashDrop(repo, 0).success());
    QVERIFY(git.stashes(repo).empty());
}

QTEST_GUILESS_MAIN(TestStash)
#include "test_stash.moc"
