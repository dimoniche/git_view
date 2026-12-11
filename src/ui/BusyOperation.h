#pragma once

#include <QApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QProgressDialog>
#include <QString>
#include <QWidget>
#include <QtConcurrent>

#include <atomic>
#include <memory>
#include <type_traits>
#include <utility>

namespace BusyOperation {

using CancelFlag = std::shared_ptr<std::atomic_bool>;

// Runs work on a worker thread while showing an indeterminate modal progress
// dialog. With a cancel flag the dialog gets a Cancel button that stores true
// into the flag; the work itself must poll the flag and stop early.
template <typename Func>
auto run(QWidget *parent, const QString &label, Func &&func, CancelFlag cancel = {})
    -> std::invoke_result_t<Func>
{
    using Result = std::invoke_result_t<Func>;

    const QString cancelText =
        cancel ? QCoreApplication::translate("BusyOperation", "Cancel") : QString();
    QProgressDialog dialog(label, cancelText, 0, 0, parent);
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.setMinimumDuration(0);
    if (!cancel) {
        dialog.setCancelButton(nullptr);
    }
    dialog.setMinimumWidth(320);
    dialog.setValue(0);

    if (cancel) {
        QObject::connect(&dialog, &QProgressDialog::canceled, &dialog,
                         [cancel]() { cancel->store(true); });
    }

    dialog.show();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

    QFutureWatcher<Result> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run(std::forward<Func>(func)));
    loop.exec();

    dialog.reset();
    return watcher.result();
}

} // namespace BusyOperation
