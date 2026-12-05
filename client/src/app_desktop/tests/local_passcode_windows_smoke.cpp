#include "app_desktop/tests/local_passcode_windows_smoke.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QThread>
#include <QWidget>

#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
void wait(const std::function<bool()>& ready, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
    require(ready(), message);
}
void submit(QWidget* window, const QString& password) {
    QLineEdit* input = nullptr;
    for (auto* candidate : window->findChildren<QLineEdit*>("localUnlockPasscode")) {
        if (candidate->isVisible() && candidate->window() == window) {
            input = candidate;
            break;
        }
    }
    auto* button = input ? input->parentWidget()->findChild<QPushButton*>("localUnlockSubmit") : nullptr;
    require(input && button, "The visible window has no usable passcode form");
    wait([&] { return button->isEnabled(); }, "Shared passcode retry never became available");
    input->setText(password);
    button->click();
    require(input->text().isEmpty(), "Submitted transient passcode remained in the input");
}
} // namespace

void verify_local_passcode_windows(const LocalPasscodeWindowsSmokeActions& a) {
    require(a.main_window && a.archive_window && a.enable && a.lock && a.prepare_search && a.reopen_archive &&
                a.all_locked && a.all_unlocked && a.root_owns_key && a.state_preserved && a.search_cancelled,
            "Multiwindow passcode adapter is incomplete");
    const QString password = "Archive-window-passcode";
    a.enable(password);
    require(a.root_owns_key(), "Passcode setup duplicated the key or failed to protect the real account cache");
    a.prepare_search();
    a.lock();
    require(a.main_window->isVisible() && a.archive_window->isVisible() && a.all_locked() && a.search_cancelled(),
            "Lock closed an account window, exposed private content or retained an operable search");
    submit(a.archive_window, "Incorrect");
    wait(
        [&] {
            auto* error = a.archive_window->findChild<QLabel*>("localUnlockError");
            return error && error->text() == "Incorrect passcode";
        },
        "The archive did not reject the actual incorrect passcode");
    require(a.all_locked() && a.state_preserved(), "Incorrect passcode restored private content or changed view state");
    require(a.main_window->grab().save(QDir(a.evidence).filePath("real-root-passcode-lock.png")) &&
                a.archive_window->grab().save(QDir(a.evidence).filePath("real-archive-passcode-lock.png")),
            "Could not capture both real locked windows");
    submit(a.archive_window, password);
    wait(a.all_unlocked, "Correct archive passcode did not restore all account views");
    require(a.root_owns_key() && a.state_preserved(), "Unlock lost account state or copied the key/provider");
    require(a.archive_window->grab().save(QDir(a.evidence).filePath("real-archive-passcode-restored.png")),
            "Could not capture the restored archive");
    a.lock();
    a.archive_window->close();
    require(a.archive_window->isHidden() && a.all_locked(), "Closing a locked archive unlocked the account");
    submit(a.main_window, password);
    wait(a.all_unlocked, "Root unlock failed with a hidden retained archive");
    require(a.archive_window->isHidden() && a.state_preserved(), "Unlock reopened a closed archive or lost its draft");
    a.reopen_archive();
    require(a.archive_window->isVisible() && a.state_preserved() && a.root_owns_key(),
            "Reopening the unlocked archive lost its independent account state");
    a.lock();
    submit(a.archive_window, password);
    a.archive_window->close();
    wait(a.all_unlocked, "Closing the initiating archive lost the root-owned credential verification");
    require(a.archive_window->isHidden() && a.state_preserved() && a.root_owns_key(),
            "A late credential result reopened its closed archive or lost the root key");
    a.reopen_archive();
}
} // namespace telegram_like::client::app_desktop
