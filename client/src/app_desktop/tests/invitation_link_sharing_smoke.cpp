#include "app_desktop/tests/invitation_link_sharing_smoke.h"

#include "app_desktop/tests/profile_stories_smoke.h"
#include "app_desktop/sharing/link_sharing_controller.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_local_passcode.h"
#include "chat/chat_store.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QJsonArray>
#include <QSettings>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontMetrics>
#include <QScopeGuard>
#include <QScrollArea>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>

#include <algorithm>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <set>
#include <sstream>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void settle(int milliseconds = 30) {
    QElapsedTimer timer;
    timer.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    } while (timer.elapsed() < milliseconds);
}

bool wait(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 8000) {
        settle(5);
    }
    return predicate();
}

void tap(QWidget* widget, std::optional<QPoint> position = std::nullopt) {
    require(widget && widget->isVisible() && widget->isEnabled(), "Actual Invitation click target unavailable");
    const auto point = QPointF(position.value_or(widget->rect().center()));
    for (auto* parent = widget->parentWidget(); parent; parent = parent->parentWidget()) {
        if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
            scroll->ensureWidgetVisible(widget, 8, 8);
            settle();
            require(scroll->viewport()->rect().contains(widget->mapTo(scroll->viewport(), point.toPoint())),
                "Actual invitation click target remains outside its scroll viewport");
            break;
        }
    }
    QMouseEvent press(QEvent::MouseButtonPress, point, widget->mapToGlobal(point),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, widget->mapToGlobal(point),
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
    settle();
}

QMenu* popup(const QString& name) {
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* menu = qobject_cast<QMenu*>(widget);
        if (menu && menu->isVisible() && menu->objectName() == name) {
            return menu;
        }
    }
    return nullptr;
}

void choose(QMenu* menu, const QString& text) {
    require(menu, "Actual Invitation popup unavailable");
    for (auto* action : menu->actions()) {
        if (action->text() == text && action->isEnabled()) {
            menu->close();
            action->trigger();
            settle();
            return;
        }
    }
    throw std::runtime_error("Actual Invitation menu action missing: " + text.toStdString());
}

std::vector<chat::PendingTextSend> invitation_intents(const chat::ChatStore& store) {
    std::vector<chat::PendingTextSend> result;
    for (const auto& peer : store.conversations()) {
        for (const auto& message : peer.messages) {
            const auto intent = store.pending_text_send(peer.conversation_id, message.message_id);
            if (intent && intent->text.starts_with("telegram-like://join/")) {
                result.push_back(*intent);
            }
        }
    }
    return result;
}

chat::ChatStore protected_snapshot(const QDir& folder,
    const QString& phase, const std::string& actor, const std::string& scope, const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Actual Invitation sharing protected cache missing");
    const auto bytes = file.readAll();
    file.close();
    auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
    require(key.size() == 32, "Actual Invitation sharing device cache key missing");
    auto plaintext = open_local_cache(bytes, key);
    clear_local_passcode_key(key);
    require(plaintext.has_value() && !bytes.contains("telegram-like://join/"),
        "Invitation cache did not use the existing protected snapshot path");
    chat::ChatStore snapshot;
    snapshot.set_account_scope(scope);
    snapshot.set_current_user(actor);
    std::istringstream stream(plaintext->toStdString());
    clear_local_passcode_key(*plaintext);
    require(snapshot.load_from_stream(stream), "Actual Invitation sharing protected cache could not be decoded");
    QFile evidence(folder.filePath("sharing-cache-" + phase + ".protected"));
    require(evidence.open(QIODevice::WriteOnly) && evidence.write(bytes) == bytes.size(),
        "Sharing protected snapshot evidence could not be retained");
    return snapshot;
}

