#include "core/WorkingTreeChange.h"
#include "git/GitProcessRunner.h"
#include "git/GitService.h"
#include "ui/WorkingFileEditorDialog.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QString writeFile(const QTemporaryDir &dir, const QString &name, const QByteArray &bytes)
{
    const QString path = dir.path() + QLatin1Char('/') + name;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return {};
    }
    file.write(bytes);
    file.close();
    return path;
}

WorkingTreeChange untrackedChange(const QString &name)
{
    WorkingTreeChange change;
    change.path = name;
    change.indexStatus = QLatin1Char('?');
    change.workTreeStatus = QLatin1Char('?');
    return change;
}

} // namespace

class TestWorkingFileEditor : public QObject {
    Q_OBJECT

private slots:
    void acceptsUtf8File();
    void acceptsUtf8FileWithBom();
    void rejectsNonUtf8File();
};

void TestWorkingFileEditor::acceptsUtf8File()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    GitProcessRunner runner;
    QVERIFY(runner.run(dir.path(), {QStringLiteral("init")}).success());
    QVERIFY(!writeFile(dir, QStringLiteral("hello.txt"), QByteArray("h\xC3\xA9llo\n")).isEmpty());

    GitService git;
    const WorkingFileEditorDialog::OpenCheck check = WorkingFileEditorDialog::checkEditable(
        &git, dir.path(), QStringLiteral("hello.txt"), untrackedChange(QStringLiteral("hello.txt")),
        WorkingDiffScope::Unstaged);

    QVERIFY2(check.canOpen, qPrintable(check.error));
}

void TestWorkingFileEditor::acceptsUtf8FileWithBom()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    GitProcessRunner runner;
    QVERIFY(runner.run(dir.path(), {QStringLiteral("init")}).success());
    QVERIFY(!writeFile(dir, QStringLiteral("bom.txt"), QByteArray("\xEF\xBB\xBFtext\n")).isEmpty());

    GitService git;
    const WorkingFileEditorDialog::OpenCheck check = WorkingFileEditorDialog::checkEditable(
        &git, dir.path(), QStringLiteral("bom.txt"), untrackedChange(QStringLiteral("bom.txt")),
        WorkingDiffScope::Unstaged);

    QVERIFY2(check.canOpen, qPrintable(check.error));
}

void TestWorkingFileEditor::rejectsNonUtf8File()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    GitProcessRunner runner;
    QVERIFY(runner.run(dir.path(), {QStringLiteral("init")}).success());
    // Latin-1 "café": 0xE9 is not a valid UTF-8 lead byte here.
    QVERIFY(!writeFile(dir, QStringLiteral("latin1.txt"), QByteArray("caf\xE9\n")).isEmpty());

    GitService git;
    const WorkingFileEditorDialog::OpenCheck check = WorkingFileEditorDialog::checkEditable(
        &git, dir.path(), QStringLiteral("latin1.txt"),
        untrackedChange(QStringLiteral("latin1.txt")), WorkingDiffScope::Unstaged);

    QVERIFY(!check.canOpen);
    QVERIFY2(check.error.contains(QStringLiteral("UTF-8")), qPrintable(check.error));
}

QTEST_MAIN(TestWorkingFileEditor)
#include "test_working_file_editor.moc"
