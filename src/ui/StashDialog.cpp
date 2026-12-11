#include "ui/StashDialog.h"

#include "ui/BusyOperation.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

StashDialog::StashDialog(const QString &repoPath, GitService *git, QWidget *parent)
    : QDialog(parent)
    , m_git(git)
    , m_repoPath(repoPath)
{
    setWindowTitle(tr("Stashes"));
    resize(560, 360);

    auto *layout = new QVBoxLayout(this);

    auto *hint = new QLabel(
        tr("Saved stashes for this repository. Apply keeps the stash, pop applies and removes it."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    m_list = new QListWidget(this);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(m_list, 1);

    auto *buttons = new QHBoxLayout();
    m_applyButton = new QPushButton(tr("Apply"), this);
    m_popButton = new QPushButton(tr("Pop"), this);
    m_dropButton = new QPushButton(tr("Drop"), this);
    auto *refreshButton = new QPushButton(tr("Refresh"), this);
    buttons->addWidget(m_applyButton);
    buttons->addWidget(m_popButton);
    buttons->addWidget(m_dropButton);
    buttons->addStretch();
    buttons->addWidget(refreshButton);
    layout->addLayout(buttons);

    auto *closeBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(closeBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(closeBox);

    connect(m_list, &QListWidget::itemSelectionChanged, this, &StashDialog::updateButtons);
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this]() { popSelected(); });
    connect(m_applyButton, &QPushButton::clicked, this, &StashDialog::applySelected);
    connect(m_popButton, &QPushButton::clicked, this, &StashDialog::popSelected);
    connect(m_dropButton, &QPushButton::clicked, this, &StashDialog::dropSelected);
    connect(refreshButton, &QPushButton::clicked, this, &StashDialog::reload);

    reload();
}

void StashDialog::reload()
{
    m_list->clear();
    if (!m_git) {
        updateButtons();
        return;
    }

    const std::vector<StashEntry> stashes = m_git->stashes(m_repoPath);
    for (const StashEntry &stash : stashes) {
        auto *item = new QListWidgetItem(
            QStringLiteral("%1 — %2").arg(stash.ref, stash.description), m_list);
        item->setData(Qt::UserRole, stash.index);
    }

    if (m_list->count() == 0) {
        auto *empty = new QListWidgetItem(tr("(no stashes)"), m_list);
        empty->setFlags(Qt::NoItemFlags);
    }

    updateButtons();
}

int StashDialog::selectedIndex() const
{
    const QListWidgetItem *item = m_list ? m_list->currentItem() : nullptr;
    if (!item) {
        return -1;
    }
    return item->data(Qt::UserRole).toInt();
}

void StashDialog::updateButtons()
{
    const bool hasSelection = selectedIndex() >= 0;
    m_applyButton->setEnabled(hasSelection);
    m_popButton->setEnabled(hasSelection);
    m_dropButton->setEnabled(hasSelection);
}

void StashDialog::applySelected()
{
    runStashAction(tr("Apply stash"), true, &GitService::stashApply);
}

void StashDialog::popSelected()
{
    runStashAction(tr("Pop stash"), true, &GitService::stashPop);
}

void StashDialog::dropSelected()
{
    const int index = selectedIndex();
    if (index < 0) {
        return;
    }

    const auto answer = QMessageBox::warning(
        this, tr("Drop stash"),
        tr("Permanently delete stash@{%1}?\n\nThis cannot be undone.").arg(index),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }

    runStashAction(tr("Drop stash"), false, &GitService::stashDrop);
}

void StashDialog::runStashAction(const QString &title, bool applies,
                                 GitProcessResult (GitService::*action)(const QString &,
                                                                        int) const)
{
    const int index = selectedIndex();
    if (index < 0 || !m_git) {
        return;
    }

    const GitProcessResult result = BusyOperation::run(
        this, title, [this, index, action]() { return (m_git->*action)(m_repoPath, index); });

    if (!result.success()) {
        QStringList parts{m_git->lastError(), result.stderrText.trimmed()};
        parts.removeAll(QString());
        QMessageBox::critical(this, title, parts.join(QStringLiteral("\n\n")));
        reload();
        return;
    }

    if (applies) {
        m_modified = true;
    }
    reload();
}
