#include "app_desktop/tests/owned_conversations_smoke.h"

#include "app_desktop/preview_backend.h"
#include "backend/chat_backend.h"
#include "chat/chat_store.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScopeGuard>
#include <QThread>

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
QDialog* find_dialog(const char* name) {
    for (auto* widget : QApplication::allWidgets()) {
        auto* dialog = qobject_cast<QDialog*>(widget);
        if (dialog && dialog->objectName() == QLatin1String(name) && dialog->isVisible()) {
            return dialog;
        }
    }
    return nullptr;
}

bool is_creator_peer(const chat::Conversation& peer, const std::string& actor, bool channels) {
    const auto role = peer.roles.find(actor);
    return !actor.empty() && role != peer.roles.end() && role->second == "owner" &&
           (channels ? peer.peer_kind == "channel" : peer.peer_kind == "group" || peer.peer_kind == "supergroup") &&
           std::find(peer.participant_user_ids.begin(), peer.participant_user_ids.end(), actor) !=
               peer.participant_user_ids.end();
}
} // namespace

void verify_owned_conversations(const OwnedConversationsSmokeActions& actions) {
    if (!actions.store || !actions.provider || !actions.generation || !actions.logged_in || !actions.open_drawer ||
        !actions.close_drawer || !actions.open_list || !actions.close_all || !actions.render) {
        throw std::runtime_error("Creator workflow callbacks are incomplete");
    }
    auto& store = *actions.store;
    auto& provider = *actions.provider;
    auto& generation = *actions.generation;
    auto& logged_in = *actions.logged_in;
    const auto require = [](bool condition, const char* message) {
        if (!condition) {
            throw std::runtime_error(message);
        }
    };
    const auto settle = [] {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 240) {
            qApp->processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(5);
        }
    };
    require(provider && logged_in && !is_preview_backend(*provider), "Creator list needs real service");
    require(store.current_user_id() == "u_alice" && provider->profile_get().user_id == "u_alice",
            "Creator workflow must run after the primary fixture login");
    const auto original = store;
    const auto original_generation = generation;
    const auto original_provider = provider;
    const auto original_logged_in = logged_in;
    const auto group = provider->create_conversation({"u_bob"}, "Owned menu group");
    const auto channel = provider->create_channel("Owned menu channel", "Creator menu fixture", "");
    require(group.ok && channel.ok, "Real creator menu peers could not be created");
    const auto sync = provider->conversation_sync();
    require(sync.ok, "Creator list sync failed");
    store.apply_sync(sync);
    const auto synced = store;
    const auto restore = qScopeGuard([&] {
        provider = original_provider;
        logged_in = original_logged_in;
        generation = original_generation;
        actions.close_all();
        store = original;
        actions.render();
    });
    const auto context = [&](bool channels) -> QMenu* {
        auto* drawer = actions.open_drawer();
        settle();
        require(drawer, "Actual creator drawer did not open");
        auto* row = drawer->findChild<QPushButton*>(channels ? "drawerNewChannelButton" : "drawerNewGroupButton");
        require(row, "Creator context row missing");
        const auto point = row->rect().center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, point, row->mapToGlobal(point));
        QApplication::sendEvent(row, &event);
        settle();
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        require(menu && menu->objectName() == "drawerOwnedConversationsMenu" && menu->actions().size() == 1,
                "Actual right-click creator menu missing");
        require(menu->actions().front()->text() == (channels ? "My Channels" : "My Groups"),
                "Creator menu label wrong");
        require(!find_dialog("newGroupModal") && !find_dialog("newChannelModal"), "Right-click started creation");
        return menu;
    };
    const auto open = [&](bool channels) -> QDialog* {
        auto* menu = context(channels);
        menu->actions().front()->trigger();
        menu->close();
        settle();
        auto* dialog = qobject_cast<QDialog*>(find_dialog("ownedConversationsModal"));
        require(dialog && dialog->isVisible(), "Creator list did not open");
        return dialog;
    };
    const auto find = [&](QDialog* dialog, const std::string& id) -> QListWidgetItem* {
        require(dialog, "Creator dialog missing");
        auto* list = dialog->findChild<QListWidget*>("ownedConversationsList");
        require(list, "Creator peer list missing");
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toString().toStdString() == id) {
                return list->item(i);
            }
        }
        return nullptr;
    };
    for (bool channels : {false, true}) {
        store = synced;
        auto* dialog = open(channels);
        auto* list = dialog->findChild<QListWidget*>("ownedConversationsList");
        const auto& id = channels ? channel.conversation.conversation_id : group.conversation.conversation_id;
        auto* row = find(dialog, id);
        require(row &&
                    !find(dialog, channels ? group.conversation.conversation_id : channel.conversation.conversation_id),
                "Creator kind/ownership filter wrong");
        for (int i = 0; i < list->count(); ++i) {
            const auto peer_id = list->item(i)->data(Qt::UserRole).toString().toStdString();
            const auto& peers = store.conversation_view();
            const auto peer = std::find_if(peers.begin(), peers.end(),
                                           [&](const auto& value) { return value.conversation_id == peer_id; });
            require(peer != peers.end() && is_creator_peer(*peer, store.current_user_id(), channels),
                    "Foreign creator row displayed");
        }
        if (!actions.evidence.isEmpty()) {
            dialog->grab().save(
                QDir(actions.evidence).filePath(channels ? "owned-channels-runtime.png" : "owned-groups-runtime.png"));
        }
        const auto previous = store.selected_conversation_id();
        dialog->findChild<QPushButton*>("ownedConversationsClose")->click();
        settle();
        require(store.selected_conversation_id() == previous, "Close changed current chat");
        dialog = open(channels);
        row = find(dialog, id);
        list = dialog->findChild<QListWidget*>("ownedConversationsList");
        list->scrollToItem(row);
        settle();
        const auto rect = list->visualItemRect(row);
        require(list->viewport()->rect().contains(rect.center()), "Creator fixture row is outside viewport");
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(rect.center()),
                          QPointF(list->viewport()->mapToGlobal(rect.center())), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(rect.center()),
                            QPointF(list->viewport()->mapToGlobal(rect.center())), Qt::LeftButton, Qt::NoButton,
                            Qt::NoModifier);
        QApplication::sendEvent(list->viewport(), &press);
        QApplication::sendEvent(list->viewport(), &release);
        settle();
        require(store.selected_conversation_id() == id && !find_dialog("ownedConversationsModal"),
                "Real creator row click did not navigate");
    }
    store = synced;
    auto* stale_menu = context(false);
    ++generation;
    stale_menu->actions().front()->trigger();
    stale_menu->close();
    settle();
    require(!find_dialog("ownedConversationsModal"), "Old account context opened creator list");
    generation = original_generation;
    actions.close_drawer();
    settle();
    for (int fault = 0; fault < 9; ++fault) {
        store = synced;
        actions.open_list(false);
        settle();
        auto* dialog = qobject_cast<QDialog*>(find_dialog("ownedConversationsModal"));
        auto* row = find(dialog, group.conversation.conversation_id);
        auto* list = dialog->findChild<QListWidget*>("ownedConversationsList");
        if (fault == 0) {
            ++generation;
        } else if (fault == 1) {
            store.set_account_scope("foreign-creator-fixture");
        } else if (fault == 2) {
            store.set_current_user("foreign-creator-fixture");
        } else if (fault == 5) {
            provider.reset();
        } else {
            auto changed = sync;
            for (auto& peer : changed.conversations) {
                if (peer.conversation_id == group.conversation.conversation_id) {
                    if (fault == 3) {
                        peer.roles[store.current_user_id()] = "admin";
                    } else if (fault == 4) {
                        std::erase(peer.participant_user_ids, store.current_user_id());
                    } else if (fault == 7) {
                        peer.peer_kind = "channel";
                    } else if (fault == 8) {
                        peer.roles[store.current_user_id()] = "member";
                    }
                }
            }
            if (fault == 6) {
                std::erase_if(changed.conversations, [&](const auto& peer) {
                    return peer.conversation_id == group.conversation.conversation_id;
                });
            }
            store.apply_sync(changed);
        }
        const auto before = store.selected_conversation_id();
        list->itemClicked(row);
        require(store.selected_conversation_id() == before, "Stale or no-longer-owned creator selection navigated");
        dialog->reject();
        settle();
        provider = original_provider;
        generation = original_generation;
    }
    store = synced;
    auto empty = sync;
    for (auto& peer : empty.conversations) {
        peer.roles[store.current_user_id()] = "admin";
    }
    store.apply_sync(empty);
    actions.open_list(false);
    settle();
    auto* empty_dialog = qobject_cast<QDialog*>(find_dialog("ownedConversationsModal"));
    require(empty_dialog && empty_dialog->findChild<QListWidget*>("ownedConversationsList")->count() == 0,
            "Admin-only account displayed creator peers");
    empty_dialog->reject();
    settle();
    store = synced;
    const auto was_logged_in = logged_in;
    logged_in = false;
    actions.open_list(false);
    settle();
    auto* unavailable = qobject_cast<QDialog*>(find_dialog("ownedConversationsModal"));
    auto* unavailable_list = unavailable ? unavailable->findChild<QListWidget*>("ownedConversationsList") : nullptr;
    auto* unavailable_status =
        unavailable_list ? unavailable_list->findChild<QLabel*>("conversationListStatus") : nullptr;
    require(unavailable_list && unavailable_list->count() == 0 && unavailable_status &&
                unavailable_status->text() == "Sign in to view your chats.",
            "Unknown account shown as empty success");
    unavailable->reject();
    logged_in = was_logged_in;
    settle();
    std::cout << "[ok ] actual drawer creator menus and service-owned group/channel lists, navigation, Close, "
                 "empty and stale permission guards\n";
}

} // namespace telegram_like::client::app_desktop
