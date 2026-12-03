#include "app_desktop/tests/message_deletion_smoke.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QThread>

#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready, int timeout_ms = 8000) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < timeout_ms) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

void settle(int duration_ms) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < duration_ms) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
}
} // namespace

void verify_message_deletion(const MessageDeletionSmokeActions& actions) {
    require(actions.host && !actions.evidence.isEmpty(), "Owned deletion fixture directory is required");
    const auto capture = [&](QWidget* widget, const QString& name) {
        if (!actions.evidence.isEmpty()) {
            require(widget, "Deletion capture target disappeared");
            settle(200);
            require(widget->grab().save(QDir(actions.evidence).filePath(name + ".png")),
                    "Deletion screenshot could not be saved");
        }
    };
    const auto click = [&](QDialog* page, bool confirm) {
        auto* button = actions.button(page, confirm);
        require(button && button->isVisible() && button->isEnabled(), "Deletion action is unavailable");
        button->click();
    };
    const auto choose = [](QDialog* page, bool everyone) {
        auto* revoke = page->findChild<QCheckBox*>("deleteForEveryone");
        require(revoke, "Outgoing deletion has no range control");
        revoke->setChecked(everyone);
    };
    const auto completed = [&](const QPointer<QDialog>& page) {
        return wait_for([&] { return actions.idle() && (!page || !page->isVisible()); });
    };
    const QString draft = "Keep this unsent deletion draft";
    actions.set_draft(draft);

    QPointer<QDialog> page(actions.open({"cancel-owned"}, false));
    require(page && page->isVisible(), "Cancel deletion confirmation missing");
    capture(page, "delete-cancel");
    click(page, false);
    require(wait_for([&] { return !page || !page->isVisible(); }) && actions.visible("cancel-owned"),
            "Cancel changed the selected message");

    page = actions.open({"incoming-hide"}, false);
    require(page && !page->findChild<QCheckBox*>("deleteForEveryone"),
            "Incoming own-only deletion exposed an unsupported shared range");
    capture(page, "delete-incoming-own");
    click(page, true);
    require(completed(page) && !actions.visible("incoming-hide"), "Incoming own-only deletion failed");
    require(actions.draft() == draft, "Incoming deletion damaged the unsent draft");

    page = actions.open({"own-hide"}, false);
    require(page, "Outgoing own-only confirmation missing");
    choose(page, false);
    auto* remember = page->findChild<QCheckBox*>("deleteRememberChoice");
    require(remember, "Deletion remember-choice control missing");
    remember->setChecked(true);
    capture(page, "delete-outgoing-own");
    click(page, true);
    require(completed(page) && !actions.visible("own-hide"), "Unchecked outgoing revoke failed");

    page = actions.open({"bulk-own-1", "bulk-own-2"}, true);
    require(page, "Bulk deletion confirmation missing");
    require(!page->findChild<QCheckBox*>("deleteForEveryone")->isChecked(),
            "Remembered own-only preference was not restored");
    choose(page, true);
    capture(page, "delete-bulk-everyone");
    click(page, true);
    require(completed(page) && !actions.visible("bulk-own-1") && !actions.visible("bulk-own-2"),
            "Global selected deletion did not remove the complete batch");
    require(actions.selection().isEmpty(), "Successful batch retained deleted selection");
    require(actions.draft() == draft, "Global deletion damaged the unsent draft");

    page = actions.open({"error-retry"}, true);
    require(page, "Failed-save confirmation missing");
    choose(page, false);
    click(page, true);
    require(wait_for([&] {
        auto* error = page ? page->findChild<QLabel*>("nativeMessageError") : nullptr;
        return actions.idle() && error && error->isVisible() && !error->text().isEmpty();
    }), "Failed save did not retain an actionable error");
    require(actions.visible("error-retry") && actions.selection() == QStringList{"error-retry"},
            "Failed batch discarded its rows or selected IDs");
    capture(page, "delete-save-error");
    click(page, true);
    require(completed(page) && !actions.visible("error-retry"), "Failed-save deletion did not recover");

    page = actions.open({"lost-ack"}, true);
    require(page, "Lost-reply confirmation missing");
    choose(page, false);
    actions.timeout(700);
    click(page, true);
    require(wait_for([&] {
        auto* error = page ? page->findChild<QLabel*>("nativeMessageError") : nullptr;
        return actions.idle() && error && error->isVisible() && !error->text().isEmpty();
    }), "Lost reply did not retain its confirmation and error");
    actions.timeout(5000);
    require(actions.synchronize(true) && !actions.visible("lost-ack"),
            "Authoritative sync did not reconcile the committed lost reply");
    capture(page, "delete-committed-reply-error");
    click(page, true);
    require(completed(page), "A committed deletion could not recover after sync removed its targets");
    require(actions.draft() == draft, "Retry or sync damaged the unsent draft");
    capture(actions.host, "delete-result");

    page = actions.open({"stale-reply"}, false);
    require(page, "Stale-reply confirmation missing");
    choose(page, false);
    click(page, true);
    const auto marker = [&](const char* name) { return QDir(actions.evidence).filePath(name); };
    require(wait_for([&] { return QFile::exists(marker("stale.ready")); }),
            "Actual deletion never reached the held-reply barrier");
    actions.invalidate();
    QFile release(marker("stale.release"));
    require(release.open(QIODevice::WriteOnly) && release.write("release") == 7,
            "Could not release the owned stale reply");
    release.close();
    require(wait_for([&] { return QFile::exists(marker("stale.replied")); }) && actions.synchronize(false),
            "The held reply and subsequent real roundtrip did not complete");
    settle(400);
    require(actions.context_unchanged() && actions.idle(), "Late deletion wrote into the replacement context");
}
} // namespace telegram_like::client::app_desktop