void verify_recovery(const ProfileStoriesSmokeActions& actions, const QDir& folder, const QString& cache_path) {
    QFile first(folder.filePath("invitation-recovery-first.json"));
    require(first.open(QIODevice::ReadOnly), "Original uncertain sharing observation missing");
    const auto original = QJsonDocument::fromJson(first.readAll()).object();
    require(original.value("client_pid").toDouble() != static_cast<double>(QCoreApplication::applicationPid()),
        "Sharing recovery did not restart the native process");
    require(wait([&] { return invitation_intents(actions.store()).size() == 1; }),
        "Native restart lost the original sharing intent");
    const auto intent = invitation_intents(actions.store()).front();
    require(QString::fromStdString(intent.request_id) == original.value("request_id").toString()
        && QString::fromStdString(intent.local_message_id) == original.value("local_message_id").toString()
        && QString::fromStdString(intent.conversation_id) == original.value("conversation_id").toString()
        && !intent.options.clear_draft, "Native restart changed original sharing operation or draft policy");
    require(actions.open_message_menu != nullptr, "Actual Invitation sharing Retry menu callback missing");
    QPointer<QMenu> menu(actions.open_message_menu(intent.conversation_id, intent.local_message_id));
    auto* retry = menu ? menu->findChild<QAction*>("retryTextSendAction") : nullptr;
    require(retry && retry->isEnabled() && retry->text() == "Retry", "Actual Invitation sharing Retry action missing");
    require(menu->grab().save(folder.filePath("sharing-recovery-retry.png")), "Actual Invitation sharing Retry frame missing");
    retry->trigger();
    retry->trigger();
    menu->close();
    require(wait([&] { return invitation_intents(actions.store()).empty(); }), "Invitation Retry did not settle original intent");
    int count = 0;
    QString message_id;
    for (const auto& peer : actions.store().conversations()) {
        if (peer.conversation_id != intent.conversation_id) {
            continue;
        }
        for (const auto& message : peer.messages) {
            if (!message.deleted && message.text == intent.text) {
                ++count;
                message_id = QString::fromStdString(message.message_id);
            }
        }
    }
    require(count == 1 && !message_id.startsWith("local_"), "Invitation Retry left duplicate or local-only messages");
    const auto disk = protected_snapshot(folder, "after-recovery", actions.store().current_user_id(),
        actions.store().account_scope(), cache_path);
    require(invitation_intents(disk).empty(), "Invitation Retry settlement did not reach protected cache");
    QFile evidence(folder.filePath("invitation-recovery-restore.json"));
    require(evidence.open(QIODevice::WriteOnly), "Native sharing recovery witness missing");
    evidence.write(QJsonDocument(QJsonObject{{"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
        {"request_id", QString::fromStdString(intent.request_id)}, {"message_id", message_id},
        {"actual_retry", true}, {"double_retry_clicked", true}, {"one_local_message", true}}).toJson());
    menu->deleteLater();
}

} // namespace

