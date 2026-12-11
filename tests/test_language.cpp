#include "ui/Language.h"

#include <QSettings>
#include <QStandardPaths>
#include <QtTest>

class TestLanguage : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void parsesKnownModes();
    void rejectsUnknownMode();
    void roundTripsModeStrings();
    void defaultsToAuto();
    void persistsSelectedMode();
};

void TestLanguage::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QSettings settings;
    settings.clear();
}

void TestLanguage::parsesKnownModes()
{
    QCOMPARE(Language::modeFromString(QStringLiteral("auto")), Language::Mode::Auto);
    QCOMPARE(Language::modeFromString(QStringLiteral("AUTO")), Language::Mode::Auto);
    QCOMPARE(Language::modeFromString(QString()), Language::Mode::Auto);
    QCOMPARE(Language::modeFromString(QStringLiteral("en")), Language::Mode::English);
    QCOMPARE(Language::modeFromString(QStringLiteral(" ru ")), Language::Mode::Russian);
}

void TestLanguage::rejectsUnknownMode()
{
    bool ok = true;
    Language::modeFromString(QStringLiteral("de"), &ok);
    QVERIFY(!ok);

    ok = true;
    Language::modeFromString(QStringLiteral("russian"), &ok);
    QVERIFY(!ok);
}

void TestLanguage::roundTripsModeStrings()
{
    for (Language::Mode mode :
         {Language::Mode::Auto, Language::Mode::English, Language::Mode::Russian}) {
        bool ok = false;
        const Language::Mode parsed = Language::modeFromString(Language::modeToString(mode), &ok);
        QVERIFY(ok);
        QCOMPARE(parsed, mode);
    }
}

void TestLanguage::defaultsToAuto()
{
    QSettings settings;
    settings.remove(QStringLiteral("ui/language"));
    QCOMPARE(Language::savedMode(), Language::Mode::Auto);
}

void TestLanguage::persistsSelectedMode()
{
    Language::saveMode(Language::Mode::Russian);
    QCOMPARE(Language::savedMode(), Language::Mode::Russian);

    Language::saveMode(Language::Mode::English);
    QCOMPARE(Language::savedMode(), Language::Mode::English);
}

QTEST_GUILESS_MAIN(TestLanguage)
#include "test_language.moc"
