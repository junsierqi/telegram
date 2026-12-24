#include "app_desktop/tests/reaction_settings_smoke.h"

#include <QAbstractAnimation>
#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 15000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return predicate();
}

void capture(QWidget* page, const QDir& folder, const QString& name) {
    require(wait_for([&] {
                for (auto* animation : page->findChildren<QAbstractAnimation*>()) {
                    if (animation->state() != QAbstractAnimation::Stopped) {
                        return false;
                    }
                }
                return page->isVisible() && !page->visibleRegion().isEmpty();
            }),
            "Reaction page animation did not settle");
    require(page->grab().save(folder.filePath(name + ".png")), "Reaction capture failed");
}
} // namespace

void verify_reaction_settings(const ReactionSettingsSmokeActions& actions) {
    using Source = backend::ReactionNotificationSource;
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("reaction-case"));
    require(input.open(QIODevice::ReadOnly), "Owned reaction case missing");
    const auto scenario = QString::fromUtf8(input.readAll());
    const auto mark = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Reaction marker failed");
    };
    const auto ready = [&] { return actions.controller->settings() && actions.controller->pending() == 0; };
    auto* parent = actions.open_parent();
    auto* master = parent ? parent->findChild<NativeNotificationTypeRow*>("notificationType_Reactions") : nullptr;
    require(master, "Real reaction parent row missing");
    if (scenario != "get-failure" && scenario != "late") {
        require(wait_for(ready), "Actual reaction settings did not load");
    }
    master->detailsButton()->click();
    QPointer<QDialog> page(actions.active());
    require(page && page->objectName() == "projectReactionSettings", "Actual reaction page did not open");
    auto* messages = page->findChild<NativeNotificationTypeRow*>("notificationReaction_messages");
    auto* polls = page->findChild<NativeNotificationTypeRow*>("notificationReaction_polls");
    auto* sender_row = page->findChild<QPushButton*>("notificationReactionSender");
    auto* sender = sender_row ? sender_row->findChild<QAbstractButton*>() : nullptr;
    require(messages && polls && sender, "Reaction native controls missing");
    if (scenario == "get-failure") {
        auto* retry = page->findChild<QPushButton*>("reactionSettingsRetry");
        require(retry && wait_for([&] { return retry->isVisible() && retry->isEnabled(); }),
                "Failed load did not expose retry");
        require(!messages->isEnabled(), "Failed load permitted unsourced changes");
        capture(page, folder, "reaction-load-failure");
        retry->click();
    }
    if (scenario == "late") {
        require(wait_for([&] { return QFile::exists(folder.filePath("reaction-get-held")); }),
                "Actual initial GET was not held");
        mark("reaction-remote-ready");
        require(wait_for([&] {
                    const auto* settings = actions.controller->settings();
                    return settings && settings->revision == 1 && settings->messages_from == Source::Contacts;
                }),
                "Real newer push did not overtake the held GET");
        mark("reaction-get-release");
        require(wait_for(ready) && actions.controller->settings()->revision == 1 &&
                    actions.controller->settings()->messages_from == Source::Contacts,
                "Older GET replaced the newer push");
        capture(page, folder, "reaction-newer-push");
        actions.close_all();
        mark("reaction-ui-passed");
        return;
    }
    require(wait_for(ready), "Reaction retry did not load authoritative settings");
    require(messages->toggleButton()->isChecked() && polls->toggleButton()->isChecked() && sender->isChecked(),
            "Native defaults differ from the service");
    require(sender_row->accessibleDescription() == "On", "Loaded sender switch accessibility state is stale");
    capture(page, folder, "reaction-defaults");
    messages->detailsButton()->click();
    QPointer<QDialog> picker(actions.active());
    require(picker && picker->objectName() == "notificationReactionFromModal", "Native source picker missing");
    auto* group = picker->findChild<QButtonGroup*>();
    require(group && group->checkedId() == 2, "Source picker did not select everyone");
    group->button(1)->click();
    capture(picker, folder, "reaction-source-draft");
    picker->reject();
    require(actions.controller->settings()->revision == 0, "Cancel persisted the source draft");
    messages->detailsButton()->click();
    picker = actions.active();
    group = picker->findChild<QButtonGroup*>();
    require(group->checkedId() == 2, "Cancelled draft leaked into reopening");
    group->button(1)->click();
    QPushButton* save = nullptr;
    for (auto* button : picker->findChildren<QPushButton*>()) {
        if (button->text() == "OK") {
            save = button;
        }
    }
    require(save, "Native source save missing");
    save->click();
    if (scenario == "closed" || scenario == "covered" || scenario == "stale") {
        require(wait_for([&] { return QFile::exists(folder.filePath("reaction-save-held")); }),
                "Actual reaction save was not held");
        QPointer<QDialog> cover;
        if (scenario == "closed") {
            actions.close_all();
        }
        if (scenario == "covered") {
            cover = actions.cover();
        }
        if (scenario == "stale") {
            actions.invalidate();
            QFile witness(folder.filePath("reaction-account-switch.json"));
            require(witness.open(QIODevice::ReadOnly), "Actual reaction account witness missing");
            const auto document = QJsonDocument::fromJson(witness.readAll());
            require(document.isObject(), "Actual reaction account witness malformed");
            const auto account = document.object();
            require(account.value("source_actor").toString() == "u_alice"
                        && account.value("target_actor").toString() == "u_bob",
                    "Reaction stale fixture did not change actual identity");
            for (const auto* field : {"provider_changed", "session_changed", "generation_changed",
                     "source_retained", "source_store_preserved", "independent_store",
                     "canonical_target", "source_request_pending"}) {
                require(account.value(QLatin1String(field)).isBool()
                            && account.value(QLatin1String(field)).toBool(),
                        "Reaction stale fixture did not preserve canonical account isolation");
            }
            require(!actions.controller->settings(), "Old reaction account remained current before release");
        }
        const int completed = actions.controller->completed_requests();
        mark("reaction-save-release");
        require(wait_for([&] {
                    return actions.controller->pending() == 0 &&
                           (scenario == "stale" || actions.controller->completed_requests() > completed);
                }),
                "Held save callback did not complete");
        if (scenario == "stale") {
            QCoreApplication::sendPostedEvents(actions.controller, QEvent::MetaCall);
            require(!actions.controller->settings(), "Old account response remained accessible");
            require(actions.controller->completed_requests() == completed,
                    "Old reaction callback published after actual account switch");
        } else {
            require(actions.controller->settings()->messages_from == Source::Contacts,
                    "Closed or covered valid-account ACK lost its authoritative state");
        }
        if (scenario == "covered") {
            require(cover && actions.active() == cover, "Covered ACK closed a different modal");
            cover->reject();
            require(wait_for([&] { return !picker || !picker->isVisible(); }),
                    "Completed picker did not close on return");
        }
        actions.close_all();
        mark("reaction-ui-passed");
        return;
    }
    if (scenario == "save-failure") {
        auto* error = picker->findChild<QLabel*>("reactionSettingsPickerStatus");
        require(error && wait_for([&] { return error->isVisible() && save->isEnabled(); }),
                "Save failure did not retain draft and retry");
        require(actions.controller->settings()->revision == 0 && group->checkedId() == 1,
                "Failed save changed committed data or lost draft");
        capture(picker, folder, "reaction-save-failure");
        save->click();
    }
    require(wait_for([&] { return ready() && actions.controller->settings()->revision == 1; }),
            "Source save did not reach actual service");
    require(wait_for([&] { return !picker || !picker->isVisible(); }), "Successful picker stayed open");
    require(actions.controller->settings()->messages_from == Source::Contacts &&
                actions.controller->settings()->poll_votes_from == Source::Everyone,
            "Partial source change overwrote poll setting");
    sender->click();
    require(wait_for([&] { return ready() && actions.controller->settings()->revision == 2; }),
            "Sender setting did not persist");
    require(sender_row->accessibleDescription() == "Off", "Saved sender switch accessibility state is stale");
    capture(page, folder, "reaction-saved");
    mark("reaction-remote-ready");
    require(wait_for([&] { return ready() && actions.controller->settings()->revision == 3; }),
            "Second-session reaction update did not reach actual native page");
    require(!polls->toggleButton()->isChecked() && !sender->isChecked(), "Remote partial state rendered incorrectly");
    page->reject();
    master->toggleButton()->click();
    require(wait_for([&] { return ready() && actions.controller->settings()->revision == 4; }),
            "Master disable did not save");
    require(!actions.controller->settings()->enabled(), "Master disable failed OR semantics");
    master->toggleButton()->click();
    require(wait_for([&] { return ready() && actions.controller->settings()->revision == 5; }),
            "Master enable did not save");
    require(actions.controller->settings()->messages_from == Source::Everyone &&
                actions.controller->settings()->poll_votes_from == Source::Everyone &&
                !actions.controller->settings()->show_previews,
            "Master enable did not restore both sources while preserving sender setting");
    master->detailsButton()->click();
    page = actions.active();
    capture(page, folder, "reaction-reopened");
    actions.close_all();
    mark("reaction-ui-passed");
}
} // namespace telegram_like::client::app_desktop