void verify_invitation_link_sharing(const ProfileStoriesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("invitation-sharing-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned Invitation input missing");
    const auto settings = QJsonDocument::fromJson(input.readAll()).object();
    const auto mode = settings.value("case").toString().mid(6);
    auto url = settings.value("url").toString();
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Invitation signal failed");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    const auto capture = [&](QWidget* widget, const QString& name) {
        settle(180);
        require(widget && widget->isVisible() && widget->grab().save(folder.filePath("invitation-" + name + ".png")),
            "Actual Invitation page capture missing");
    };
    require(actions.open_profile && actions.store && actions.open_source_chat && actions.composer_text,
        "Invitation actual account/view callbacks missing");
    if (mode == "receiver") {
        require(actions.store().current_user_id() == "u_bob", "Actual invitation receiver actor differs");
        actions.open_source_chat();
        const auto message = settings.value("message_id").toString();
        QPointer<QMenu> menu(actions.open_message_menu("conv_alice_bob", message.toStdString()));
        capture(menu, "receiver-menu");
        choose(menu, "Open Invite Link");
        QPointer<QDialog> join;
        require(wait([&] {
            join = actions.active();
            return join && join->objectName() == "projectInviteRedeemModal";
        }), "Actual invitation receiver confirmation missing");
        auto* code = join->findChild<QLineEdit*>("projectInviteCodeInput");
        require(code && code->text() == url, "Received invitation identity changed");
        capture(join, "receiver-confirm");
        tap(join->findChild<QPushButton*>("projectInviteJoin"));
        if (settings.value("approval").toBool()) {
            auto* status = join->findChild<QLabel*>("projectInviteRedeemStatus");
            require(status && wait([&] { return status->text() == "Join request sent. Access opens after approval."; }),
                "Actual invitation receiver approval request failed");
            capture(join, "receiver-pending");
        } else {
            require(wait([&] { return !join || !join->isVisible(); }), "Actual invitation receiver join failed");
            capture(actions.host, "receiver-joined");
        }
        std::cout << "[ok] actual native Invitation sharing receiver\n";
        return;
    }
    if (mode == "approve") {
        QPointer<QDialog> manager(actions.open_profile());
        auto* requests = manager ? manager->findChild<QListWidget*>("projectInviteRequests") : nullptr;
        auto* approve = manager ? manager->findChild<QPushButton*>("projectInviteApprove") : nullptr;
        require(requests && approve && wait([&] { return requests->count() == 1 && approve->isEnabled(); }),
            "Actual pending invitation request missing");
        requests->setCurrentRow(0);
        capture(manager, "owner-pending");
        tap(approve);
        require(wait([&] { return requests->count() == 0 && approve->isEnabled(); }),
            "Actual owner invitation approval did not settle");
        capture(manager, "owner-approved");
        std::cout << "[ok] actual native Invitation sharing approve\n";
        return;
    }
    require(wait([&] { return actions.store().current_user_id() == "u_alice"; }), "Actual Invitation actor missing");
    actions.open_source_chat();
    require(wait([&] { return actions.composer_text() == settings.value("active_draft").toString(); }),
        "Invitation original independent composer did not load");
    QFile state(folder.filePath("sharing-client-state.json"));
    require(state.open(QIODevice::WriteOnly), "Invitation cache witness unavailable");
    state.write(QJsonDocument(QJsonObject{{"cache_path", actions.cache_path()},
        {"actor", QString::fromStdString(actions.store().current_user_id())},
        {"scope", QString::fromStdString(actions.store().account_scope())}}).toJson());
    state.close();
    if (mode == "recovery" && settings.value("phase").toString() == "restore") {
        verify_recovery(actions, folder, actions.cache_path());
        std::cout << "[ok] actual native Invitation sharing recovery\n";
        return;
    }
    QPointer<QDialog> page(actions.open_profile());
    require(page, "Actual invitation source manager missing");
    QPushButton* share_link = nullptr;
    if (settings.value("primary").toBool()) {
        auto* private_type = page->findChild<QAbstractButton*>("channelPrivateType");
        require(private_type, "Actual primary privacy option missing");
        tap(private_type, QPoint(8, private_type->height() / 2));
        require(private_type->isChecked(), "Actual private-channel option was not selected");
        share_link = page->findChild<QPushButton*>("projectPrimaryInviteShare");
        auto* invite = page->findChild<QPushButton*>("channelInviteLink");
        require(invite && share_link && wait([&] { return share_link->isVisible() && share_link->isEnabled(); }),
            "Actual issued primary invitation unavailable");
        url = invite->property("projectInviteUrl").toString();
    } else {
        auto* create = page->findChild<QPushButton*>("projectInviteCreate");
        require(create && wait([&] { return create->isEnabled(); }), "Actual invitation manager did not load");
        auto* approval = page->findChild<QAbstractButton*>("projectInviteRequireApproval");
        require(approval, "Actual invitation approval option missing");
        if (settings.value("approval").toBool()) {
            tap(approval, QPoint(8, approval->height() / 2));
            require(approval->isChecked(), "Actual invitation approval option was not selected");
        }
        tap(create);
        share_link = page->findChild<QPushButton*>("projectInviteShare");
        auto* issued = page->findChild<QLineEdit*>("projectInviteCreatedToken");
        require(issued && share_link && wait([&] { return share_link->isVisible() && share_link->isEnabled(); }),
            "Actual invitation creation did not expose Share");
        url = "telegram-like://join/" + issued->text();
    }
    require(url.startsWith("telegram-like://join/iv1_") && url.size() == 57,
        "Actual issued invitation URL differs");
    capture(page, "source");
    signal("sharing-opening");
    tap(share_link);
    QPointer<QDialog> share;
    require(wait([&] {
        share = actions.active();
        return share && share->objectName() == "invitationLinkShareModal";
    }), "Actual Invitation Share did not open");
    auto* controller = dynamic_cast<LinkSharingController*>(share->findChild<QObject*>("projectInvitationLinkSharingController"));
    auto* selected = share->findChild<QListWidget*>("invitationLinkShareSelection");
    auto* search = share->findChild<QLineEdit*>("invitationLinkShareSearch");
    auto* comment = share->findChild<NativeTaggedTextEdit*>("invitationLinkShareComment");
    auto* send = share->findChild<QPushButton*>("invitationLinkShareSend");
    auto* cancel = share->findChild<QPushButton*>("invitationLinkShareCancel");
    auto* error = share->findChild<QLabel*>("invitationLinkShareError");
    require(controller && selected && search && comment && send && cancel && error,
        "Actual Invitation sharing controls missing");
    if (mode == "load-failure") {
        require(wait([&] { return !controller->busy() && send->text() == "Retry" && !error->text().isEmpty(); }),
            "Invitation initial source failure lost Retry");
        capture(share, "load-error");
        tap(send);
    }
    require(wait([&] { return !controller->busy() && controller->url() == url.toStdString() && send->isEnabled(); }),
        "Actual Invitation source/recipients did not load");
    require(share->width() == 364 && comment->toPlainText().isEmpty(), "Invitation source geometry or preset isolation changed");
    capture(share, "initial");
    if (mode == "copy") {
        QApplication::clipboard()->setText("Owned previous clipboard");
        tap(send);
        require(wait([&] { return QApplication::clipboard()->text() == url && !controller->busy(); }),
            "Actual Invitation Copy failed");
        require(share && share->isVisible() && selected->selectedItems().empty(), "Invitation Copy closed or selected recipients");
        capture(share, "copied");
        require(wait([&] {
            for (auto* toast : actions.host->findChildren<QLabel*>("nativeToast")) {
                if (toast->isVisible() && toast->text() == "Link copied") {
                    return true;
                }
            }
            return false;
        }), "Actual Invitation source Copy toast missing");
        capture(actions.host, "copy-toast");
        tap(cancel);
    } else {
        require(wait([&] { return selected->count() > 1; }), "Invitation real recipient rows missing");
        search->setText("Bob");
        require(wait([&] {
            for (auto* button : share->findChildren<QAbstractButton*>()) {
                if (button->objectName().startsWith("invitationLinkShareRecipient_") && button->isVisible()
                    && button->objectName().contains("conv_alice_bob")) {
                    return true;
                }
            }
            return false;
        }), "Actual Invitation recipient search did not settle");
        QAbstractButton* bob = nullptr;
        for (auto* button : share->findChildren<QAbstractButton*>()) {
            if (button->objectName() == "invitationLinkShareRecipient_c:conv_alice_bob" && button->isVisible()) {
                bob = button;
            }
        }
        require(bob, "Actual Invitation Bob recipient missing");
        capture(share, "search");
        tap(bob);
        require(selected->selectedItems().size() == 1, "Invitation recipient selection failed");
        const auto contact = settings.value("contact_user_id").toString();
        const auto select = [&](const QString& key) {
            auto* button = share->findChild<QAbstractButton*>("invitationLinkShareRecipient_" + key);
            require(button && button->isVisible(), "Invitation additional recipient missing");
            tap(button);
        };
        search->setText("invitationsharetarget");
        require(wait([&] {
            auto* button = share->findChild<QAbstractButton*>("invitationLinkShareRecipient_u:" + contact);
            return button && button->isVisible() && !bob->isVisible();
        }), "Invitation contact-only search did not settle");
        capture(share, "contact-search");
        select("u:" + contact);
        require(selected->selectedItems().size() == 2, "Invitation search lost previous selection");
        search->clear();
        require(wait([&] {
            auto* button = share->findChild<QAbstractButton*>("invitationLinkShareRecipient_u:u_alice");
            return button && button->isVisible();
        }), "Invitation Saved Messages recipient missing");
        select("u:u_alice");
        if (mode == "reminder") {
            select("c:conv_alice_bob");
            select("u:" + contact);
        } else if (mode == "recovery") {
            select("u:u_alice");
            select("u:" + contact);
        }
        require(selected->selectedItems().size() == (mode == "reminder" || mode == "recovery" ? 1 : 3),
            "Invitation original target selection changed");
        comment->setPlainText(QString::fromUtf8("\xf0\x9f\x9a\x80") + "Hello");
        if (mode == "rich") {
            auto cursor = comment->document()->find("Hello");
            require(!cursor.isNull() && cursor.selectedText() == "Hello", "Invitation rich word selection missing");
            comment->setTextCursor(cursor);
            comment->applyFormatting(NativeFormattingAction::Bold);
        }
        const auto submitted_comment = comment->appliedRichState();
        capture(share, "selected");
        signal("sharing-ready");
        if (mode == "cancel" || mode == "parent-close") {
            if (mode == "parent-close") {
                page->reject();
                require(wait([&] { return !share || !share->isVisible(); }), "Closed Invitation source retained Share");
            } else {
                tap(cancel);
            }
            require(actions.composer_text() == settings.value("active_draft").toString(),
                "Cancelled Invitation Share changed independent composer");
            std::cout << "[ok] actual native Invitation sharing " << mode.toStdString() << '\n';
            return;
        }
        if (mode == "sender-block" || mode == "link-deleted" || mode == "cache-failure") {
            require(wait([&] { return exists(mode == "cache-failure" ? "sharing-cache-blocked" : "sharing-policy-changed"); }),
                "Owned Invitation mutation fixture missing");
        }
        if (mode == "schedule" || mode == "reminder") {
            QMetaObject::invokeMethod(send, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, QPoint(4, 4)));
            require(wait([&] { return popup("invitationLinkShareMenu"); }), "Invitation schedule options missing");
            capture(popup("invitationLinkShareMenu"), "schedule-options");
            choose(popup("invitationLinkShareMenu"), mode == "reminder" ? "Set a reminder" : "Schedule message");
            QPointer<QDialog> picker;
            require(wait([&] {
                picker = actions.active();
                return picker && picker->objectName() == "invitationLinkShareScheduleModal";
            }), "Invitation schedule child did not open");
            capture(picker, "schedule");
            QAbstractButton* commit = nullptr;
            for (auto* button : picker->findChildren<QAbstractButton*>()) {
                if (button->text() == (mode == "reminder" ? "Remind" : "Schedule")) {
                    commit = button;
                    break;
                }
            }
            tap(commit);
        } else if (mode == "silent") {
            QMetaObject::invokeMethod(send, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, QPoint(4, 4)));
            require(wait([&] { return popup("invitationLinkShareMenu"); }), "Invitation send options missing");
            capture(popup("invitationLinkShareMenu"), "send-options");
            choose(popup("invitationLinkShareMenu"), "Send Silently");
        } else {
            tap(send);
        }
        if (mode.startsWith("prepare-")) {
            require(wait([&] { return exists("sharing-preflight-held"); }), "Actual Invitation preflight was not held");
            QPointer<QDialog> cover;
            if (mode == "prepare-close") {
                share->reject();
            } else if (mode == "prepare-covered") {
                cover = actions.cover();
            } else if (mode == "prepare-switch") {
                actions.switch_account();
            } else {
                throw std::runtime_error("Unsupported Invitation preparation scenario");
            }
            signal("sharing-preflight-release");
            require(wait([&] { return exists("sharing-preflight-released"); }), "Invitation held preflight did not release");
            settle(300);
            if (cover) {
                require(actions.active() == cover, "Late Invitation preflight replaced unrelated cover");
                cover->reject();
            }
        } else if (mode == "sender-block" || mode == "link-deleted" || mode == "cache-failure") {
            require(wait([&] { return share && !controller->busy() && !error->text().isEmpty(); }),
                "Invitation denied send lost comment/error");
            require(!comment->toPlainText().isEmpty(), "Invitation rejected send lost comment");
            capture(share, "send-error");
            if (mode == "cache-failure") {
                signal("sharing-cache-fault-observed");
                require(wait([&] { return exists("sharing-cache-released"); }), "Invitation cache fault did not release");
            }
            tap(cancel);
        } else {
            require(wait([&] { return !share || !share->isVisible(); }), "Actual Invitation send did not close Share");
            if (mode == "admission" || mode == "send-switch" || mode == "send-close") {
                require(wait([&] { return exists("sharing-send-held"); }), "Actual Invitation first send was not held");
                const auto disk = protected_snapshot(folder, "before-first-ack", actions.store().current_user_id(),
                    actions.store().account_scope(), actions.cache_path());
                const auto originals = invitation_intents(disk);
                require(originals.size() == 3, "Invitation cache did not save all original intents before network");
                std::set<std::string> ids;
                QJsonArray rows;
                for (const auto& intent : originals) {
                    require(!intent.options.clear_draft && ids.insert(intent.request_id).second
                        && intent.text == url.toStdString() + "\n" + submitted_comment.text.toStdString(),
                        "Invitation original persisted identity or payload changed");
                    rows.push_back(QJsonObject{{"request_id", QString::fromStdString(intent.request_id)},
                        {"conversation_id", QString::fromStdString(intent.conversation_id)}});
                }
                QFile file(folder.filePath("sharing-original-operations.json"));
                require(file.open(QIODevice::WriteOnly), "Invitation original operations witness missing");
                file.write(QJsonDocument(rows).toJson());
                file.close();
                if (mode == "send-switch") {
                    actions.switch_account();
                } else if (mode == "send-close") {
                    page->reject();
                }
                signal("sharing-send-release");
            }
            if (mode == "recovery") {
                require(wait([&] {
                    const auto intents = invitation_intents(actions.store());
                    if (intents.size() != 1) {
                        return false;
                    }
                    const auto* peer = actions.store().selected_conversation();
                    return peer && std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                        return message.send_request_id == intents.front().request_id && message.delivery_state == "failed";
                    });
                }), "Uncertain Invitation send did not keep a failed original intent");
                const auto intent = invitation_intents(actions.store()).front();
                const auto disk = protected_snapshot(folder, "uncertain", actions.store().current_user_id(),
                    actions.store().account_scope(), actions.cache_path());
                const auto saved = disk.pending_text_send(intent.conversation_id, intent.local_message_id);
                require(saved && saved->request_id == intent.request_id && saved->text == intent.text
                    && saved->options == intent.options, "Invitation uncertain operation changed on disk");
                QFile file(folder.filePath("invitation-recovery-first.json"));
                require(file.open(QIODevice::WriteOnly), "Invitation uncertain original witness missing");
                file.write(QJsonDocument(QJsonObject{{"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
                    {"request_id", QString::fromStdString(intent.request_id)},
                    {"local_message_id", QString::fromStdString(intent.local_message_id)},
                    {"conversation_id", QString::fromStdString(intent.conversation_id)}}).toJson());
                std::cout << "[ok] actual native Invitation sharing recovery first\n";
                return;
            }
            require(wait([&] { return exists("sharing-delivered"); }), "Actual Invitation delivery receipt missing");
            if (page && page->isVisible()) {
                page->reject();
            }
            const auto frame = mode == "send-switch" ? QString("switched-account-settled")
                : mode == "schedule" || mode == "reminder" ? QString("scheduled-accepted") : QString("sent-message");
            capture(actions.host, frame);
        }
    }
    require(actions.store().current_user_id() == (mode == "prepare-switch" || mode == "send-switch" ? "u_bob" : "u_alice"),
        "Invitation workflow changed account unexpectedly");
    if (mode != "prepare-switch" && mode != "send-switch") {
        require(actions.composer_text() == settings.value("active_draft").toString(),
            "Invitation Share changed independent composer draft");
    }
    std::cout << "[ok] actual native Invitation sharing " << mode.toStdString() << '\n';
}
} // namespace telegram_like::client::app_desktop
