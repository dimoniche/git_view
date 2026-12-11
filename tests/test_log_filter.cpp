#include "core/Commit.h"
#include "git/GitProcessRunner.h"
#include "git/GitService.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class TestLogFilter : public QObject {
    Q_OBJECT

private slots:
    void filtersByMessageCaseInsensitively();
    void treatsFilterAsFixedString();
    void commitCountRespectsFilter();
};

namespace {

void initRepo(const QString &repo)
{
    GitProcessRunner runner;
    for (const QStringList &args :
         {QStringList{QStringLiteral("init")},
          QStringList{QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@t")},
          QStringList{QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("t")}}) {
        const GitProcessResult result = runner.run(repo, args);
        QVERIFY2(result.success(), qPrintable(result.stderrText));
    }
}

void commitFile(const QString &repo, const QString &name, const QString &message)
{
    GitProcessRunner runner;
    QFile file(repo + QLatin1Char('/') + name);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x\n");
    file.close();
    for (const QStringList &args :
         {QStringList{QStringLiteral("add"), name},
          QStringList{QStringLiteral("commit"), QStringLiteral("-m"), message}}) {
        const GitProcessResult result = runner.run(repo, args);
        QVERIFY2(result.success(), qPrintable(result.stderrText));
    }
}

} // namespace

void TestLogFilter::filtersByMessageCaseInsensitively()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    initRepo(temp.path());
    commitFile(temp.path(), QStringLiteral("a.txt"), QStringLiteral("Add alpha module"));
    commitFile(temp.path(), QStringLiteral("b.txt"), QStringLiteral("Fix beta module"));

    GitService git;
    const std::vector<Commit> matches = git.logAll(temp.path(), 50, QStringLiteral("ALPHA"));
    QCOMPARE(matches.size(), size_t(1));
    QVERIFY(matches.front().subject.contains(QStringLiteral("alpha")));
}

void TestLogFilter::treatsFilterAsFixedString()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    initRepo(temp.path());
    commitFile(temp.path(), QStringLiteral("a.txt"), QStringLiteral("refactor [core] loop"));
    commitFile(temp.path(), QStringLiteral("b.txt"), QStringLiteral("tweak color palette"));

    GitService git;
    // As a regex "[core]" would match any single character from the set and
    // hit both commits; as a fixed string only the first one matches.
    const std::vector<Commit> matches = git.logAll(temp.path(), 50, QStringLiteral("[core]"));
    QCOMPARE(matches.size(), size_t(1));
    QVERIFY(matches.front().subject.contains(QStringLiteral("[core]")));
}

void TestLogFilter::commitCountRespectsFilter()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    initRepo(temp.path());
    commitFile(temp.path(), QStringLiteral("a.txt"), QStringLiteral("feat: one"));
    commitFile(temp.path(), QStringLiteral("b.txt"), QStringLiteral("fix: two"));
    commitFile(temp.path(), QStringLiteral("c.txt"), QStringLiteral("feat: three"));

    GitService git;
    QCOMPARE(git.commitCount(temp.path(), {}, QStringLiteral("feat")), 2);
    QCOMPARE(git.commitCount(temp.path(), {}, QString()), 3);
}

QTEST_GUILESS_MAIN(TestLogFilter)
#include "test_log_filter.moc"
