#include "app_desktop/tests/group_pin_smoke.h"

#include "app_desktop/bubble_list_view.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QScrollArea>
#include <QThread>
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* reason) {
    if (!value) {
        throw std::runtime_error(reason);
    }
}

void settle() {
    QApplication::processEvents();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void await(const std::function<bool()>& ready, const char* reason) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        settle();
        QThread::msleep(5);
    }
    require(ready(), reason);
}

void click(QWidget* widget, QPoint point = {}) {
    require(widget && widget->isEnabled(), "Actual group pin control unavailable");
    if (point.isNull()) {
        point = widget->rect().center();
    }
    const QPointF local(point), global(widget->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
    settle();
}

QPushButton* confirm(QDialog* page) {
    if (page) {
        for (auto* button : page->findChildren<QPushButton*>()) {
            if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Yes)) {
                return button;
            }
        }
    }
    return nullptr;
}

std::size_t service_count(backend::ChatBackend& provider, const std::string& id) {
    const auto sync = provider.conversation_sync();
    require(sync.ok, "Actual group pin mirror sync failed");
    for (const auto& peer : sync.conversations) {
        if (peer.conversation_id == id) {
            return std::count_if(peer.messages.begin(), peer.messages.end(), [](const auto& message) {
                return message.pin_action.has_value();
            });
        }
    }
    throw std::runtime_error("Actual group disappeared");
}

void click_link(BubbleListView* view, const std::string& id, const QString& link) {
    require(view, "Actual group message view missing");
    auto* delegate = qobject_cast<BubbleDelegate*>(view->itemDelegate());
    require(delegate, "Actual group delegate missing");
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto index = view->model()->index(row, 0);
        if (index.data(BubbleMessageModel::MessageIdRole).toString() != QString::fromStdString(id)) {
            continue;
        }
        view->scrollTo(index, QAbstractItemView::PositionAtCenter);
        settle();
        QStyleOptionViewItem option;
        option.rect = view->visualRect(index);
        for (int y = option.rect.top() + 12; y < option.rect.bottom(); y += 4) {
            for (int x = option.rect.left(); x < option.rect.right(); x += 3) {
                if (delegate->pin_service_link(option, index, QPoint(x, y)) == link) {
                    click(view->viewport(), QPoint(x, y));
                    return;
                }
            }
        }
    }
    throw std::runtime_error("Actual rendered group pin link missing");
}
} // namespace

