#include "git/GitProcessRunner.h"
#include "git/GitService.h"

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

namespace {

class ScopedEnv {
public:
    explicit ScopedEnv(const char *name)
        : m_name(name)
        , m_hadValue(qEnvironmentVariableIsSet(name))
        , m_oldValue(qgetenv(name))
    {
    }

    ~ScopedEnv()
    {
        if (m_hadValue) {
            qputenv(m_name, m_oldValue);
        } else {
            qunsetenv(m_name);
        }
    }

private:
    QByteArray m_name;
    bool m_hadValue = false;
    QByteArray m_oldValue;
};

QString readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

class TestCredentials : public QObject {
    Q_OBJECT

private slots:
    void configuresHelperLocallyOnly();
};

void TestCredentials::configuresHelperLocallyOnly()
{
    QTemporaryDir home;
    QTemporaryDir repo;
    QVERIFY(home.isValid());
    QVERIFY(repo.isValid());

    // Isolate git configuration from the machine running the tests.
    ScopedEnv homeGuard("HOME");
    ScopedEnv xdgGuard("XDG_CONFIG_HOME");
    ScopedEnv systemGuard("GIT_CONFIG_NOSYSTEM");
    qputenv("HOME", home.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", (home.path() + QStringLiteral("/.config")).toUtf8());
    qputenv("GIT_CONFIG_NOSYSTEM", "1");

    GitProcessRunner runner;
    QVERIFY(runner.run(repo.path(), {QStringLiteral("init")}).success());

    GitService git;
    QVERIFY(!git.hasCredentialHelperConfigured(repo.path()));

    const GitProcessResult stored = git.storeRemoteCredentials(
        repo.path(), QStringLiteral("https://example.com/owner/repo.git"),
        QStringLiteral("user"), QStringLiteral("token-123"));
    QVERIFY2(stored.success(),
             qPrintable(git.lastError() + QLatin1Char(' ') + stored.stderrText));

    const GitProcessResult localHelper = runner.run(
        repo.path(),
        {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--get"),
         QStringLiteral("credential.helper")});
    QCOMPARE(localHelper.stdoutText.trimmed(), QStringLiteral("store"));
    QVERIFY(git.hasCredentialHelperConfigured(repo.path()));

    // The user's global git configuration must stay untouched.
    const QString globalConfigPath = home.path() + QStringLiteral("/.gitconfig");
    QVERIFY2(!readFile(globalConfigPath).contains(QStringLiteral("credential.helper")),
             "git_view must not modify the global git config");

    QVERIFY(QFileInfo::exists(home.path() + QStringLiteral("/.git-credentials")));
}

QTEST_GUILESS_MAIN(TestCredentials)
#include "test_credentials.moc"
