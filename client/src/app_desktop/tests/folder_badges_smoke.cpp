#include "app_desktop/tests/folder_badges_smoke.h"

#include "app_desktop/desktop_chat_store.h"
#include "app_desktop/design_tokens.h"
#include <QAbstractAnimation>
#include <QAbstractButton>
#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPointer>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSettings>
#include <QThread>
#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void settle() {
    qApp->processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

bool wait(const std::function<bool()>& condition) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 10000) {
        settle();
        if (condition()) {
            return true;
        }
        QThread::msleep(5);
    }
    return condition();
}

void click(QAbstractButton* button) {
    require(button && button->isEnabled(), "The actual folder counter control is unavailable");
    const QPointF local(button->rect().center());
    const QPointF global(button->mapToGlobal(local.toPoint()));
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(button, &press);
    QApplication::sendEvent(button, &release);
    settle();
}

bool count_is(NativeFolderTab* tab, quint64 count, bool muted) {
    return tab && tab->unread_state().count == count && tab->unread_state().muted == muted;
}

int color_distance(QColor left, QColor right) {
    return std::abs(left.red() - right.red()) + std::abs(left.green() - right.green()) +
        std::abs(left.blue() - right.blue());
}

void capture_badge(NativeFolderTab* tab, const QString& path, bool muted) {
    require(tab && !tab->badge_rect().isEmpty(), "An expected visible folder badge is empty");
    const auto image = tab->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    require(image.save(path), "The actual folder badge capture failed");
    using Role = design::NativeDialogColor;
    const auto background = design::native_dialog_color(muted ? Role::UnreadMutedBackground : Role::UnreadBackground);
    const auto foreground = design::native_dialog_color(Role::UnreadForeground);
    const auto ratio = image.devicePixelRatio();
    const auto logical = tab->badge_rect();
    const QRect pixels(qRound(logical.x() * ratio), qRound(logical.y() * ratio),
                       qRound(logical.width() * ratio), qRound(logical.height() * ratio));
    int background_pixels = 0, foreground_pixels = 0;
    for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
        for (int x = pixels.left(); x <= pixels.right(); ++x) {
            if (!image.rect().contains(x, y)) {
                continue;
            }
            const auto color = image.pixelColor(x, y);
            background_pixels += color_distance(color, background) < 30;
            foreground_pixels += color_distance(color, foreground) < 75;
        }
    }
    require(background_pixels >= 6 && foreground_pixels >= 2,
            "The actual folder badge did not paint native background and readable count glyphs");
    if (tab->objectName() == "sidebarFolderTabActive") {
        const auto active_ink = design::native_dialog_color(Role::UnreadForeground);
        const auto actual_background = image.pixelColor(qRound(2 * ratio), image.height() / 2);
        require(color_distance(actual_background, active_ink) > 100,
                "Selected folder foreground and its actual filled background are indistinguishable");
        int title_pixels = 0;
        const int right = qRound((logical.left() - 5) * ratio);
        for (int y = 0; y < image.height(); ++y) {
            for (int x = qRound(12 * ratio); x < right; ++x) {
                title_pixels += color_distance(image.pixelColor(x, y), active_ink) < 75;
            }
        }
        require(title_pixels >= 3, "Selected folder title did not paint readable native active foreground");
    }
}

} // namespace

