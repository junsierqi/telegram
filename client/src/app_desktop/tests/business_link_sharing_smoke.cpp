#include "app_desktop/tests/business_link_sharing_smoke.h"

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
    require(widget && widget->isVisible() && widget->isEnabled(), "Actual Business click target unavailable");
    const auto point = QPointF(position.value_or(widget->rect().center()));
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
    require(menu, "Actual Business popup unavailable");
    for (auto* action : menu->actions()) {
        if (action->text() == text && action->isEnabled()) {
            menu->close();
            action->trigger();
            settle();
            return;
        }
    }
    throw std::runtime_error("Actual Business menu action missing: " + text.toStdString());
}

std::vector<chat::PendingTextSend> business_intents(const chat::ChatStore& store) {
    std::vector<chat::PendingTextSend> result;
    for (const auto& peer : store.conversations()) {
        for (const auto& message : peer.messages) {
            const auto intent = store.pending_text_send(peer.conversation_id, message.message_id);
            if (intent && intent->text.starts_with("telegram-like://business/")) {
                result.push_back(*intent);
            }
        }
    }
    return result;
}

chat::ChatStore protected_snapshot(const QDir& folder,
    const QString& phase, const std::string& actor, const std::string& scope, const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Actual Business sharing protected cache missing");
    const auto bytes = file.readAll();
    file.close();
    auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
    require(key.size() == 32, "Actual Business sharing device cache key missing");
    auto plaintext = open_local_cache(bytes, key);
    clear_local_passcode_key(key);
    require(plaintext.has_value() && !bytes.contains("telegram-like://business/"),
        "Business cache did not use the existing protected snapshot path");
    chat::ChatStore snapshot;
    snapshot.set_account_scope(scope);
    snapshot.set_current_user(actor);
    std::istringstream stream(plaintext->toStdString());
    clear_local_passcode_key(*plaintext);
    require(snapshot.load_from_stream(stream), "Actual Business sharing protected cache could not be decoded");
    QFile evidence(folder.filePath("sharing-cache-" + phase + ".protected"));
    require(evidence.open(QIODevice::WriteOnly) && evidence.write(bytes) == bytes.size(),
        "Sharing protected snapshot evidence could not be retained");
    return snapshot;
}

