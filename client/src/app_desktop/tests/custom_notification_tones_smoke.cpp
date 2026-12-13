#include "app_desktop/tests/custom_notification_tones_smoke.h"

#include "app_desktop/notifications/notification_sound_player.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/bubble_list_view.h"
#include <QAbstractButton>
#include <QAbstractAnimation>
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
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

bool capture(QWidget* widget, const QDir& folder, const QString& name) {
    const bool settled = wait_for([&] {
        for (auto* animation : widget->findChildren<QAbstractAnimation*>()) {
            if (animation->state() != QAbstractAnimation::Stopped) {
                return false;
            }
        }
        for (auto* slider : widget->findChildren<QSlider*>()) {
            if (slider->isVisible() && !slider->visibleRegion().contains(slider->rect())) {
                return false;
            }
        }
        for (auto* label : widget->findChildren<QLabel*>()) {
            if (label->isVisible() && label->text().endsWith('%') && !label->visibleRegion().contains(label->rect())) {
                return false;
            }
        }
        return true;
    });
    const auto path = folder.filePath(name + (settled ? ".png" : "-unsettled.png"));
    return widget->grab().save(path) && settled;
}

QAction* find_action(QMenu* menu, const QString& text) {
    if (!menu) {
        return nullptr;
    }
    for (auto* action : menu->actions()) {
        if (action->text() == text) {
            return action;
        }
        if (auto* nested = find_action(action->menu(), text)) {
            return nested;
        }
    }
    return nullptr;
}

struct PlayerCallbacks {
    NotificationSoundPlayer* player;
    ~PlayerCallbacks() {
        player->finished = {};
        player->playback_error = {};
        player->playback_requested = {};
    }
};
} // namespace

