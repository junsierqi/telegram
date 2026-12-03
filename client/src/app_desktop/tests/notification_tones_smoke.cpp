#include "app_desktop/tests/notification_tones_smoke.h"

#include "app_desktop/notifications/notification_sound_player.h"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QThread>
#include <memory>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer deadline;
    deadline.start();
    while (!ready() && deadline.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

QAction* action(QMenu* menu, const QString& text) {
    if (!menu) {
        return nullptr;
    }
    for (auto* candidate : menu->actions()) {
        if (candidate->text() == text) {
            return candidate;
        }
        if (auto* nested = action(candidate->menu(), text)) {
            return nested;
        }
    }
    return nullptr;
}

void marker(const QDir& folder, const QString& name) {
    QFile file(folder.filePath(name));
    require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Tone workflow marker failed");
}
} // namespace

void verify_notification_tones(const NotificationTonesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("notification-tones-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned tone input missing");
    const auto scenario = QJsonDocument::fromJson(input.readAll()).object()["case"].toString();
    require(actions.host && actions.player && NotificationSoundPlayer::save_master_volume(37),
            "Owned tone player missing");
    QSettings settings;
    settings.setValue("notifications/Play a sound", true);
    settings.setValue("notifications/Desktop notifications", false);
    settings.setValue("notifications/Flash the taskbar icon", false);
    const auto capture = [&](QWidget* widget, const QString& name) {
        require(widget && widget->grab().save(folder.filePath(name + ".png")), "Tone capture failed");
    };
    const auto category = [&](const QString& label) {
        auto* page = actions.open_category(label);
        auto* row = page ? page->findChild<QWidget*>("projectCategorySound") : nullptr;
        auto* toggle = row ? row->findChild<QPushButton*>() : nullptr;
        require(toggle && wait_for([&] { return toggle->isEnabled() && actions.rules().ok; }),
                "Actual category sound control did not load");
        return std::pair(page, toggle);
    };
    const auto open_tone = [&](QDialog* page) {
        auto* tone = page->findChild<QPushButton*>("projectCategoryTone");
        require(tone && wait_for([&] { return tone->isVisible() && tone->isEnabled(); }),
                "Category tone action missing");
        tone->click();
        auto* dialog = actions.tone_dialog();
        require(dialog && dialog->isVisible(), "Native category tone dialog missing");
        return dialog;
    };
    const auto choose_none = [&](QDialog* dialog) {
        auto* none = dialog->findChild<QRadioButton*>("notificationToneNone");
        require(none, "Native No sound choice missing");
        none->click();
    };
    const auto save = [&](QDialog* dialog) {
        auto* button = dialog->findChild<QPushButton*>("notificationToneSave");
        require(button && button->isEnabled(), "Native tone Save disabled");
        button->click();
        return button;
    };
    if (scenario == "closed" || scenario == "stale" || scenario == "covered") {
        const auto [page, toggle] = category("Private chats");
        QPointer<QDialog> dialog = open_tone(page);
        choose_none(dialog);
        const auto before = actions.completed_responses();
        save(dialog);
        require(wait_for([&] { return QFile::exists(folder.filePath("tone-save-started")); }),
                "Actual saved response not held");
        QPointer<QDialog> cover;
        auto dialog_result = std::make_shared<int>(-1);
        if (scenario == "covered") {
            dialog->setAttribute(Qt::WA_DeleteOnClose, false);
            QObject::connect(dialog, &QDialog::finished, actions.host,
                             [dialog_result](int result) { *dialog_result = result; });
            cover = actions.cover();
        } else {
            dialog->reject();
        }
        if (scenario == "stale") {
            actions.invalidate();
        }
        marker(folder, "tone-response-release");
        require(wait_for([&] { return actions.completed_responses() > before; }),
                "Actual tone UI callback not observed");
        if (scenario == "covered") {
            require(dialog && *dialog_result != QDialog::Accepted && cover && cover->isVisible(),
                    "Covered tone completion dismissed another active card");
            require(!actions.rules().category_sound_enabled("private"), "Covered tone save lost account cache");
            cover->reject();
            require(wait_for([&] { return *dialog_result == QDialog::Accepted; }),
                    "Covered tone result did not close after returning to its card");
            if (dialog) {
                dialog->deleteLater();
            }
        } else {
            require(!actions.tone_dialog(), "Closed tone result reopened its dialog");
        }
        if (scenario == "closed") {
            require(actions.rules().ok && !actions.rules().category_sound_enabled("private"),
                    "Closed dialog discarded authoritative saved account cache");
        } else if (scenario == "stale") {
            require(!actions.rules().ok, "Old account result updated current-generation cache");
        }
        actions.close_all();
        return;
    }

    if (scenario == "save-failure") {
        const auto [page, toggle] = category("Private chats");
        QPointer<QDialog> dialog = open_tone(page);
        choose_none(dialog);
        auto* button = save(dialog);
        require(!button->isEnabled(), "Pending tone Save allows duplicate requests");
        button->click();
        auto* status = dialog->findChild<QLabel*>("notificationToneStatus");
        require(status &&
                    wait_for([&] { return status->isVisible() && !status->text().isEmpty() && button->isEnabled(); }),
                "Failed tone save did not retain an actionable error");
        require(actions.rules().category_sound_enabled("private"), "Failed tone save changed cached policy");
        capture(dialog, "notification-tone-error");
        save(dialog);
        require(wait_for([&] { return !dialog || !dialog->isVisible(); }), "Tone retry did not close after success");
        require(!actions.rules().category_sound_enabled("private"), "Successful retry did not update category sound");
        actions.close_all();
        return;
    }

    for (const auto& item :
         {std::pair("Private chats", "private"), std::pair("Groups", "groups"), std::pair("Channels", "channels")}) {
        const auto [page, toggle] = category(QString::fromLatin1(item.first));
        require(toggle->isChecked(), "Fresh category sound unexpectedly off");
        toggle->click();
        require(wait_for([&] { return toggle->isEnabled() && !actions.rules().category_sound_enabled(item.second); }),
                "Category Sound off did not reach service/cache");
        toggle->click();
        require(wait_for([&] { return toggle->isEnabled() && actions.rules().category_sound_enabled(item.second); }),
                "Category Sound on did not reach service/cache");
    }
    auto [page, toggle] = category("Private chats");
    QPointer<QDialog> dialog = open_tone(page);
    capture(dialog, "notification-tone-default");
    choose_none(dialog);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(dialog, &escape);
    require(wait_for([&] { return !dialog || !dialog->isVisible(); }) &&
                actions.rules().category_sound_enabled("private"),
            "Tone Escape committed a draft or retained its dialog");
    dialog = open_tone(page);
    choose_none(dialog);
    save(dialog);
    require(wait_for([&] { return !dialog || !dialog->isVisible(); }) &&
                !actions.rules().category_sound_enabled("private"),
            "Category No sound was not saved");
    auto* category_tone = page->findChild<QPushButton*>("projectCategoryTone");
    require(wait_for([&] { return category_tone && !category_tone->isVisible(); }),
            "Category No sound did not collapse its tone controls");
    capture(page, "notification-category-no-sound");

    const auto peer_action = [&](const QString& text) {
        auto* menu = actions.open_peer_menu();
        auto* selected = action(menu, text);
        require(selected && selected->isEnabled(), "Actual peer sound action missing or unavailable");
        selected->trigger();
        menu->close();
        menu->deleteLater();
    };
    peer_action("Enable sound");
    require(wait_for([&] { return actions.rules().conversation_sound_enabled("conv_alice_bob", "private"); }),
            "Peer enable did not override category No sound");
    peer_action("Select tone");
    dialog = actions.tone_dialog();
    require(dialog, "Peer tone dialog missing");
    choose_none(dialog);
    save(dialog);
    require(wait_for([&] { return !dialog || !dialog->isVisible(); }) &&
                !actions.rules().conversation_sound_enabled("conv_alice_bob", "private"),
            "Peer No sound did not reach service");
    peer_action("Select tone");
    dialog = actions.tone_dialog();
    dialog->findChild<QRadioButton*>("notificationToneDefault")->click();
    save(dialog);
    require(wait_for([&] { return !dialog || !dialog->isVisible(); }) &&
                actions.rules().conversation_sound_enabled("conv_alice_bob", "private"),
            "Peer Default did not restore explicit sound");
    QPointer<QDialog> editor = actions.open_exception(true);
    auto* remove = editor ? editor->findChild<QPushButton*>("removeNotificationException") : nullptr;
    require(remove && remove->isEnabled(), "Real exception Remove missing");
    remove->click();
    require(wait_for([&] { return !editor || !editor->isVisible(); }), "Exception Remove did not finish");
    editor = actions.open_exception(false);
    auto* peers = editor ? editor->findChild<QComboBox*>("notificationExceptionPeer") : nullptr;
    require(peers && peers->findData("conv_alice_bob") >= 0, "Owned peer absent from actual exception picker");
    peers->setCurrentIndex(peers->findData("conv_alice_bob"));
    editor->findChild<QPushButton*>("saveNotificationException")->click();
    require(wait_for([&] { return !editor || !editor->isVisible(); }), "Untouched inherited exception did not save");
    const auto rules = actions.rules();
    require(rules.exceptions.size() == 1 && rules.exceptions[0].inherit_sound &&
                !rules.conversation_sound_enabled("conv_alice_bob", "private"),
            "Unrelated exception save changed inherited silence into an explicit override");

    int sounds = 0;
    actions.player->playback_requested = [&](int volume) {
        require(volume == 37 && actions.player->output_muted(), "Tone policy output is not owned/muted");
        ++sounds;
    };
    struct ClearCallback {
        NotificationSoundPlayer* player;
        ~ClearCallback() { player->playback_requested = {}; }
    } clear{actions.player};
    actions.prepare_incoming();
    marker(folder, "incoming-0-ready");
    require(wait_for([&] { return actions.received("Owned tone policy 0"); }) && sounds == 0,
            "Inherited category No sound played an incoming message");
    marker(folder, "incoming-1-ready");
    require(wait_for([&] { return actions.received("Owned tone policy 1") && sounds == 1; }),
            "Other-device category update did not enable inherited incoming sound");
    require(actions.rules().category_sound_enabled("private"), "Other-device category sound push was not applied");
    actions.player->stop();
}
} // namespace telegram_like::client::app_desktop