void verify_folder_badges(const DesktopChatStore& store, const FolderBadgesSmokeActions& actions) {
    require(actions.window && actions.provider && actions.sender && !actions.output.isEmpty(),
            "Folder badges need the owned actual service and output");
    QSettings settings;
    struct Preference {
        QString key;
        bool present = false;
        QVariant value;
    };
    std::array<Preference, 3> previous;
    int next = 0;
    for (const auto* key : {include_muted_folder_chats_key,
                           "notifications/Include muted chats in unread count",
                           "notifications/Count unread messages"}) {
        previous[next++] = {QString::fromLatin1(key), settings.contains(key), settings.value(key)};
    }
    const auto restore = qScopeGuard([&] {
        actions.restore_owner();
        actions.close();
        for (const auto& entry : previous) {
            if (entry.present) {
                settings.setValue(entry.key, entry.value);
            } else {
                settings.remove(entry.key);
            }
        }
        settings.sync();
    });
    settings.remove(include_muted_folder_chats_key);
    settings.setValue("notifications/Include muted chats in unread count", true);
    settings.setValue("notifications/Count unread messages", true);
    const auto provider = actions.provider;
    const auto initial = provider->get_chat_folders();
    require(initial.ok && initial.folders.empty(), "The service folder fixture was not initially empty");
    QFile input(QDir(actions.output).filePath("folder-badges-input.json"));
    require(input.open(QIODevice::ReadOnly), "The real fixture identity input is missing");
    const auto identity = QJsonDocument::fromJson(input.readAll());
    const auto source_user = identity.object().value("source_user_id").toString();
    require(identity.isObject() && !source_user.isEmpty(), "The real fixture identity is invalid");
    const auto carol = provider->open_direct_conversation(source_user.toStdString());
    const auto neutral = provider->open_direct_conversation(provider->user_id());
    require(carol.ok && neutral.ok, "The service could not create the owned source and neutral conversations");
    const auto carol_id = carol.conversation.conversation_id;
    const auto neutral_id = neutral.conversation.conversation_id;
    actions.refresh();
    actions.select_conversation(QString::fromStdString(neutral_id));
    actions.notifications();
    settle();
    auto* page = actions.active();
    require(page && !page->findChild<QWidget*>("notificationFolderCounterRow"),
            "The source folder counter preference appeared without a custom folder");
    actions.close();
    const std::string peer = "conv_alice_bob";
    backend::ChatFolder mixed;
    mixed.id = "badge-mixed";
    mixed.name = "Badge Mixed";
    mixed.included = {peer, carol_id};
    backend::ChatFolder muted;
    muted.id = "badge-muted";
    muted.name = "Badge Muted";
    muted.included = {peer};
    const auto saved = provider->set_chat_folders(initial.revision, {mixed, muted});
    require(saved.ok, "The real custom badge folders could not be saved");
    actions.refresh();
    require(wait([&] { return actions.tab("badge-mixed") && actions.tab("badge-muted"); }),
            "The real folder descriptors did not reach the native tab bar");
    click(actions.tab("badge-mixed"));
    require(actions.selected_folder() == "badge-mixed" && actions.visible_conversations() == 2,
            "The actual folder tab did not retain normal membership/click behavior");
    actions.select_conversation(QString::fromStdString(neutral_id));
    for (int index = 0; index < 3; ++index) {
        require(actions.sender->send_message(peer, "Folder badge incoming " + std::to_string(index)).ok,
                "The real sender could not produce unread messages");
    }
    require(provider->set_conversation_unread_mark(peer, true).ok &&
                provider->set_conversation_unread_mark(carol_id, true).ok &&
                provider->set_conversation_mute(peer, -1).ok,
            "The real source unread and mute settings could not be saved");
    actions.refresh();
    require(wait([&] { return count_is(actions.tab("badge-mixed"), 2, false) &&
                              count_is(actions.tab("badge-muted"), 1, true); }),
            "Mixed/unread-mark/all-muted source counters did not match actual service data");
    const auto source = [&]() -> const DesktopConversation* {
        for (const auto& conversation : store.conversations()) {
            if (conversation.conversation_id == peer) {
                return &conversation;
            }
        }
        return nullptr;
    };
    require(source() && source()->unread_count >= 3 && source()->unread_mark &&
                store.selected_conversation_id() == neutral_id,
            "The actual Core source counts were invented or read by fixture navigation");
    QPointer<NativeFolderTab> mixed_tab(actions.tab("badge-mixed"));
    QPointer<NativeFolderTab> muted_tab(actions.tab("badge-muted"));
    capture_badge(mixed_tab, QDir(actions.output).filePath("folder-badges-mixed.png"), false);
    capture_badge(muted_tab, QDir(actions.output).filePath("folder-badges-muted.png"), true);
    actions.notifications();
    settle();
    const auto toggle = [&]() -> QAbstractButton* {
        auto* current = actions.active();
        return current ? current->findChild<QAbstractButton*>("notificationFolderCounterToggle") : nullptr;
    };
    auto* check = toggle();
    require(check && check->isChecked(), "The source independent muted-folder preference default is not true");
    for (auto* scroll : actions.active()->findChildren<QScrollArea*>()) {
        if (scroll->widget() && scroll->widget()->isAncestorOf(check)) {
            scroll->ensureWidgetVisible(check);
        }
    }
    settle();
    const auto click_row = [&](const char* name) {
        auto* row = actions.active()->findChild<QAbstractButton*>(name);
        require(row, "The actual notification preference row is missing");
        for (auto* scroll : actions.active()->findChildren<QScrollArea*>()) {
            if (scroll->widget() && scroll->widget()->isAncestorOf(row)) {
                scroll->ensureWidgetVisible(row);
            }
        }
        settle();
        click(row);
    };
    const auto tray_before = actions.tray_state();
    click_row("notificationFolderCounterRow");
    require(wait([&] { return count_is(mixed_tab, 1, false) && count_is(muted_tab, 0, false); }),
            "The actual mouse toggle did not exclude muted chats from folder counts");
    require(!settings.value(include_muted_folder_chats_key, true).toBool() &&
                actions.tray_state().count == tray_before.count && actions.tray_state().muted == tray_before.muted,
            "The folder preference changed tray semantics or failed to persist");
    const auto tray_messages = actions.tray_state();
    click_row("notificationRow_Count unread messages");
    const auto tray_chats = actions.tray_state();
    require(tray_messages.count > tray_chats.count && count_is(mixed_tab, 1, false),
            "Folder counts followed the global message-count preference");
    click_row("notificationRow_Include muted chats in unread count");
    require(actions.tray_state().count < tray_chats.count && count_is(mixed_tab, 1, false),
            "Global tray include-muted was not independent of folder counters");
    require(mixed_tab == actions.tab("badge-mixed") && muted_tab == actions.tab("badge-muted") &&
                actions.selected_folder() == "badge-mixed" && actions.visible_conversations() == 2,
            "A counter update rebuilt tabs or changed folder membership/selection");
    require(wait([&] {
        for (auto* animation : actions.active()->findChildren<QAbstractAnimation*>("nativeToggleAnimation")) {
            if (animation->state() == QAbstractAnimation::Running) {
                return false;
            }
        }
        return true;
    }), "The original native toggle animations did not settle within the existing wait");
    require(!check->isChecked(), "The real preference row click did not leave the toggle Off");
    const auto toggle_image = check->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    const auto off_ink = QColor(design::native_settings_colors().muted_icon);
    const auto on_ink = QColor(design::native_settings_colors().checkbox_active);
    int off_pixels = 0, on_pixels = 0;
    for (int y = 0; y < toggle_image.height(); ++y) {
        for (int x = 0; x < toggle_image.width(); ++x) {
            off_pixels += color_distance(toggle_image.pixelColor(x, y), off_ink) < 30;
            on_pixels += color_distance(toggle_image.pixelColor(x, y), on_ink) < 30;
        }
    }
    require(off_pixels >= 3 && off_pixels > on_pixels,
            "The settled folder preference still painted its On state");
    require(toggle_image.save(QDir(actions.output).filePath("folder-badges-toggle-off.png")),
            "The settled toggle capture failed");
    require(actions.active()->grab().save(QDir(actions.output).filePath("folder-badges-preference.png")),
            "The actual folder preference capture failed");
    actions.close();
    actions.notifications();
    settle();
    require(toggle() && !toggle()->isChecked(), "Reopening lost the device-local folder preference");
    const auto old_preference = settings.value(include_muted_folder_chats_key);
    QPointer<QAbstractButton> old_toggle(toggle());
    actions.cover();
    settle();
    require(old_toggle, "The covered counter preference owner unexpectedly retired");
    old_toggle->click();
    require(settings.value(include_muted_folder_chats_key) == old_preference,
            "A covered folder preference callback wrote settings");
    actions.close();
    actions.notifications();
    settle();
    old_toggle = toggle();
    actions.invalidate();
    old_toggle->click();
    require(settings.value(include_muted_folder_chats_key) == old_preference,
            "An old-generation folder preference callback wrote settings");
    actions.restore_owner();
    actions.close();
    actions.refresh();
    require(wait([&] { return actions.tab("badge-mixed") && actions.tab("badge-muted"); }),
            "The current counter tabs did not recover after the owner fixture");
    mixed_tab = actions.tab("badge-mixed");
    muted_tab = actions.tab("badge-muted");
    require(provider->set_conversation_mute(peer, QDateTime::currentMSecsSinceEpoch() + 3000).ok,
            "The real timed source mute could not be saved");
    actions.refresh();
    require(wait([&] { return count_is(muted_tab, 0, false); }), "Timed mute did not start in the real view");
    require(wait([&] { return count_is(muted_tab, 1, false) && count_is(mixed_tab, 2, false); }),
            "Mute expiry did not update native counters without a manual refresh or tray registration");
    require(provider->set_conversation_unread_mark(carol_id, false).ok &&
                provider->set_conversation_mute(peer, -1).ok,
            "The final real read/mute transitions could not be saved");
    settings.setValue(include_muted_folder_chats_key, true);
    actions.refresh();
    require(wait([&] { return count_is(mixed_tab, 1, true) && count_is(muted_tab, 1, true); }),
            "Read/mark transitions did not update the actual folder counters");
    const auto durable = provider->get_chat_folders();
    require(durable.ok && durable.folders.size() == 2 && durable.revision == saved.revision &&
                durable.folders[0].included == mixed.included && durable.folders[1].included == muted.included,
            "Counter preferences changed durable folder membership or revision");

    // Explicit component-only paint/geometry bounds, separate from the service flow.
    NativeFolderTab probe("Literal & <folder>", actions.window);
    probe.setObjectName("sidebarFolderTab");
    probe.ensurePolished();
    probe.set_unread({999, false});
    probe.resize(probe.sizeHint());
    require(probe.badge_text() == "999" && probe.badge_rect().height() == 19 &&
                probe.rect().contains(probe.badge_rect()) && probe.shortcut().isEmpty() &&
                probe.text() == "Literal & <folder>",
            "Native folder literal title/count/badge geometry or accelerators changed");
    probe.set_unread({1000, false});
    probe.resize(probe.sizeHint());
    require(probe.badge_text() == "99+" && probe.rect().contains(probe.badge_rect()),
            "The source folder count overflow label is wrong");
    capture_badge(&probe, QDir(actions.output).filePath("folder-badges-overflow.png"), false);
    probe.set_unread({0, true});
    require(probe.badge_text().isEmpty() && probe.badge_rect().isEmpty() && !probe.unread_state().muted,
            "A zero folder counter still paints a badge");
    QFile report(QDir(actions.output).filePath("folder-badges-result.json"));
    require(report.open(QIODevice::WriteOnly), "The folder badge result could not be recorded");
    report.write(QJsonDocument(QJsonObject{
        {"actor", QString::fromStdString(provider->user_id())},
        {"source", QString::fromStdString(peer)}, {"marked_source", QString::fromStdString(carol_id)},
        {"neutral", QString::fromStdString(neutral_id)}, {"folder_revision", durable.revision},
        {"source_unread", source() ? static_cast<qint64>(source()->unread_count) : -1},
        {"source_marked", source() && source()->unread_mark},
        {"mixed_count", int(mixed_tab->unread_state().count)},
        {"muted_count", int(muted_tab->unread_state().count)}, {"all_muted", mixed_tab->unread_state().muted},
        {"clock_expiry_without_manual_refresh", true}, {"in_place_tabs", true}
    }).toJson());
    std::cout << "[ok] actual folder counters use real unread/message-mark/mute/membership data; native mouse "
                 "independent preference/reopen/covered-stale guards/paint glyphs/live state/clock expiry/in-place tabs; "
                 "component-only literal/zero/overflow geometry; full strip layout remains open\n";
}

} // namespace telegram_like::client::app_desktop
