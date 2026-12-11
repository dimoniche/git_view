#pragma once

#include "git/GitService.h"

#include <QDialog>

class QListWidget;
class QPushButton;

class StashDialog : public QDialog {
    Q_OBJECT

public:
    explicit StashDialog(const QString &repoPath, GitService *git, QWidget *parent = nullptr);

    bool wasModified() const { return m_modified; }

private slots:
    void reload();
    void applySelected();
    void popSelected();
    void dropSelected();
    void updateButtons();

private:
    int selectedIndex() const;
    void runStashAction(const QString &title, bool applies,
                        GitProcessResult (GitService::*action)(const QString &, int) const);

    GitService *m_git = nullptr;
    QString m_repoPath;
    bool m_modified = false;

    QListWidget *m_list = nullptr;
    QPushButton *m_applyButton = nullptr;
    QPushButton *m_popButton = nullptr;
    QPushButton *m_dropButton = nullptr;
};