void verify_custom_notification_tones(const NotificationTonesSmokeActions& actions) {
    const QDir evidence(actions.evidence);
    QFile input(evidence.filePath("custom-notification-tones-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned custom tone input missing");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = config["case"].toString("success");
    const auto marker = [&](const QString& name) {
        QFile file(evidence.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Custom workflow marker failed");
    };
    const auto expected_hash = config["sha256"].toString().toLatin1();
    const auto plays = std::make_shared<int>(0);
    actions.player->playback_requested = [plays](int) { ++*plays; };
    auto* page = actions.open_category("Private chats");
    auto* open = page ? page->findChild<QPushButton*>("projectCategoryTone") : nullptr;
    require(open && wait_for([&] { return open->isEnabled() && open->isVisible(); }),
            "Category sound page did not load");
    if (scenario == "catalog-late") {
        auto* row = dynamic_cast<NativeSettingsRow*>(open);
        require(row && row->value() == "Default", "Late catalogue did not start with the temporary default label");
        require(wait_for([&] { return QFile::exists(evidence.filePath("custom-catalog-held")); }),
                "Account catalogue response was not held");
        require(capture(page, evidence, "custom-catalog-before"),
                "Late catalogue before capture failed");
        marker("custom-catalog-release");
        const auto name = QFileInfo(config["fixture"].toString()).completeBaseName();
        require(wait_for([&] { return row->value() == name; }),
                "Late catalogue did not refresh the selected tone label");
        require(*plays == 0, "A late catalogue update played a sound without a click");
        require(capture(page, evidence, "custom-catalog-after"),
                "Late catalogue after capture failed");
        actions.player->playback_requested = {};
        actions.close_all();
        marker("custom-ui-complete");
        return;
    }
    open->click();
    QPointer<QDialog> dialog(actions.tone_dialog());
    require(dialog, "Custom sound dialog missing");
    auto* upload = dialog->findChild<QPushButton*>("notificationToneUpload");
    require(upload && wait_for([&] { return upload->isEnabled(); }), "Real service upload capability missing");
    dialog->findChild<QRadioButton*>("notificationToneNone")->click();
    const auto choose_file = [&] {
        upload->click();
        auto* picker = dialog->findChild<QFileDialog*>("notificationToneFilePicker");
        require(picker && picker->isVisible(), "Actual MP3 picker did not open");
        picker->selectFile(config["fixture"].toString());
        require(QMetaObject::invokeMethod(picker, "accept", Qt::DirectConnection),
                "MP3 picker could not accept fixture");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };
    choose_file();
    if (scenario == "upload-failure") {
        auto* status = dialog->findChild<QLabel*>("notificationToneStatus");
        require(
            wait_for([&] { return status && status->isVisible() && !status->text().isEmpty() && upload->isEnabled(); }),
            "Failed upload did not retain an actionable error");
        require(dialog->property("notificationToneSelectedId").toString().isEmpty(), "Failed upload selected a sound");
        require(capture(dialog, evidence, "custom-tone-upload-error"), "Upload error capture failed");
        choose_file();
    }
    require(wait_for([&] {
                return dialog && !dialog->property("notificationTonePending").toBool() &&
                       !dialog->property("notificationToneSelectedId").toString().isEmpty() &&
                       dialog->findChild<QRadioButton*>("notificationToneCustom_" +
                                                        dialog->property("notificationToneSelectedId").toString());
            }),
            "Uploaded sound did not become the draft selection");
    const auto id = dialog->property("notificationToneSelectedId").toString();
    require(actions.rules().category_tone_id("private").empty(), "Upload prematurely changed account selection");
    auto* option = dialog->findChild<QRadioButton*>("notificationToneCustom_" + id);
    require(option && option->isChecked(), "Uploaded sound radio selection missing");
    require(*plays == 0, "Upload changed the draft by playing a sound without a click");
    bool ended = false;
    QString playback_error;
    PlayerCallbacks callbacks{actions.player};
    actions.player->finished = [&] { ended = true; };
    actions.player->playback_error = [&](const QString& error) { playback_error = error; };
    // Wait for account-scoped byte prefetch before triggering the actual radio preview.
    require(wait_for([&] {
                dialog->findChild<QRadioButton*>("notificationToneDefault")->click();
                option->click();
                return actions.player->source_sha256() == expected_hash;
            }),
            "Radio preview did not use the uploaded custom bytes");
    require(wait_for([&] { return ended || !playback_error.isEmpty(); }) && playback_error.isEmpty(),
            "Uploaded custom audio did not decode to completion");
    actions.player->finished = {};
    actions.player->playback_error = {};
    require(capture(dialog, evidence, "custom-tone-uploaded"), "Custom sound capture failed");
    const auto before = actions.completed_responses();
    auto* save = dialog->findChild<QPushButton*>("notificationToneSave");
    save->click();
    if (scenario == "closed" || scenario == "stale" || scenario == "covered") {
        require(wait_for([&] { return QFile::exists(evidence.filePath("custom-save-started")); }),
                "Custom save response was not held");
        QPointer<QDialog> cover;
        auto result = std::make_shared<int>(-1);
        if (scenario == "covered") {
            dialog->setAttribute(Qt::WA_DeleteOnClose, false);
            QObject::connect(dialog, &QDialog::finished, actions.host, [result](int value) { *result = value; });
            cover = actions.cover();
        } else {
            dialog->reject();
        }
        if (scenario == "stale") {
            actions.invalidate();
        }
        marker("custom-response-release");
        require(wait_for([&] { return actions.completed_responses() > before; }), "Held custom callback missing");
        if (scenario == "covered") {
            require(dialog && cover && cover->isVisible() && *result != QDialog::Accepted,
                    "Custom sound completion dismissed the covering card");
            cover->reject();
            require(wait_for([&] { return *result == QDialog::Accepted; }),
                    "Covered custom dialog did not close on return");
            if (dialog) {
                dialog->deleteLater();
            }
        } else if (scenario == "stale") {
            require(!actions.rules().ok, "Old custom completion updated a new session");
        } else {
            require(actions.rules().category_tone_id("private") == id.toStdString(),
                    "Closed custom dialog discarded the authoritative selection");
        }
        actions.close_all();
        marker("custom-ui-complete");
        return;
    }
    if (scenario == "save-failure") {
        auto* status = dialog->findChild<QLabel*>("notificationToneStatus");
        require(
            wait_for([&] { return status && status->isVisible() && !status->text().isEmpty() && save->isEnabled(); }),
            "Failed custom selection did not retain a retryable error");
        require(actions.rules().category_tone_id("private").empty(), "Failed custom save changed the account cache");
        require(capture(dialog, evidence, "custom-tone-save-error"), "Error capture failed");
        save->click();
    }
    require(wait_for([&] { return !dialog || !dialog->isVisible(); }), "Custom selection did not save and close");
    require(actions.rules().category_tone_id("private") == id.toStdString(), "Custom category policy did not persist");
    actions.close_all();
    page = actions.open_category("Private chats");
    open = page->findChild<QPushButton*>("projectCategoryTone");
    require(wait_for([&] { return open->isEnabled() && open->isVisible(); }), "Category reopen failed");
    const auto before_reopen = *plays;
    open->click();
    dialog = actions.tone_dialog();
    require(wait_for([&] {
                auto* current = dialog->findChild<QRadioButton*>("notificationToneCustom_" + id);
                return current && current->isChecked();
            }),
            "Persisted custom selection was not restored");
    require(*plays == before_reopen, "Reopening the catalogue played a sound without user interaction");
    const auto before_repeat = *plays;
    dialog->findChild<QRadioButton*>("notificationToneCustom_" + id)->click();
    require(*plays == before_repeat + 1, "Clicking the already selected custom sound did not preview it again");
    if (scenario == "delete" || scenario == "delete-failure") {
        const auto remove = [&] {
            auto* current = dialog->findChild<QRadioButton*>("notificationToneCustom_" + id);
            current->customContextMenuRequested(QPoint(8, 8));
            auto* menu = dialog->findChild<QMenu*>("notificationToneDeleteMenu");
            require(menu && menu->actions().size() == 1 && menu->actions().front()->text() == "Delete",
                    "Custom sound Delete context menu missing");
            menu->actions().front()->trigger();
            menu->close();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        };
        remove();
        if (scenario == "delete-failure") {
            auto* status = dialog->findChild<QLabel*>("notificationToneStatus");
            require(wait_for([&] {
                        return status && status->isVisible() && !status->text().isEmpty() &&
                               !dialog->property("notificationTonePending").toBool();
                    }),
                    "Failed deletion did not retain a retryable error");
            require(actions.rules().category_tone_id("private") == id.toStdString(),
                    "Failed deletion removed the policy");
            require(capture(dialog, evidence, "custom-tone-delete-error"),
                    "Delete error capture failed");
            remove();
        }
        require(wait_for([&] {
                    return !dialog->findChild<QRadioButton*>("notificationToneCustom_" + id) &&
                           actions.rules().category_tone_id("private").empty();
                }),
                "Deleted sound retained a radio row or authoritative selection");
        require(dialog->findChild<QRadioButton*>("notificationToneDefault")->isChecked(),
                "Deleting the selected sound did not restore Default");
        require(capture(dialog, evidence, "custom-tone-deleted"), "Delete capture failed");
        actions.close_all();
        marker("custom-ui-complete");
        return;
    }
    dialog->findChild<QRadioButton*>("notificationToneDefault")->click();
    dialog->reject();
    require(actions.rules().category_tone_id("private") == id.toStdString(), "Cancel wrote a draft tone selection");
    actions.close_all();
    auto* peer_menu = actions.open_peer_menu();
    auto* select_tone = find_action(peer_menu, "Select tone");
    require(select_tone, "Actual peer tone menu action missing");
    select_tone->trigger();
    peer_menu->close();
    dialog = actions.tone_dialog();
    require(dialog && wait_for([&] { return dialog->findChild<QRadioButton*>("notificationToneCustom_" + id); }),
            "Peer custom tone list missing");
    auto* volume = dialog->findChild<QSlider*>("notificationToneVolume");
    dialog->findChild<QRadioButton*>("notificationToneNone")->click();
    require(volume && wait_for([&] { return !volume->isVisible(); }), "Peer No sound kept the volume slider visible");
    upload = dialog->findChild<QPushButton*>("notificationToneUpload");
    require(wait_for([&] { return upload->isEnabled(); }), "Peer duplicate upload action disabled");
    const auto before_duplicate = *plays;
    choose_file();
    require(wait_for(
                [&] { return dialog->property("notificationToneSelectedId").toString() == id && volume->isVisible(); }),
            "Upload from No sound did not restore the peer custom selection and volume slider");
    require(*plays == before_duplicate, "Duplicate upload triggered an unsolicited preview");
    require(capture(dialog, evidence, "custom-tone-peer-upload"), "Peer tone capture failed");
    dialog->findChild<QPushButton*>("notificationToneSave")->click();
    require(wait_for([&] { return !dialog || !dialog->isVisible(); }), "Peer custom tone save did not close");
    const auto peer_rules = actions.rules();
    require(std::any_of(peer_rules.exceptions.begin(), peer_rules.exceptions.end(),
                        [&](const auto& entry) {
                            return entry.conversation_id == "conv_alice_bob" && !entry.inherit_sound &&
                                   entry.tone_id == id.toStdString();
                        }),
            "Peer custom tone override did not persist");
    actions.close_all();
    ended = false;
    auto* chats = actions.host->findChild<QListWidget*>("chatList");
    require(chats, "Actual chat list missing before voice context");
    bool activated_chat = false;
    for (int row = 0; row < chats->count(); ++row) {
        auto* item = chats->item(row);
        if (item->data(Qt::UserRole).toString() == "conv_alice_bob") {
            chats->setCurrentItem(item);
            chats->itemClicked(item);
            activated_chat = true;
            break;
        }
    }
    require(activated_chat, "Actual voice conversation row missing");
    QPointer<BubbleListView> history;
    require(!config["voice_message_id"].toString().isEmpty(), "Owned actual chat voice missing");
    const auto loaded = wait_for([&] {
        for (auto* candidate : actions.host->findChildren<BubbleListView*>()) {
            if (candidate->isVisible() && !candidate->model()->match(candidate->model()->index(0, 0),
                    BubbleMessageModel::MessageIdRole, config["voice_message_id"].toString(),
                    1, Qt::MatchExactly).empty()) {
                history = candidate;
                return true;
            }
        }
        return false;
    });
    if (!loaded) {
        for (auto* candidate : actions.host->findChildren<BubbleListView*>()) {
            std::cerr << "Voice fixture view " << candidate->objectName().toStdString()
                      << " visible=" << candidate->isVisible() << " rows=" << candidate->model()->rowCount() << '\n';
        }
    }
    require(loaded, "Normal chat activation did not load the actual voice message");
    bool saved_from_chat = false;
    QTimer::singleShot(0, actions.host, [&] {
        auto* menu = actions.host->findChild<QMenu*>("messageContextMenu");
        auto* save_voice = find_action(menu, "Save for Notifications");
        if (save_voice) {
            saved_from_chat = true;
            save_voice->trigger();
        }
        if (menu) {
            menu->close();
        }
    });
    history->messageContextMenuRequested(config["voice_message_id"].toString(), history->mapToGlobal(QPoint(80, 80)));
    require(saved_from_chat, "Actual eligible voice context menu omitted Save for Notifications");
    peer_menu = actions.open_peer_menu();
    select_tone = find_action(peer_menu, "Select tone");
    require(select_tone, "Peer tone menu reopen missing");
    select_tone->trigger();
    peer_menu->close();
    dialog = actions.tone_dialog();
    require(dialog && wait_for([&] {
        for (auto* choice : dialog->findChildren<QRadioButton*>()) {
            if (choice->text() == "voice" && !choice->property("notificationToneId").toString().isEmpty()) {
                return true;
            }
        }
        return false;
    }), "Saved chat voice did not appear in the actual account tone chooser");
    require(capture(dialog, evidence, "custom-tone-chat-voice"), "Chat voice capture failed");
    dialog->reject();
    actions.close_all();
    ended = false;
    playback_error.clear();
    actions.player->finished = [&] { ended = true; };
    actions.player->playback_error = [&](const QString& error) { playback_error = error; };
    actions.prepare_incoming();
    QFile incoming(evidence.filePath("custom-incoming-ready"));
    require(incoming.open(QIODevice::WriteOnly) && incoming.write("ready") == 5, "Incoming marker failed");
    incoming.close();
    require(wait_for([&] { return actions.received("Owned custom incoming sound"); }),
            "Actual incoming message was not delivered to the desktop");
    require(actions.player->source_sha256() == expected_hash && actions.player->output_muted(),
            "Incoming notification did not use the selected account sound and muted test output");
    require(wait_for([&] { return ended || !playback_error.isEmpty(); }) && playback_error.isEmpty(),
            "Actual incoming custom notification did not decode to completion");
    marker("custom-ui-complete");
}
} // namespace telegram_like::client::app_desktop
