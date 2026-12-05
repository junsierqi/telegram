#include "app_desktop/tests/local_passcode_windows_smoke.h"

#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/security/local_passcode_view.h"

#include <QApplication>
#include <QAbstractAnimation>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QScopeGuard>
#include <QFontMetrics>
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
QLineEdit* visible_input(QWidget* window) {
    QLineEdit* input = nullptr;
    for (auto* candidate : window->findChildren<QLineEdit*>("localUnlockPasscode")) {
        if (candidate->isVisible() && candidate->window() == window) {
            input = candidate;
            break;
        }
    }
    return input;
}
void verify_page(QWidget* window) {
    auto* input = visible_input(window);
    auto* page = input ? dynamic_cast<LocalPasscodeView*>(input->parentWidget()) : nullptr;
    require(page, "The real lock presentation is missing");
    auto* title = page->findChild<QLabel*>("localPasscodeTitle");
    auto* error = page->findChild<QLabel*>("localUnlockError");
    auto* submit = page->findChild<QPushButton*>("localUnlockSubmit");
    auto* logout = page->findChild<QPushButton*>("resetLocalPasscode");
    require(title && error && submit && logout, "The source lock controls are incomplete");
    title->ensurePolished();
    input->ensurePolished();
    submit->ensurePolished();
    logout->ensurePolished();
    const int left = (page->width() - 225) / 2;
    const int top = page->height() / 3;
    require(input->geometry() == QRect(left, top, 225, 61) && input->font().pixelSize() == 16 &&
                input->echoMode() == QLineEdit::Password && input->accessibleName() == "Your passcode",
            "Native password geometry, font or masked placeholder differs from the source");
    require(title->text() == "Enter your local passcode" &&
                title->geometry() == QRect(0, top - 80, page->width(), 80) && title->font().pixelSize() == 19,
            "Native lock header text, font or source position differs");
    require(submit->text() == "Submit" && submit->geometry() == QRect(left, top + 101, 225, 42),
            "Native lock submit size, gap or label differs");
    require(logout->text() == "Log out" && logout->x() == left + (225 - logout->width()) / 2 &&
                logout->y() == submit->y() + 42 + QFontMetrics(logout->font()).ascent() &&
                error->geometry() == QRect(0, top + 61, page->width(), 40),
            "Native logout/error source geometry differs");
    const auto background = native_theme_color("windowBg", QColor(design::active_theme().surface));
    require(page->grab().toImage().pixelColor(0, 0) == background,
            "The real lock background did not follow the active native palette");
    auto* logout_text = logout->findChild<QLabel*>();
    require(logout_text &&
                logout_text->palette().color(QPalette::WindowText) ==
                    native_theme_color("windowActiveTextFg", QColor(design::native_settings_colors().active_text)),
            "The actual logout link did not use its source active-text color");
    const auto submit_role = submit->isEnabled() ? "activeButtonFg" : "activeButtonSecondaryFg";
    require(submit->palette().color(submit->isEnabled() ? QPalette::Active : QPalette::Disabled,
                                    QPalette::ButtonText) == native_theme_color(submit_role, Qt::white),
            "The actual submit label did not follow the source enabled or deriving color");
}
void submit(QWidget* window, const QString& password) {
    auto* input = visible_input(window);
    auto* button = input ? input->parentWidget()->findChild<QPushButton*>("localUnlockSubmit") : nullptr;
    require(input && button, "The visible window has no usable passcode form");
    wait([&] { return button->isEnabled(); }, "Shared passcode retry never became available");
    input->setText(password);
    button->click();
    require(input->echoMode() == QLineEdit::Password && input->text() == password,
            "The native masked passcode input lost the submitted text before a verdict");
}
} // namespace

void verify_local_passcode_windows(const LocalPasscodeWindowsSmokeActions& a) {
    require(a.main_window && a.archive_window && a.enable && a.lock && a.prepare_search && a.reopen_archive &&
                a.all_locked && a.all_unlocked && a.root_owns_key && a.state_preserved && a.search_cancelled &&
                a.set_dark,
            "Multiwindow passcode adapter is incomplete");
    const auto main_size = a.main_window->size();
    const auto archive_size = a.archive_window->size();
    const auto restore = qScopeGuard([&] {
        a.set_dark(false);
        a.main_window->resize(main_size);
        a.archive_window->resize(archive_size);
    });
    const QString password = "Archive-window-passcode";
    a.enable(password);
    require(a.root_owns_key(), "Passcode setup duplicated the key or failed to protect the real account cache");
    a.prepare_search();
    a.lock();
    require(a.main_window->isVisible() && a.archive_window->isVisible() && a.all_locked() && a.search_cancelled(),
            "Lock closed an account window, exposed private content or retained an operable search");
    qApp->processEvents();
    verify_page(a.main_window);
    verify_page(a.archive_window);
    submit(a.archive_window, "Incorrect");
    wait(
        [&] {
            auto* error = a.archive_window->findChild<QLabel*>("localUnlockError");
            return error && error->text() == "Wrong passcode";
        },
        "The archive did not reject the actual incorrect passcode");
    require(a.all_locked() && a.state_preserved(), "Incorrect passcode restored private content or changed view state");
    auto* incorrect = visible_input(a.archive_window);
    require(incorrect, "The actual incorrect passcode field disappeared");
    wait(
        [incorrect] {
            for (auto* animation : incorrect->findChildren<QAbstractAnimation*>()) {
                if (animation->state() == QAbstractAnimation::Running) {
                    return false;
                }
            }
            return true;
        },
        "The native passcode error animation did not settle");
    require(a.main_window->grab().save(QDir(a.evidence).filePath("real-root-passcode-lock.png")) &&
                a.archive_window->grab().save(QDir(a.evidence).filePath("real-archive-passcode-lock.png")),
            "Could not capture both real locked windows");
    require(incorrect && incorrect->selectedText() == "Incorrect" && incorrect->echoMode() == QLineEdit::Password,
            "The real incorrect masked passcode was not selected for replacement");
    a.set_dark(true);
    qApp->processEvents();
    verify_page(a.main_window);
    verify_page(a.archive_window);
    require(a.main_window->grab().save(QDir(a.evidence).filePath("real-root-passcode-dark.png")) &&
                a.archive_window->grab().save(QDir(a.evidence).filePath("real-archive-passcode-dark.png")),
            "Could not capture both native dark lock pages");
    a.main_window->resize(main_size + QSize(110, 60));
    a.archive_window->resize(archive_size + QSize(110, 60));
    qApp->processEvents();
    require(a.main_window->size() != main_size && a.archive_window->size() != archive_size,
            "The actual locked windows did not exercise a resize");
    verify_page(a.main_window);
    verify_page(a.archive_window);
    require(a.main_window->grab().save(QDir(a.evidence).filePath("real-root-passcode-resized.png")) &&
                a.archive_window->grab().save(QDir(a.evidence).filePath("real-archive-passcode-resized.png")),
            "Could not capture the resized native lock pages");
    incorrect->insert("Edited");
    require(incorrect->parentWidget()->findChild<QLabel*>("localUnlockError")->text().isEmpty() &&
                incorrect->toolTip().isEmpty(),
            "Editing the real wrong passcode retained its error state");
    a.set_dark(false);
    a.main_window->resize(main_size);
    a.archive_window->resize(archive_size);
    qApp->processEvents();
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