void verify_recovery(const ProfileStoriesSmokeActions& actions, const QDir& folder, const QString& cache_path) {
    QFile first(folder.filePath("business-recovery-first.json"));
    require(first.open(QIODevice::ReadOnly), "Original uncertain sharing observation missing");
    const auto original = QJsonDocument::fromJson(first.readAll()).object();
    require(original.value("client_pid").toDouble() != static_cast<double>(QCoreApplication::applicationPid()),
        "Sharing recovery did not restart the native process");
    require(wait([&] { return business_intents(actions.store()).size() == 1; }),
        "Native restart lost the original sharing intent");
    const auto intent = business_intents(actions.store()).front();
    require(QString::fromStdString(intent.request_id) == original.value("request_id").toString()
        && QString::fromStdString(intent.local_message_id) == original.value("local_message_id").toString()
        && QString::fromStdString(intent.conversation_id) == original.value("conversation_id").toString()
        && !intent.options.clear_draft, "Native restart changed original sharing operation or draft policy");
    require(actions.open_message_menu != nullptr, "Actual Business sharing Retry menu callback missing");
    QPointer<QMenu> menu(actions.open_message_menu(intent.conversation_id, intent.local_message_id));
    auto* retry = menu ? menu->findChild<QAction*>("retryTextSendAction") : nullptr;
    require(retry && retry->isEnabled() && retry->text() == "Retry", "Actual Business sharing Retry action missing");
    require(menu->grab().save(folder.filePath("sharing-recovery-retry.png")), "Actual Business sharing Retry frame missing");
    retry->trigger();
    retry->trigger();
    menu->close();
    require(wait([&] { return business_intents(actions.store()).empty(); }), "Business Retry did not settle original intent");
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
    require(count == 1 && !message_id.startsWith("local_"), "Business Retry left duplicate or local-only messages");
    const auto disk = protected_snapshot(folder, "after-recovery", actions.store().current_user_id(),
        actions.store().account_scope(), cache_path);
    require(business_intents(disk).empty(), "Business Retry settlement did not reach protected cache");
    QFile evidence(folder.filePath("business-recovery-restore.json"));
    require(evidence.open(QIODevice::WriteOnly), "Native sharing recovery witness missing");
    evidence.write(QJsonDocument(QJsonObject{{"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
        {"request_id", QString::fromStdString(intent.request_id)}, {"message_id", message_id},
        {"actual_retry", true}, {"double_retry_clicked", true}, {"one_local_message", true}}).toJson());
    menu->deleteLater();
}

void verify_business_receiver(const ProfileStoriesSmokeActions& actions, const QJsonObject& settings,
                              const QString& mode) {
    const QDir folder(actions.evidence);
    const auto quit_on_last_window = QApplication::quitOnLastWindowClosed();
    const auto restore_quit_policy = qScopeGuard([quit_on_last_window] {
        QApplication::setQuitOnLastWindowClosed(quit_on_last_window);
    });
    const bool wrapped = mode == "receiver-wrapped";
    actions.host->resize(wrapped ? 680 : 800, 720);
    actions.open_source_chat();
    const auto source = actions.store().selected_conversation_id();
    require(wait([&] { return actions.composer_text() == settings.value("active_draft").toString(); }),
        "Business source independent draft did not load");
    const auto draft = actions.composer_text();
    const auto url = settings.value("url").toString();
    auto* messages = dynamic_cast<BubbleListView*>(actions.messages);
    require(messages, "Actual Business timeline missing");
    QModelIndex row;
    require(wait([&] {
        for (int index = 0; index < messages->model()->rowCount(); ++index) {
            const auto candidate = messages->model()->index(index, 0);
            if (candidate.data(BubbleMessageModel::MessageIdRole).toString() == settings.value("message_id").toString()) {
                row = candidate;
                return true;
            }
        }
        return false;
    }), "Actual received Business message missing");
    messages->scrollTo(row, QAbstractItemView::PositionAtCenter);
    settle(100);
    auto* delegate = dynamic_cast<BubbleDelegate*>(messages->itemDelegate());
    require(delegate, "Actual Business delegate missing");
    QStyleOptionViewItem option;
    option.initFrom(messages);
    option.rect = messages->visualRect(row);
    const auto body = delegate->text_body_rect(option, row);
    require(!body.isEmpty() && messages->viewport()->rect().intersects(body), "Business body outside viewport");
    if (wrapped) {
        require(body.height() >= 3 * QFontMetrics(messages->font()).lineSpacing(),
            "Actual Business URLs did not wrap to multiple rendered lines");
    }
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Business receiver signal failed");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    const auto capture = [&](QWidget* widget, const QString& name) {
        settle(100);
        require(widget && widget->isVisible() && widget->grab().save(folder.filePath("business-receiver-" + name + ".png")),
            "Actual Business receiver capture missing");
    };
    const auto mouse = [&](QEvent::Type type, QPoint point, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(point), QPointF(messages->viewport()->mapToGlobal(point)),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(messages->viewport(), &event);
    };
    const auto click = [&](QPoint point) {
        mouse(QEvent::MouseButtonPress, point, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, point, Qt::NoButton);
    };
    capture(actions.host, "message");
    if (mode == "receiver-spoiler") {
        require(messages->project_link_at(body.topLeft() + QPoint(4, 8)).isEmpty(),
            "Hidden Business spoiler exposed activation");
        click(body.topLeft() + QPoint(4, 8));
        settle(50);
        require(actions.store().selected_conversation_id() == source, "Spoiler reveal navigated to Business chat");
    }
    QPoint target(-1, -1);
    for (int y = body.top(); y < body.bottom() && (target.x() < 0 || wrapped); y += 3) {
        for (int x = body.left(); x < body.right(); x += 4) {
            if (messages->business_chat_link_at(QPoint(x, y)) == url) {
                target = QPoint(x, y);
                if (!wrapped) {
                    break;
                }
            }
        }
    }
    if (mode == "receiver-invalid") {
        require(target.x() < 0, "Malformed Business suffix acquired canonical hit target");
        const auto invalid = body.bottomLeft() + QPoint(4, -8);
        require(body.contains(invalid) && messages->project_link_at(invalid).isEmpty(),
            "Malformed Business text area exposed activation");
        click(invalid);
        settle(100);
        require(actions.store().selected_conversation_id() == source && actions.composer_text() == draft,
            "Malformed Business text click navigated or changed draft");
        signal("business-receiver-negative");
        std::cout << "[ok] actual native Business receiver " << mode.toStdString() << '\n';
        return;
    }
    require(target.x() >= 0, "Actual second/wrapped/rich Business destination has no exact target");
    require(messages->story_album_link_at(target).isEmpty(), "Business target leaked through public Story query");
    const auto outside = QPoint(body.right() - 2, body.bottom() + 5);
    require(messages->project_link_at(outside).isEmpty(), "Unrelated area acquired Business hit");
    click(outside);
    settle(50);
    require(actions.store().selected_conversation_id() == source, "Unrelated area navigated Business link");
    if (mode == "receiver-selection" || mode == "receiver-scheduled") {
        if (mode == "receiver-selection") {
            messages->selectMessage(row.data(BubbleMessageModel::MessageIdRole).toString());
        } else {
            messages->setScheduledMode(true);
        }
        require(messages->project_link_at(target).isEmpty(), "Selection/scheduled history exposed Business link");
        click(target);
        settle(150);
        require(actions.store().selected_conversation_id() == source, "Selection/scheduled click navigated Business link");
        signal("business-receiver-negative");
        std::cout << "[ok] actual native Business receiver " << mode.toStdString() << '\n';
        return;
    }
    if (mode == "receiver-drag") {
        mouse(QEvent::MouseButtonPress, target, Qt::LeftButton);
        mouse(QEvent::MouseMove, target + QPoint(30, 0), Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, target + QPoint(30, 0), Qt::NoButton);
        settle(80);
        require(actions.store().selected_conversation_id() == source, "Dragging Business URL navigated");
    }
    if (mode == "receiver-context") {
        bool chosen = false;
        QTimer inspect;
        inspect.setInterval(5);
        QObject::connect(&inspect, &QTimer::timeout, &inspect, [&] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                auto* menu = dynamic_cast<QMenu*>(widget);
                if (!menu || !menu->isVisible()) {
                    continue;
                }
                for (auto* action : menu->actions()) {
                    if (action->text() == "Open Chat Link" && action->isEnabled()) {
                        require(menu->grab().save(folder.filePath("business-receiver-context.png")), "Business context capture failed");
                        chosen = true;
                        inspect.stop();
                        menu->close();
                        action->trigger();
                        return;
                    }
                }
            }
        });
        QTimer::singleShot(1500, &inspect, [] {
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (auto* menu = dynamic_cast<QMenu*>(widget); menu && menu->isVisible()) {
                    menu->close();
                }
            }
        });
        inspect.start();
        QContextMenuEvent context(QContextMenuEvent::Mouse, target, messages->viewport()->mapToGlobal(target));
        QApplication::sendEvent(messages->viewport(), &context);
        inspect.stop();
        require(chosen, "Actual second Business context action missing");
    } else {
        click(target);
    }
    const bool message_retired = mode == "receiver-message-deleted" || mode == "receiver-message-edited";
    const bool retired = mode == "receiver-covered" || mode == "receiver-open-covered"
        || mode == "receiver-close" || mode == "receiver-switch" || message_retired;
    if (retired || mode == "receiver-coalesced") {
        require(wait([&] { return exists("business-receiver-held"); }), "Real Business callback was not held");
        QPointer<QDialog> cover;
        if (mode == "receiver-coalesced") {
            click(target);
            click(target);
            mouse(QEvent::MouseButtonDblClick, target, Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, target, Qt::NoButton);
        } else if (message_retired) {
            signal("business-receiver-retire-source");
            require(wait([&] {
                const auto* peer = actions.store().selected_conversation();
                return peer && std::none_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                    return QString::fromStdString(message.message_id) == settings.value("message_id").toString()
                        && !message.deleted && message.text != "Retired Business source";
                });
            }), "Actual source message did not retire through service update");
        } else if (mode == "receiver-switch") {
            actions.switch_account();
            require(actions.store().current_user_id() != "u_alice", "Real Business account did not switch");
        } else if (mode == "receiver-close") {
            // Keep the test event loop alive while observing a real presentation close.
            QApplication::setQuitOnLastWindowClosed(false);
            actions.host->close();
            require(wait([&] { return !actions.host->isVisible(); }),
                "Business presentation did not actually close before callback release");
        } else {
            cover = actions.cover();
            require(cover && actions.active() == cover, "Real Business cover missing");
        }
        signal("business-receiver-release");
        require(wait([&] { return exists("business-receiver-released"); }), "Business held response not released");
        if (retired) {
            settle(500);
            if (cover) {
                require(actions.active() == cover && actions.store().selected_conversation_id() == source
                    && actions.composer_text() == draft, "Retired Business callback changed covered page/draft");
                capture(cover, "retired");
            } else if (mode == "receiver-switch") {
                require(actions.store().current_user_id() != "u_alice", "Late Business callback changed current account");
                capture(actions.host, "switched");
            } else if (message_retired) {
                require(actions.store().selected_conversation_id() == source && actions.composer_text() == draft,
                    "Retired source message callback navigated or replaced draft");
                capture(actions.host, "retired-source");
            } else {
                require(!actions.host->isVisible(), "Late Business callback reopened closed presentation");
            }
            std::cout << "[ok] actual native Business receiver " << mode.toStdString() << '\n';
            return;
        }
    }
    if (mode == "receiver-deleted" || mode == "receiver-blocked" || mode == "receiver-blocking"
        || mode == "receiver-failure") {
        require(wait([&] {
            for (auto* label : actions.host->findChildren<QLabel*>()) {
                if (label->isVisible() && label->text().contains(settings.value("error_text").toString())) {
                    return true;
                }
            }
            return false;
        }), "Authoritative Business error was not presented");
        require(actions.store().selected_conversation_id() == source && actions.composer_text() == draft,
            "Failed Business resolution navigated or changed original draft");
        capture(actions.host, "error");
    } else {
        require(wait([&] { return actions.store().selected_conversation_id() == settings.value("target_conversation").toString().toStdString()
            && actions.composer_text() == settings.value("expected_draft").toString(); }),
            "Exact clicked Business destination/preset or independent draft was not opened");
        auto* composer = actions.host->findChild<ComposerField*>("composerInput");
        require(composer, "Real Business destination composer missing");
        if (mode != "receiver-draft") {
            const auto rich = composer->appliedRichState();
            require(rich.spans.size() == 1 && rich.spans.front().offset == 2
                && rich.spans.front().length == 5 && rich.spans.front().tags == "**",
                "Business preset lost original nonBMP rich offsets");
            require(wait([&] { return exists("business-receiver-preset-saved"); }),
                "Business preset did not reach authoritative durable draft storage");
        }
        capture(actions.host, "target");
    }
    QFile witness(folder.filePath("business-receiver-state.json"));
    require(witness.open(QIODevice::WriteOnly), "Business receiver witness missing");
    witness.write(QJsonDocument(QJsonObject{{"actor", QString::fromStdString(actions.store().current_user_id())},
        {"conversation", QString::fromStdString(actions.store().selected_conversation_id())},
        {"composer", actions.composer_text()}, {"url", url}}).toJson());
    std::cout << "[ok] actual native Business receiver " << mode.toStdString() << '\n';
}

} // namespace

