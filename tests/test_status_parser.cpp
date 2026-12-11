#include "git/StatusParser.h"

#include <QtTest>

class TestStatusParser : public QObject {
    Q_OBJECT

private slots:
    void parsesStagedAddWithTwoSpaces();
    void parsesStagedAddWithOneSpace();
    void parsesUntracked();
    void parsesModifiedInWorkTree();
    void parsesStagedOnlyModified();
    void porcelainDisplayShowsSpaces();
    void stripsCarriageReturnFromPath();
    void unquotesPorcelainPath();
    void decodesUtf8OctalQuotedPath();
    void parsesPlainUtf8Path();
    void leadingSpacePreservedForUnstagedLine();
    void parsesNulSeparatedRename();
    void keepsNewlineInNulSeparatedPath();
};

void TestStatusParser::parsesStagedAddWithTwoSpaces()
{
    WorkingTreeChange change;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral("A  Alpha.txt"), &change));
    QCOMPARE(change.path, QStringLiteral("Alpha.txt"));
}

void TestStatusParser::parsesStagedAddWithOneSpace()
{
    WorkingTreeChange change;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral("A Alpha.txt"), &change));
    QCOMPARE(change.path, QStringLiteral("Alpha.txt"));
}

void TestStatusParser::parsesUntracked()
{
    WorkingTreeChange change;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral("?? Zebra.txt"), &change));
    QCOMPARE(change.path, QStringLiteral("Zebra.txt"));
}

void TestStatusParser::parsesModifiedInWorkTree()
{
    WorkingTreeChange change;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral(" M Beta.txt"), &change));
    QCOMPARE(change.path, QStringLiteral("Beta.txt"));
}

void TestStatusParser::parsesStagedOnlyModified()
{
    WorkingTreeChange change;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral("M  README.md"), &change));
    QCOMPARE(change.path, QStringLiteral("README.md"));
    QCOMPARE(change.statusLabel(), QStringLiteral("M "));
    QVERIFY(change.hasStaged());
    QVERIFY(!change.hasUnstaged());
}

void TestStatusParser::porcelainDisplayShowsSpaces()
{
    WorkingTreeChange unstagedOnly;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral(" M Beta.txt"), &unstagedOnly));
    QCOMPARE(unstagedOnly.porcelainStatusDisplay(), QStringLiteral("·M"));
    QVERIFY(!unstagedOnly.hasStaged());
    QVERIFY(unstagedOnly.hasUnstaged());

    WorkingTreeChange stagedOnly;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral("M  README.md"), &stagedOnly));
    QCOMPARE(stagedOnly.porcelainStatusDisplay(), QStringLiteral("M·"));
    QVERIFY(stagedOnly.hasStaged());
    QVERIFY(!stagedOnly.hasUnstaged());
}

void TestStatusParser::stripsCarriageReturnFromPath()
{
    WorkingTreeChange change;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral("M  README.md\r"), &change));
    QCOMPARE(change.path, QStringLiteral("README.md"));
}

void TestStatusParser::unquotesPorcelainPath()
{
    WorkingTreeChange change;
    QVERIFY(StatusParser::parsePorcelainLine(QStringLiteral("M  \"My File.txt\""), &change));
    QCOMPARE(change.path, QStringLiteral("My File.txt"));
}

void TestStatusParser::decodesUtf8OctalQuotedPath()
{
    const QString expected = QString::fromUtf8("\xd0\xb5\xd1\x83\xd1\x8b\xd0\xb5", 8);

    WorkingTreeChange change;
    const QString line = QStringLiteral("?? \"\\320\\265\\321\\203\\321\\213\\320\\265\"");
    QVERIFY(StatusParser::parsePorcelainLine(line, &change));
    QCOMPARE(change.path, expected);
}

void TestStatusParser::parsesPlainUtf8Path()
{
    const QString expected = QString::fromUtf8("\xd0\xb5\xd1\x83\xd1\x8b\xd0\xb5", 8);

    WorkingTreeChange change;
    const QString line = QStringLiteral("?? ") + expected;
    QVERIFY(StatusParser::parsePorcelainLine(line, &change));
    QCOMPARE(change.path, expected);
}

void TestStatusParser::leadingSpacePreservedForUnstagedLine()
{
    const QString raw = QStringLiteral(" M Beta.txt\r");

    WorkingTreeChange trimmedParse;
    QVERIFY(StatusParser::parsePorcelainLine(raw.trimmed(), &trimmedParse));
    QVERIFY(trimmedParse.hasStaged());
    QVERIFY(!trimmedParse.hasUnstaged());

    WorkingTreeChange change;
    QVERIFY(StatusParser::parsePorcelainLine(StatusParser::normalizePorcelainLine(raw), &change));
    QCOMPARE(change.path, QStringLiteral("Beta.txt"));
    QVERIFY(!change.hasStaged());
    QVERIFY(change.hasUnstaged());
}

void TestStatusParser::parsesNulSeparatedRename()
{
    const QString output = QStringLiteral("R  new name.txt") + QChar(0)
                           + QStringLiteral("old name.txt") + QChar(0)
                           + QStringLiteral("?? sp ace.txt") + QChar(0);

    const std::vector<WorkingTreeChange> changes = StatusParser::parsePorcelainZOutput(output);
    QCOMPARE(changes.size(), size_t(2));
    QCOMPARE(changes[0].path, QStringLiteral("old name.txt -> new name.txt"));
    QVERIFY(changes[0].hasStaged());
    QCOMPARE(changes[1].path, QStringLiteral("sp ace.txt"));
    QVERIFY(changes[1].isUntracked());
}

void TestStatusParser::keepsNewlineInNulSeparatedPath()
{
    const QString output = QStringLiteral("?? line\nbreak.txt") + QChar(0);

    const std::vector<WorkingTreeChange> changes = StatusParser::parsePorcelainZOutput(output);
    QCOMPARE(changes.size(), size_t(1));
    QCOMPARE(changes[0].path, QStringLiteral("line\nbreak.txt"));
}

QTEST_MAIN(TestStatusParser)
#include "test_status_parser.moc"