void verify_group_pin(const GroupPinSmokeActions& actions) {
    require(actions.host && actions.provider && actions.peer && actions.mirror, "Owned group pin peers missing");
    QSettings prefs;
    const QString key = "notifications/Pinned messages";
    const auto previous = prefs.value(key);
    const bool present = prefs.contains(key);
    const QString desktop_key = "notifications/Desktop notifications";
    const auto previous_desktop = prefs.value(desktop_key);
    const bool desktop_present = prefs.contains(desktop_key);
    const auto restore = qScopeGuard([&] {
        if (present) {
            prefs.setValue(key, previous);
        } else {
            prefs.remove(key);
        }
        if (desktop_present) {
            prefs.setValue(desktop_key, previous_desktop);
        } else {
            prefs.remove(desktop_key);
        }
        actions.host->showNormal();
    });
    prefs.setValue(key, true);
    prefs.setValue(desktop_key, true);
    const auto created = actions.provider->create_conversation({"u_bob"}, "Actual desktop group pins");
    require(created.ok, "Actual native group create failed");
    const auto group = created.conversation.conversation_id;
    const auto sent = actions.peer->send_message(group, "Actual desktop group pin target");
    require(sent.ok, "Actual native group target send failed");
    actions.refresh(group);
    const auto capture = [&](QWidget* widget, const QString& name) {
        settle();
        require(widget && widget->grab().save(QDir(actions.output).filePath(name + ".png")), "Group frame save failed");
    };
    QPointer<QDialog> settings(actions.notification_settings());
    auto* pinned_row = settings ? settings->findChild<QWidget*>("notificationRow_Pinned messages") : nullptr;
    auto* pinned_toggle = pinned_row ? pinned_row->findChild<QPushButton*>() : nullptr;
    require(pinned_toggle && pinned_toggle->isEnabled(), "Actual Pinned messages preference unavailable");
    auto* settings_scroll = settings->findChild<QScrollArea*>("nativeSettingsScrollArea");
    require(settings_scroll, "Actual notification settings scroll missing");
    settings_scroll->ensureWidgetVisible(pinned_row, 0, 20);
    settle();
    require(settings_scroll->viewport()->rect().contains(
        pinned_toggle->mapTo(settings_scroll->viewport(), pinned_toggle->rect().center())),
        "Pinned preference was clicked outside the visible settings viewport");
    click(pinned_toggle);
    require(!prefs.value(key, true).toBool(), "Actual pinned preference did not persist locally");
    click(pinned_toggle);
    require(prefs.value(key, false).toBool(), "Actual pinned preference restoration failed");
    capture(settings, "group-pin-notification-settings");
    settings->reject();
    settle();
    const auto open = [&](bool pin) {
        QPointer<QDialog> page(actions.open(pin, sent.message_id));
        require(page && confirm(page), "Actual group confirmation missing");
        await([&] { return !page || confirm(page)->isEnabled(); }, "Authoritative pin context did not arrive");
        require(page, "Pin context lost its modal");
        return page;
    };
    auto page = open(true);
    auto* option = page->findChild<QCheckBox*>("pinNotifyMembers");
    require(page->width() == 320 && option && option->isChecked(), "Group notify source default/width missing");
    capture(page, "group-pin-default");
    page->reject();
    settle();
    require(service_count(*actions.provider, group) == 0, "Group Cancel created service action");
    page = open(true);
    actions.cover();
    click(confirm(page));
    require(service_count(*actions.provider, group) == 0, "Covered group confirmation sent request");
    actions.close();
    settle();
    page = open(true);
    actions.invalidate();
    click(confirm(page));
    require(page && page->findChild<QLabel*>("nativeMessageError") && service_count(*actions.provider, group) == 0,
            "Stale group confirmation changed service");
    actions.restore();
    actions.close();
    settle();
    page = open(true);
    option = page->findChild<QCheckBox*>("pinNotifyMembers");
    click(option);
    require(!option->isChecked(), "Actual notify choice did not change");
    click(confirm(page));
    await([&] { return !page || !page->isVisible() || page->findChild<QLabel*>("nativeMessageError"); },
          "Actual group pin request did not finish");
    if (page && page->isVisible()) {
        option = page->findChild<QCheckBox*>("pinNotifyMembers");
        require(option && option->isEnabled() && !option->isChecked() && confirm(page)->isEnabled()
                && service_count(*actions.provider, group) == 0, "Denied group pin lost retry choice or fabricated success");
        capture(page, "group-pin-error");
        click(confirm(page));
    }
    await([&] { return !page || !page->isVisible(); }, "Actual group retry/readback did not finish");
    auto current = actions.current();
    require(!current.messages.empty() && current.messages.back().pin_action && current.messages.back().silent
            && !current.messages.back().pin_action->notify_members && service_count(*actions.peer, group) == 1
            && service_count(*actions.mirror, group) == 1, "Actual quiet pin/service row/mirror missing");
    const auto quiet = current.messages.back().message_id;
    require(actions.sidebar_preview().startsWith("Alice pinned ")
            && !actions.sidebar_preview().startsWith("Alice:"), "Sidebar did not use typed service presentation");
    capture(actions.host, "group-pin-quiet-service");
    click_link(actions.messages, quiet, "actor");
    require(actions.profile_user() == "u_alice" && actions.current().conversation_id == group,
            "Service actor link opened wrong profile or changed group");
    actions.close_profile();
    click_link(actions.messages, quiet, "target");
    require(actions.open(true, sent.message_id) == nullptr, "Actual pinned target reopened no-op modal");
    page = open(false);
    require(page->findChildren<QCheckBox*>().isEmpty(), "Group unpin invented notify option");
    click(confirm(page));
    await([&] { return !page || !page->isVisible(); }, "Actual group unpin did not finish");
    page = open(true);
    click(confirm(page));
    await([&] { return !page || !page->isVisible(); }, "Actual group notify-all did not finish");
    current = actions.current();
    require(current.messages.back().pin_action && current.messages.back().pin_action->notify_members
            && !current.messages.back().silent && service_count(*actions.peer, group) == 2,
            "Actual notify-all service lost intent");
    require(actions.provider->set_message_pin_notify(group, sent.message_id, true).ok
            && service_count(*actions.provider, group) == 2, "Actual no-op pin duplicated service history");
    capture(actions.host, "group-pin-notify-service");

    require(actions.provider->set_conversation_mute(group, -1).ok, "Actual group mute failed");
    const auto mention_target = actions.provider->send_message(group, "Actual muted group pinned mention");
    require(mention_target.ok && actions.peer->set_message_pin_notify(group, mention_target.message_id, true).ok,
            "Actual incoming group pinned mention failed");
    actions.refresh(group);
    auto mention = actions.current().messages.back().message_id;
    await([&] { return actions.notification_allowed(mention).has_value(); }, "Actual sender policy stayed unknown");
    require(actions.notification_allowed(mention).value_or(false), "Enabled sender did not allow pinned mention");
    prefs.setValue(key, false);
    require(!actions.notification_allowed(mention).value_or(true), "Local pinned preference ignored");
    prefs.setValue(key, true);
    require(actions.provider->set_conversation_mute("conv_alice_bob", -1).ok
            && actions.provider->update_conversation_history("conv_alice_bob", true, false).ok,
            "Actual hidden sender policy setup failed");
    actions.refresh(group);
    await([&] { return actions.notification_allowed(mention).has_value(); }, "Hidden sender policy did not settle");
    require(!actions.notification_allowed(mention).value_or(true), "Hidden muted sender bypassed mute");
    require(actions.provider->set_conversation_mute("conv_alice_bob", 0).ok, "Actual sender unmute failed");
    actions.refresh(group);
    await([&] { return actions.notification_allowed(mention).value_or(false); }, "Sender unmute stayed stale");
    require(actions.current().muted_until_ms == -1, "Pinned mention changed visible group mute");

    actions.host->hide();
    settle();
    const auto banner_target = actions.provider->send_message(group, "Actual group notification pipeline");
    require(banner_target.ok, "Actual banner target failed");
    actions.refresh(group);
    actions.seed_notifications();
    require(actions.peer->set_message_pin_notify(group, banner_target.message_id, true).ok,
            "Actual banner pin failed");
    await([&] { return actions.notification() != nullptr; }, "Actual muted group pinned banner did not appear");
    const auto* body = actions.notification()->findChild<QLabel*>("notificationBody");
    require(body && body->text().startsWith("Bob pinned ") && !body->text().contains("Bob: Bob")
            && !body->text().contains("Loading"), "Pin banner duplicated sender or lost loaded target");
    capture(actions.notification(), "group-pin-muted-notification");
    actions.notification()->close();
    settle();
    const auto silent_target = actions.provider->send_message(group, "Actual quiet muted group pin");
    require(silent_target.ok && actions.peer->set_message_pin_notify(group, silent_target.message_id, false).ok,
            "Actual quiet notification pin failed");
    std::string silent_event;
    const auto final = actions.provider->conversation_sync();
    require(final.ok, "Actual final group sync failed");
    for (const auto& peer : final.conversations) {
        if (peer.conversation_id == group) {
            silent_event = peer.messages.back().message_id;
        }
    }
    await([&] { return actions.notification_processed(silent_event); }, "Quiet group event was not consumed");
    require(!actions.notification(), "Quiet pinned message bypassed muted group");
    require(actions.provider->set_conversation_mute(group, 0).ok, "Actual group unmute failed");
    const auto quiet_banner = actions.provider->send_message(group, "Actual unmuted quiet pinned banner");
    require(quiet_banner.ok, "Actual quiet banner target failed");
    actions.refresh(group);
    require(actions.peer->set_message_pin_notify(group, quiet_banner.message_id, false).ok,
            "Actual unmuted quiet pin failed");
    await([&] { return actions.notification() != nullptr; }, "Unmuted quiet pin incorrectly suppressed banner");
    capture(actions.notification(), "group-pin-unmuted-quiet-notification");
    actions.notification()->close();
    settle();
    actions.host->showNormal();
    actions.refresh(group);
    capture(actions.host, "group-pin-final");
    std::cout << "[ok] actual group pin modal/quiet/notify/cancel/epoch/covered/retry/service links/mirror/cache/muted/hidden/local/banner\n";
}
} // namespace telegram_like::client::app_desktop