void verify_business_link_sharing(const ProfileStoriesSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("business-sharing-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned Business input missing");
    const auto settings = QJsonDocument::fromJson(input.readAll()).object();
    const auto mode = settings.value("case").toString().mid(6);
    const auto url = settings.value("url").toString();
    const auto signal = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Business signal failed");
    };
    const auto exists = [&](const QString& name) { return QFile::exists(folder.filePath(name)); };
    const auto capture = [&](QWidget* widget, const QString& name) {
        settle(180);
        require(widget && widget->isVisible() && widget->grab().save(folder.filePath("business-" + name + ".png")),
            "Actual Business page capture missing");
    };
    require(actions.open_profile && actions.store && actions.open_source_chat && actions.composer_text,
        "Business actual account/view callbacks missing");
    require(wait([&] { return actions.store().current_user_id() == "u_alice"; }), "Actual Business actor missing");
    if (mode.startsWith("receiver")) {
        verify_business_receiver(actions, settings, mode);
        return;
    }
    actions.open_source_chat();
    require(wait([&] { return actions.composer_text() == settings.value("active_draft").toString(); }),
        "Business original independent composer did not load");
    QFile state(folder.filePath("sharing-client-state.json"));
    require(state.open(QIODevice::WriteOnly), "Business cache witness unavailable");
    state.write(QJsonDocument(QJsonObject{{"cache_path", actions.cache_path()},
        {"actor", QString::fromStdString(actions.store().current_user_id())},
        {"scope", QString::fromStdString(actions.store().account_scope())}}).toJson());
    state.close();
    if (mode == "recovery" && settings.value("phase").toString() == "restore") {
        verify_recovery(actions, folder, actions.cache_path());
        std::cout << "[ok] actual native Business sharing recovery\n";
        return;
    }
    QPointer<QDialog> page(actions.open_profile());
    auto* list = page ? page->findChild<QListWidget*>("businessChatLinksList") : nullptr;
    require(list && wait([&] { return list->count() == 1; }), "Actual Business source list did not load");
    capture(page, "source");
    tap(list->viewport(), list->visualItemRect(list->item(0)).center());
    require(wait([&] { return popup("businessChatLinkMenu"); }), "Actual Business source menu missing");
    capture(popup("businessChatLinkMenu"), "menu");
    signal("sharing-opening");
    choose(popup("businessChatLinkMenu"), "Share Link");
    QPointer<QDialog> share;
    require(wait([&] {
        share = actions.active();
        return share && share->objectName() == "businessLinkShareModal";
    }), "Actual Business Share did not open");
    auto* controller = dynamic_cast<LinkSharingController*>(share->findChild<QObject*>("projectBusinessLinkSharingController"));
    auto* selected = share->findChild<QListWidget*>("businessLinkShareSelection");
    auto* search = share->findChild<QLineEdit*>("businessLinkShareSearch");
    auto* comment = share->findChild<NativeTaggedTextEdit*>("businessLinkShareComment");
    auto* send = share->findChild<QPushButton*>("businessLinkShareSend");
    auto* cancel = share->findChild<QPushButton*>("businessLinkShareCancel");
    auto* error = share->findChild<QLabel*>("businessLinkShareError");
    require(controller && selected && search && comment && send && cancel && error,
        "Actual Business sharing controls missing");
    if (mode == "load-failure") {
        require(wait([&] { return !controller->busy() && send->text() == "Retry" && !error->text().isEmpty(); }),
            "Business initial source failure lost Retry");
        capture(share, "load-error");
        tap(send);
    }
    require(wait([&] { return !controller->busy() && controller->url() == url.toStdString() && send->isEnabled(); }),
        "Actual Business source/recipients did not load");
    require(share->width() == 364 && comment->toPlainText().isEmpty(), "Business source geometry or preset isolation changed");
    capture(share, "initial");
    if (mode == "copy") {
        QApplication::clipboard()->setText("Owned previous clipboard");
        tap(send);
        require(wait([&] { return QApplication::clipboard()->text() == url && !controller->busy(); }),
            "Actual Business Copy failed");
        require(share && share->isVisible() && selected->selectedItems().empty(), "Business Copy closed or selected recipients");
        capture(share, "copied");
        require(wait([&] {
            for (auto* toast : actions.host->findChildren<QLabel*>("nativeToast")) {
                if (toast->isVisible() && toast->text() == "Chat link copied to clipboard.") {
                    return true;
                }
            }
            return false;
        }), "Actual Business source Copy toast missing");
        capture(actions.host, "copy-toast");
        tap(cancel);
    } else {
        require(wait([&] { return selected->count() > 1; }), "Business real recipient rows missing");
        search->setText("Bob");
        require(wait([&] {
            for (auto* button : share->findChildren<QAbstractButton*>()) {
                if (button->objectName().startsWith("businessLinkShareRecipient_") && button->isVisible()
                    && button->objectName().contains("conv_alice_bob")) {
                    return true;
                }
            }
            return false;
        }), "Actual Business recipient search did not settle");
        QAbstractButton* bob = nullptr;
        for (auto* button : share->findChildren<QAbstractButton*>()) {
            if (button->objectName() == "businessLinkShareRecipient_c:conv_alice_bob" && button->isVisible()) {
                bob = button;
            }
        }
        require(bob, "Actual Business Bob recipient missing");
        capture(share, "search");
        tap(bob);
        require(selected->selectedItems().size() == 1, "Business recipient selection failed");
        const auto contact = settings.value("contact_user_id").toString();
        const auto select = [&](const QString& key) {
            auto* button = share->findChild<QAbstractButton*>("businessLinkShareRecipient_" + key);
            require(button && button->isVisible(), "Business additional recipient missing");
            tap(button);
        };
        search->setText("businesssharetarget");
        require(wait([&] {
            auto* button = share->findChild<QAbstractButton*>("businessLinkShareRecipient_u:" + contact);
            return button && button->isVisible() && !bob->isVisible();
        }), "Business contact-only search did not settle");
        capture(share, "contact-search");
        select("u:" + contact);
        require(selected->selectedItems().size() == 2, "Business search lost previous selection");
        search->clear();
        require(wait([&] {
            auto* button = share->findChild<QAbstractButton*>("businessLinkShareRecipient_u:u_alice");
            return button && button->isVisible();
        }), "Business Saved Messages recipient missing");
        select("u:u_alice");
        if (mode == "reminder") {
            select("c:conv_alice_bob");
            select("u:" + contact);
        } else if (mode == "recovery") {
            select("u:u_alice");
            select("u:" + contact);
        }
        require(selected->selectedItems().size() == (mode == "reminder" || mode == "recovery" ? 1 : 3),
            "Business original target selection changed");
        comment->setPlainText(QString::fromUtf8("\xf0\x9f\x9a\x80") + "Hello");
        if (mode == "rich") {
            auto cursor = comment->document()->find("Hello");
            require(!cursor.isNull() && cursor.selectedText() == "Hello", "Business rich word selection missing");
            comment->setTextCursor(cursor);
            comment->applyFormatting(NativeFormattingAction::Bold);
        }
        const auto submitted_comment = comment->appliedRichState();
        capture(share, "selected");
        signal("sharing-ready");
        if (mode == "cancel" || mode == "parent-close") {
            if (mode == "parent-close") {
                page->reject();
                require(wait([&] { return !share || !share->isVisible(); }), "Closed Business source retained Share");
            } else {
                tap(cancel);
            }
            require(actions.composer_text() == settings.value("active_draft").toString(),
                "Cancelled Business Share changed independent composer");
            std::cout << "[ok] actual native Business sharing " << mode.toStdString() << '\n';
            return;
        }
        if (mode == "sender-block" || mode == "link-deleted" || mode == "cache-failure") {
            require(wait([&] { return exists(mode == "cache-failure" ? "sharing-cache-blocked" : "sharing-policy-changed"); }),
                "Owned Business mutation fixture missing");
        }
        if (mode == "schedule" || mode == "reminder") {
            QMetaObject::invokeMethod(send, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, QPoint(4, 4)));
            require(wait([&] { return popup("businessLinkShareMenu"); }), "Business schedule options missing");
            capture(popup("businessLinkShareMenu"), "schedule-options");
            choose(popup("businessLinkShareMenu"), mode == "reminder" ? "Set a reminder" : "Schedule message");
            QPointer<QDialog> picker;
            require(wait([&] {
                picker = actions.active();
                return picker && picker->objectName() == "businessLinkShareScheduleModal";
            }), "Business schedule child did not open");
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
            require(wait([&] { return popup("businessLinkShareMenu"); }), "Business send options missing");
            capture(popup("businessLinkShareMenu"), "send-options");
            choose(popup("businessLinkShareMenu"), "Send Silently");
        } else {
            tap(send);
        }
        if (mode.startsWith("prepare-")) {
            require(wait([&] { return exists("sharing-preflight-held"); }), "Actual Business preflight was not held");
            QPointer<QDialog> cover;
            if (mode == "prepare-close") {
                share->reject();
            } else if (mode == "prepare-covered") {
                cover = actions.cover();
            } else if (mode == "prepare-switch") {
                actions.switch_account();
            } else {
                throw std::runtime_error("Unsupported Business preparation scenario");
            }
            signal("sharing-preflight-release");
            require(wait([&] { return exists("sharing-preflight-released"); }), "Business held preflight did not release");
            settle(300);
            if (cover) {
                require(actions.active() == cover, "Late Business preflight replaced unrelated cover");
                cover->reject();
            }
        } else if (mode == "sender-block" || mode == "link-deleted" || mode == "cache-failure") {
            require(wait([&] { return share && !controller->busy() && !error->text().isEmpty(); }),
                "Business denied send lost comment/error");
            require(!comment->toPlainText().isEmpty(), "Business rejected send lost comment");
            capture(share, "send-error");
            if (mode == "cache-failure") {
                signal("sharing-cache-fault-observed");
                require(wait([&] { return exists("sharing-cache-released"); }), "Business cache fault did not release");
            }
            tap(cancel);
        } else {
            require(wait([&] { return !share || !share->isVisible(); }), "Actual Business send did not close Share");
            if (mode == "admission" || mode == "send-switch" || mode == "send-close") {
                require(wait([&] { return exists("sharing-send-held"); }), "Actual Business first send was not held");
                const auto disk = protected_snapshot(folder, "before-first-ack", actions.store().current_user_id(),
                    actions.store().account_scope(), actions.cache_path());
                const auto originals = business_intents(disk);
                require(originals.size() == 3, "Business cache did not save all original intents before network");
                std::set<std::string> ids;
                QJsonArray rows;
                for (const auto& intent : originals) {
                    require(!intent.options.clear_draft && ids.insert(intent.request_id).second
                        && intent.text == url.toStdString() + "\n" + submitted_comment.text.toStdString(),
                        "Business original persisted identity or payload changed");
                    rows.push_back(QJsonObject{{"request_id", QString::fromStdString(intent.request_id)},
                        {"conversation_id", QString::fromStdString(intent.conversation_id)}});
                }
                QFile file(folder.filePath("sharing-original-operations.json"));
                require(file.open(QIODevice::WriteOnly), "Business original operations witness missing");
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
                    const auto intents = business_intents(actions.store());
                    if (intents.size() != 1) {
                        return false;
                    }
                    const auto* peer = actions.store().selected_conversation();
                    return peer && std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                        return message.send_request_id == intents.front().request_id && message.delivery_state == "failed";
                    });
                }), "Uncertain Business send did not keep a failed original intent");
                const auto intent = business_intents(actions.store()).front();
                const auto disk = protected_snapshot(folder, "uncertain", actions.store().current_user_id(),
                    actions.store().account_scope(), actions.cache_path());
                const auto saved = disk.pending_text_send(intent.conversation_id, intent.local_message_id);
                require(saved && saved->request_id == intent.request_id && saved->text == intent.text
                    && saved->options == intent.options, "Business uncertain operation changed on disk");
                QFile file(folder.filePath("business-recovery-first.json"));
                require(file.open(QIODevice::WriteOnly), "Business uncertain original witness missing");
                file.write(QJsonDocument(QJsonObject{{"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
                    {"request_id", QString::fromStdString(intent.request_id)},
                    {"local_message_id", QString::fromStdString(intent.local_message_id)},
                    {"conversation_id", QString::fromStdString(intent.conversation_id)}}).toJson());
                std::cout << "[ok] actual native Business sharing recovery first\n";
                return;
            }
            require(wait([&] { return exists("sharing-delivered"); }), "Actual Business delivery receipt missing");
            if (page && page->isVisible()) {
                page->reject();
            }
            const auto frame = mode == "send-switch" ? QString("switched-account-settled")
                : mode == "schedule" || mode == "reminder" ? QString("scheduled-accepted") : QString("sent-message");
            capture(actions.host, frame);
        }
    }
    require(actions.store().current_user_id() == (mode == "prepare-switch" || mode == "send-switch" ? "u_bob" : "u_alice"),
        "Business workflow changed account unexpectedly");
    if (mode != "prepare-switch" && mode != "send-switch") {
        require(actions.composer_text() == settings.value("active_draft").toString(),
            "Business Share changed independent composer draft");
    }
    std::cout << "[ok] actual native Business sharing " << mode.toStdString() << '\n';
}
} // namespace telegram_like::client::app_desktop
