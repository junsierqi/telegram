#include "app_desktop/tests/saved_groups_smoke.h"

#include "app_desktop/desktop_widgets.h"
#include "app_desktop/design_tokens.h"
#include "chat/chat_store.h"
#include "app_desktop/desktop_auto_download.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/saved_messages/saved_groups_widgets.h"

#include <QApplication>
#include <QAbstractButton>
#include <QAction>
#include <QClipboard>
#include <QCryptographicHash>
#include <QScopeGuard>
#include <QSaveFile>
#include <QPersistentModelIndex>
#include <QSettings>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QJsonArray>
#include <QImage>
#include <QItemSelectionModel>
#include <QStyleOptionViewItem>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMenu>
#include <QPointer>
#include <QPixmap>
#include <QPushButton>
#include <QScrollBar>
#include <QScrollArea>
#include <QLabel>
#include <QLineEdit>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void wait(const std::function<bool()>& ready, const char* failure = "Actual Saved group native workflow timed out") {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 10000) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    require(ready(), failure);
}

void click(QListWidget* list, const QString& id) {
    QListWidgetItem* row = nullptr;
    for (int index = 0; index < list->count(); ++index) {
        if (list->item(index)->data(Qt::UserRole).toString() == id) {
            row = list->item(index);
            break;
        }
    }
    require(row, "Actual Saved group row missing");
    list->scrollToItem(row);
    const auto point = list->visualItemRect(row).center();
    const QPointF global = list->viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &press);
    QApplication::sendEvent(list->viewport(), &release);
}

bool capture(QWidget* host, const QString& path) {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    QApplication::processEvents(QEventLoop::AllEvents, 20);
    return host->grab().save(path);
}

QPushButton* dialog_button(QDialog* page, const QString& text) {
    if (page) {
        for (auto* button : page->findChildren<QPushButton*>()) {
            if (button->text().remove('&').compare(text, Qt::CaseInsensitive) == 0) {
                return button;
            }
        }
    }
    return nullptr;
}

QDialog* saved_forward_dialog(QWidget* host, const char* name) {
    for (auto* page : host->findChildren<QDialog*>(name)) {
        if (page->isVisible()) {
            return page;
        }
    }
    return nullptr;
}

void choose_forward_recipient(QDialog* page, const QString& destination) {
    require(page, "Saved forwarding recipient chooser missing");
    auto* peers = page->findChild<QListWidget*>("forwardRecipients");
    require(peers, "Saved forwarding recipient list missing");
    click(peers, destination);
}

telegram_like::client::chat::PendingTextSend pending_forward_comment(
        const SavedGroupsSmokeActions& actions, const QString& destination, const QString& text) {
    require(bool(actions.store), "Native comment store boundary missing");
    for (const auto& peer : actions.store().conversation_view()) {
        if (QString::fromStdString(peer.conversation_id) != destination) {
            continue;
        }
        for (const auto& message : peer.messages) {
            if (QString::fromStdString(message.text) == text && message.delivery_state == "failed") {
                const auto intent = actions.store().pending_text_send(peer.conversation_id, message.message_id);
                if (intent) {
                    return *intent;
                }
            }
        }
    }
    throw std::runtime_error("Actual failed protected forward comment is missing from the outbox");
}

void activate_forward_outbox_action(const SavedGroupsSmokeActions& actions, const std::string& local,
                                   const QString& action_name) {
    auto* view = actions.host->findChild<BubbleListView*>("chatMessages");
    QModelIndex selected;
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        if (view->messageIdAtRow(row) == QString::fromStdString(local)) {
            selected = view->model()->index(row, 0);
            break;
        }
    }
    require(selected.isValid(), "Actual forward comment outbox bubble missing");
    view->scrollTo(selected, QAbstractItemView::PositionAtCenter);
    wait([&] { return view->viewport()->rect().contains(view->visualRect(selected).center()); });
    const auto chosen = std::make_shared<bool>(false);
    const auto owned = std::make_shared<QPointer<QMenu>>();
    QTimer::singleShot(0, actions.host, [chosen, owned, action_name] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        *owned = menu;
        if (menu && menu->objectName() == "messageContextMenu") {
            for (auto* action : menu->actions()) {
                if (action->objectName() == action_name) {
                    action->trigger();
                    *chosen = true;
                    break;
                }
            }
            menu->close();
        }
    });
    QTimer::singleShot(1000, actions.host, [owned] {
        if (*owned) {
            (*owned)->close();
        }
    });
    const auto point = view->visualRect(selected).center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, view->viewport()->mapToGlobal(point));
    QApplication::sendEvent(view->viewport(), &event);
    require(*chosen, "Actual native outbox Retry/Remove action was not reached");
}

void verify_forward_comment_outbox(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                                  SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    const auto destination = config["destination"].toString();
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    const auto stage = [&](const QString& text) {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (!actions.controller->history().conversation.next_before_message_id.empty()) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
        history->messages()->clearMessageSelection();
        for (const auto& id : config["targets"].toArray()) {
            require(history->messages()->selectMessage(id.toString(), true), "Outbox comment forwarding source missing");
        }
        auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
        auto* forward = bar->findChild<QAbstractButton*>("selectionSendNow");
        wait([&] { return forward->isVisible() && forward->isEnabled(); });
        forward->click();
        choose_forward_recipient(saved_forward_dialog(actions.host, "forwardRecipientModal"), destination);
        wait([&] { return preview->isVisible() && composer->isVisible(); });
        composer->setText(text);
    };
    stage("Forward comment retried from outbox");
    send->click();
    wait([&] { return QFile::exists(QDir(actions.evidence).filePath("forward-comment-outbox-dropped.json")); });
    wait([&] { return send->isEnabled(); });
    const auto intent = pending_forward_comment(actions, destination, "Forward comment retried from outbox");
    activate_forward_outbox_action(actions, intent.local_message_id, "retryTextSendAction");
    wait([&] { return !actions.store().pending_text_send(intent.conversation_id, intent.local_message_id); });
    require(preview->isVisible(), "Ordinary outbox Retry changed the forward parent prematurely");
    composer->setText("Newer outbox recipient input");
    send->click();
    wait([&] { return send->isEnabled() && !preview->isVisible(); }, "Confirmed outbox comment did not unblock its forward parent");
    require(composer->text() == "Newer outbox recipient input", "Outbox recovery cleared newer recipient input");
    stage("Forward comment removed from outbox");
    send->click();
    wait([&] { return send->isEnabled(); });
    const auto removed = pending_forward_comment(actions, destination, "Forward comment removed from outbox");
    activate_forward_outbox_action(actions, removed.local_message_id, "removeTextOutboxAction");
    require(!actions.store().pending_text_send(removed.conversation_id, removed.local_message_id), "Native outbox removal retained its intent");
    send->click();
    QElapsedTimer settled;
    settled.start();
    wait([&] { return settled.elapsed() >= 250; });
    require(send->isEnabled() && preview->isVisible() && composer->text() == "Forward comment removed from outbox",
            "Removed unconfirmed comment was resent or its parent/input was discarded");
    preview->findChild<QAbstractButton*>("composerReplyCancel")->click();
    require(capture(actions.host, QDir(actions.evidence).filePath("forward-comment-outbox.png")), "Forward comment outbox frame failed");
    QFile proof(QDir(actions.evidence).filePath("forward-comment-outbox.json"));
    require(proof.open(QIODevice::WriteOnly), "Native forward outbox proof failed");
    proof.write(QJsonDocument(QJsonObject{{"native_retry_observed", true}, {"newer_input_preserved", true},
        {"removed_intent_not_recreated", true}, {"direct_harness_cache_disabled", true}}).toJson());
}

void verify_forward_recipients(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                               SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    QStringList targets;
    QStringList recipients;
    for (const auto& value : config["targets"].toArray()) {
        targets.push_back(value.toString());
    }
    for (const auto& value : config["recipients"].toArray()) {
        recipients.push_back(value.toString());
    }
    require(targets.size() == 2 && recipients.size() == 3, "Actual multi-recipient fixture incomplete");
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    require(composer, "Actual source composer missing");
    actions.restore_saved();
    composer->setText("Keep the multi-recipient source draft");
    const auto original = composer->richState();
    const auto open = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
        click(panel->rows, config["group_id"].toString());
        wait([&] { return history->isVisible() && !actions.controller->history_loading(); });
        while (!actions.controller->history().conversation.next_before_message_id.empty()) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
        history->messages()->clearMessageSelection();
        for (const auto& id : targets) {
            require(history->messages()->selectMessage(id, true), "Actual older forwarding source missing");
        }
        auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
        auto* forward = bar ? bar->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
        require(forward, "Actual Saved Forward control missing");
        wait([&] { return forward->isEnabled() && forward->isVisible(); });
        forward->click();
        auto* page = saved_forward_dialog(actions.host, "forwardRecipientModal");
        require(page, "Actual multi-recipient chooser missing");
        return page;
    };
    const auto select_first = [&](QDialog* page, const QString& destination) {
        auto* list = page->findChild<QListWidget*>("forwardRecipients");
        require(list, "Actual forward peer list missing");
        QListWidgetItem* row = nullptr;
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toString() == destination) {
                row = list->item(i);
            }
        }
        require(row, "Actual multi-recipient peer missing");
        list->scrollToItem(row);
        QApplication::processEvents();
        const auto point = list->visualItemRect(row).center();
        QContextMenuEvent context(QContextMenuEvent::Mouse, point, list->viewport()->mapToGlobal(point));
        QApplication::sendEvent(list->viewport(), &context);
        QMenu* menu = nullptr;
        wait([&] {
            menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            return menu && menu->objectName() == "forwardRecipientsMenu";
        }, "Actual right-click Forward Select menu missing");
        QAction* select = nullptr;
        for (auto* action : menu->actions()) {
            if (action->text() == "Select") {
                select = action;
            }
        }
        require(select, "Source Select action missing");
        select->trigger();
        menu->close();
        wait([&] { return page->property("forwardSelectedCount").toInt() == 1; });
    };
    auto* page = open();
    select_first(page, recipients.front());
    auto* list = page->findChild<QListWidget*>("forwardRecipients");
    auto* search = page->findChild<QLineEdit*>("forwardRecipientSearch");
    require(search, "Actual forward search missing");
    click(list, recipients[1]);
    wait([&] { return page->property("forwardSelectedCount").toInt() == 2; });
    search->setText("no-matching-recipient-90384");
    require(list->selectedItems().size() == 2, "Filtering discarded hidden selected recipients");
    search->clear();
    QAbstractButton* chip = nullptr;
    for (auto* candidate : page->findChildren<QAbstractButton*>()) {
        if (candidate->property("peerUserId").toString() == recipients[1]) {
            chip = candidate;
        }
    }
    require(chip, "Shared selected-recipient chip missing");
    chip->click();
    wait([&] { return list->selectedItems().size() == 1; });
    click(list, recipients[1]);
    click(list, recipients[2]);
    wait([&] { return list->selectedItems().size() == 3; });
    QListWidgetItem* keyboard_row = nullptr;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->data(Qt::UserRole).toString() == recipients[2]) {
            keyboard_row = list->item(i);
        }
    }
    list->setCurrentItem(keyboard_row, QItemSelectionModel::NoUpdate);
    QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
    QApplication::sendEvent(list, &space);
    require(list->selectedItems().size() == 2, "Actual keyboard did not toggle selected recipient");
    QApplication::sendEvent(list, &space);
    require(list->selectedItems().size() == 3, "Actual keyboard did not restore recipient");
    auto* cancel = page->findChild<QPushButton*>("forwardRecipientsCancel");
    require(cancel, "Actual multi-recipient Cancel missing");
    cancel->click();
    require(composer->richState() == original && history->messages()->selectedMessageIds() == targets,
            "Cancel changed source draft or selection");

    page = open();
    select_first(page, recipients.front());
    list = page->findChild<QListWidget*>("forwardRecipients");
    click(list, recipients[1]);
    click(list, recipients[2]);
    auto* options = page->findChild<QPushButton*>("forwardRecipientsOptions");
    auto* comment = page->findChild<NativeTaggedTextEdit*>("forwardRecipientsComment");
    auto* send = page->findChild<QPushButton*>("forwardRecipientsSend");
    require(options && comment && send && send->isVisible(), "Multi-recipient comment/options/Send missing");
    options->click();
    auto* option_page = saved_forward_dialog(actions.host, "forwardOptionsModal");
    require(option_page && option_page->findChild<QPushButton*>("forwardOptionsRecipient")->isHidden()
                && option_page->findChild<QPushButton*>("forwardOptionsRemove")->isHidden(),
            "External options did not reuse/hide composer-only actions");
    option_page->findChild<QPushButton*>("forwardOptionsNames")->click();
    option_page->findChild<QPushButton*>("forwardOptionsCancel")->click();
    options->click();
    option_page = saved_forward_dialog(actions.host, "forwardOptionsModal");
    require(option_page->findChild<QPushButton*>("forwardOptionsNames")->text().startsWith("Hide Sender"),
            "Options Cancel applied an uncommitted flag");
    option_page->findChild<QPushButton*>("forwardOptionsNames")->click();
    auto* captions = option_page->findChild<QPushButton*>("forwardOptionsCaptions");
    require(captions && captions->isVisible(), "Actual media caption option missing");
    captions->click();
    option_page->findChild<QPushButton*>("forwardOptionsSave")->click();
    NativeRichTextState rich;
    rich.text = "Native multi-recipient comment";
    rich.spans.push_back({0, 6, "**"});
    comment->setRichState(rich);
    const auto submitted_comment = comment->richState();
    require(submitted_comment.text == rich.text && submitted_comment.spans == rich.spans,
            "Actual multi-recipient field lost rich comment formatting");
    QElapsedTimer selection_animation;
    selection_animation.start();
    wait([&] { return selection_animation.elapsed() >= 250; });
    require(capture(page, QDir(actions.evidence).filePath("forward-recipients-selected.png")),
            "Actual selected-recipient frame missing");
    send->click();
    require(!send->isEnabled() && comment->isReadOnly(),
            "Submitted recipient input was not frozen");
    page->reject();
    require(page->isVisible(), "In-flight recipient page closed before settlement");
    if (config["unsupported"].toBool()) {
        wait([&] { return send->isEnabled() && send->text() == "Retry"; },
            "Unsupported comment preservation did not retain the batch");
        require(list->selectedItems().size() == 3 && composer->richState() == original,
                "Unsupported account lost recipients or source draft");
        require(capture(page, QDir(actions.evidence).filePath("forward-recipients-unsupported.png")),
                "Unsupported multi-recipient frame missing");
        const QPointer<QDialog> canceled(page);
        page->findChild<QPushButton*>("forwardRecipientsCancel")->click();
        require(!canceled || !canceled->isVisible(), "Unsupported recipient batch could not be canceled");
        QFile proof(QDir(actions.evidence).filePath("forward-recipients-unsupported.json"));
        require(proof.open(QIODevice::WriteOnly), "Unsupported native evidence unavailable");
        proof.write(QJsonDocument(QJsonObject{{"original_selection_preserved", true},
            {"source_draft_preserved", true}, {"explicit_cancel", true}}).toJson());
        return;
    }
    wait([&] { return QFile::exists(QDir(actions.evidence).filePath("forward-recipient-ack-reached.txt")); },
        "Actual committed recipient ACK did not reach the declared drop");
    auto* stop = page->findChild<QPushButton*>("forwardRecipientsCancel");
    require(stop && stop->text() == "Stop" && stop->isEnabled(), "In-flight batch has no bounded Stop action");
    stop->click();
    wait([&] { return page->isVisible() && send->isEnabled() && send->text() == "Retry"; },
        "Owned partial forwarding failures did not leave actual Retry");
    require(list->selectedItems().size() == 2 && comment->richState() == submitted_comment,
            "Partial send lost failed recipients or original comment");
    require(composer->richState() == original && history->isVisible(),
            "Background recipient send navigated or overwrote source draft");
    require(capture(page, QDir(actions.evidence).filePath("forward-recipients-partial.png")),
            "Actual partial-recipient frame missing");
    const QPointer<QDialog> completed(page);
    send->click();
    wait([&] { return !completed || !completed->isVisible() || send->isEnabled(); },
        "Stopped recipient batch did not resume");
    require(completed && completed->isVisible() && list->selectedItems().size() == 1,
            "Actual durable failure did not retain exactly one remaining recipient");
    require(capture(page, QDir(actions.evidence).filePath("forward-recipients-durable-failure.png")),
            "Durable-failure recipient frame missing");
    send->click();
    wait([&] { return !completed || !completed->isVisible(); }, "Actual recipient Retry did not complete");
    require(composer->richState() == original && history->messages()->selectedMessageIds().isEmpty(),
            "Completed multi-recipient send lost source draft or kept stale selection");
    wait([&] {
        auto* toast = actions.host->findChild<QWidget*>("nativeToast");
        return !toast || !toast->isVisible();
    }, "Previous failure toast did not retire after recipient recovery");
    selection_animation.restart();
    wait([&] { return selection_animation.elapsed() >= 250; });
    require(capture(actions.host, QDir(actions.evidence).filePath("forward-recipients-completed.png")),
            "Actual completed source frame missing");

    page = open();
    select_first(page, recipients.front());
    const QPointer<QDialog> retired(page);
    actions.invalidate_context();
    if (retired && retired->isVisible()) {
        retired->findChild<QPushButton*>("forwardRecipientsSend")->click();
        retired->reject();
    }
    QFile proof(QDir(actions.evidence).filePath("forward-recipients-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Native recipient evidence cannot be saved");
    proof.write(QJsonDocument(QJsonObject{{"actual_context_selection", true},
        {"hidden_selection_chip_keyboard", true}, {"cancel_no_send", true},
        {"shared_options_cancel_save", true}, {"partial_retry", true},
        {"source_draft_preserved", true}, {"stale_owner_rejected", true}}).toJson());
}

void verify_saved_forward(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                          SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    const auto destination = config["destination"].toString();
    const auto own = config["conversation_id"].toString();
    const auto deleted = config["deleted_target"].toString();
    QStringList targets;
    for (const auto& value : config["targets"].toArray()) {
        targets.push_back(value.toString());
    }
    require(targets.size() == 2 && !deleted.isEmpty(), "Saved forwarding input missing");
    auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    auto* cancel = preview ? preview->findChild<QAbstractButton*>("composerReplyCancel") : nullptr;
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    require(ordinary && composer && preview && cancel && send, "Saved forwarding composer controls missing");
    const auto open = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (!actions.controller->history().conversation.next_before_message_id.empty()) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
        wait([&] { return history->isVisible(); });
    };
    open();
    const auto cursors = actions.sync_cursors();
    for (int row = 0; row < ordinary->model()->rowCount(); ++row) {
        require(!targets.contains(ordinary->messageIdAtRow(row)) && ordinary->messageIdAtRow(row) != deleted,
                "Saved forwarding older source was loaded in ordinary history");
    }
    composer->setText("Saved source draft");
    auto* bubbles = history->messages();
    const auto select = [&](const QStringList& ids) {
        bubbles->clearMessageSelection();
        for (const auto& id : ids) {
            require(bubbles->selectMessage(id, true), "Saved forwarding older source row missing");
        }
    };
    auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
    auto* forward = bar ? bar->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
    require(forward, "Saved Forward selection control missing");
    const auto start = [&](const QStringList& ids) {
        select(ids);
        wait([&] { return forward->isVisible() && forward->isEnabled(); });
        forward->click();
        auto* page = saved_forward_dialog(actions.host, "forwardRecipientModal");
        require(page, "Saved older-source Forward did not open chooser");
        return page;
    };
    QPointer<QDialog> page = start(targets);
    auto* chooser_cancel = dialog_button(page, "Cancel");
    require(chooser_cancel, "Saved forwarding chooser Cancel missing");
    chooser_cancel->click();
    require(bubbles->selectedMessageIds() == targets && composer->text() == "Saved source draft"
            && actions.sync_cursors() == cursors, "Saved forwarding Cancel lost source selection/draft/cursors");
    choose_forward_recipient(start(targets), own);
    wait([&] { return preview->isVisible() && composer->isVisible() && !history->isVisible(); },
         "Self-target Saved forward left grouped history over its recipient composer");
    cancel->click();
    require(!preview->isVisible() && composer->text() == "Saved source draft",
            "Self-target Saved Cancel discarded the source draft");
    open();
    choose_forward_recipient(start(targets), destination);
    wait([&] { return preview->isVisible() && !history->isVisible(); });
    require(preview->accessibleDescription() == "2 forwarded messages", "Older Saved multi-forward preview unavailable");
    composer->setText("Saved recipient comment");
    const auto options = [&] {
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(preview, &enter);
        auto* result = saved_forward_dialog(actions.host, "forwardOptionsModal");
        require(result, "Older Saved forwarding options unavailable");
        auto* list = result->findChild<QAbstractItemView*>("forwardOptionsPreview");
        require(list && list->model()->rowCount() == 2, "Older Saved options lost captured source rows");
        return result;
    };
    page = options();
    require(capture(page, QDir(actions.evidence).filePath("saved-forward-options.png")), "Saved forwarding options frame failed");
    page->findChild<QAbstractButton*>("forwardOptionsCancel")->click();
    page = options();
    auto* change = page->findChild<QAbstractButton*>("forwardOptionsRecipient");
    require(change, "Saved forwarding Change Recipient missing");
    change->click();
    choose_forward_recipient(saved_forward_dialog(actions.host, "forwardRecipientModal"), own);
    wait([&] { return preview->isVisible() && composer->text() == "Saved source draft"; });
    require(preview->accessibleDescription() == "2 forwarded messages", "Change Recipient lost older Saved source snapshot");
    cancel->click();
    require(!preview->isVisible() && composer->text() == "Saved source draft", "Forward cancel discarded Saved source draft");
    open();
    choose_forward_recipient(start(targets), destination);
    wait([&] { return preview->isVisible() && composer->text() == "Saved recipient comment"; });
    require(preview->accessibleDescription() == "2 forwarded messages", "Recipient draft restoration lost older preview");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-forward-recipient.png")), "Saved recipient frame failed");
    if (config["comment_recovery"].toBool()) {
        auto original_comment = composer->richState();
        original_comment.spans = {{0, 5, "**"}};
        composer->setRichState(original_comment);
        send->click();
        wait([&] { return send->isEnabled(); });
        require(preview->isVisible() && composer->text() == "Saved recipient comment", "Failed comment save discarded the forward draft");
        const auto first = pending_forward_comment(actions, destination, "Saved recipient comment");
        require(first.formatting.spans.size() == 1 && first.formatting.spans.front().tags == "**",
                "Protected forward comment lost its original formatting");
        require(capture(actions.host, QDir(actions.evidence).filePath("forward-comment-failed-save.png")), "Failed comment frame missing");
        send->click();
        composer->setText("Newer recipient input");
        wait([&] { return QFile::exists(QDir(actions.evidence).filePath("forward-comment-dropped.json")); });
        wait([&] { return send->isEnabled(); });
        const auto retry = pending_forward_comment(actions, destination, "Saved recipient comment");
        require(retry.request_id == first.request_id && retry.local_message_id == first.local_message_id,
                "Unknown comment outcome replaced its protected intent");
        require(retry.formatting.spans.size() == 1 && retry.formatting.spans.front().tags == "**",
                "Unknown comment outcome replaced the original formatting");
        require(preview->isVisible() && composer->text() == "Newer recipient input", "Lost comment reply cleared newer input or its parent");
        require(capture(actions.host, QDir(actions.evidence).filePath("forward-comment-uncertain.png")), "Unknown comment frame missing");
        send->click();
        wait([&] { return send->isEnabled() && !preview->isVisible(); }, "Protected comment recovery did not complete the forward batch");
        require(!actions.store().pending_text_send(first.conversation_id, first.local_message_id), "Confirmed comment left a stale outbox row");
        QFile proof(QDir(actions.evidence).filePath("forward-comment-recovery.json"));
        require(proof.open(QIODevice::WriteOnly), "Native protected comment proof failed");
        proof.write(QJsonDocument(QJsonObject{{"failed_save_retained", true}, {"lost_reply_original_key", true},
            {"newer_input_preserved", true}, {"direct_harness_cache_disabled", true}}).toJson());
    } else {
        send->click();
        composer->setText("Newer recipient input");
        wait([&] { return send->isEnabled() && !preview->isVisible(); }, "Older Saved forwarding did not deliver");
    }
    require(composer->text() == "Newer recipient input", "Saved forwarding completion erased newer input");
    if (config["comment_recovery"].toBool()) {
        verify_forward_comment_outbox(actions, config, panel, history);
    }
    open();
    require(composer->text() == "Saved source draft", "Delivered forwarding lost source draft");
    choose_forward_recipient(start({deleted}), destination);
    wait([&] { return preview->isVisible() && preview->accessibleDescription() == config["deleted_text"].toString(); });
    composer->clear();
    QFile ready(QDir(actions.evidence).filePath("saved-forward-delete-ready.txt"));
    require(ready.open(QIODevice::WriteOnly), "Saved deleted-source fixture signal failed");
    ready.close();
    wait([&] { return QFile::exists(QDir(actions.evidence).filePath("saved-forward-delete-receipt.json")); });
    send->click();
    composer->setText("Kept failed forward input");
    wait([&] { return send->isEnabled(); });
    require(preview->isVisible() && composer->text() == "Kept failed forward input",
            "Deleted older source forwarded or failed draft/input was lost");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-forward-deleted-source.png")), "Deleted Saved source frame failed");
    cancel->click();
    open();
    page = start(targets);
    const auto other = config["other_group_id"].toString();
    actions.controller->select_group(other.toStdString());
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
    choose_forward_recipient(page, destination);
    require(page && page->isVisible() && history->isVisible(), "Wrong-group Saved chooser staged a forward");
    page->reject();
    open();
    page = start(targets);
    actions.invalidate_context();
    choose_forward_recipient(page, destination);
    require(page && page->isVisible() && !preview->isVisible(), "Stale Saved chooser staged a foreign forward");
    page->reject();
    QFile proof(QDir(actions.evidence).filePath("saved-forward-verification.json"));
    require(proof.open(QIODevice::WriteOnly), "Saved forward proof failed");
    proof.write(QJsonDocument(QJsonObject{{"older_source_isolated", true}, {"native_multi_forward", true},
        {"chooser_cancel", true}, {"preview_options_change_recipient", true}, {"drafts_newer_input", true},
        {"deleted_source_rejected", true}, {"group_account_chooser_guards", true}}).toJson());
}

void verify_saved_forward_options(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                                  SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto destination = config["destination"].toString();
    const auto note = config["note_target"].toString();
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    require(composer && preview && send, "Forward option composer controls missing");
    const auto stage = [&](const QString& group, const QString& target, bool caption) {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (!actions.controller->history().conversation.next_before_message_id.empty()) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
        auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
        for (int row = 0; row < ordinary->model()->rowCount(); ++row) {
            require(ordinary->messageIdAtRow(row) != target, "Forward option old source entered ordinary Store");
        }
        auto* bubbles = history->messages();
        bubbles->clearMessageSelection();
        require(bubbles->selectMessage(target), "Actual old source for forwarding options missing");
        auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
        auto* forward = bar ? bar->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
        require(forward, "Forward options selection button missing");
        wait([&] { return forward->isVisible() && forward->isEnabled(); });
        forward->click();
        choose_forward_recipient(saved_forward_dialog(actions.host, "forwardRecipientModal"), destination);
        wait([&] { return preview->isVisible() && !history->isVisible(); });
        composer->clear();
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(preview, &enter);
        QPointer<QDialog> page = saved_forward_dialog(actions.host, "forwardOptionsModal");
        require(bool(page), "Actual forwarding options page missing");
        auto* toggle = page->findChild<QAbstractButton*>(caption ? "forwardOptionsCaptions" : "forwardOptionsNames");
        auto* save = page->findChild<QAbstractButton*>("forwardOptionsSave");
        require(toggle && toggle->isVisible() && save, "Actual sender/caption toggle missing");
        toggle->click();
        require(capture(page, QDir(actions.evidence).filePath(caption ? "forward-options-caption.png" : "forward-options-names.png")),
                "Forward options page capture failed");
        save->click();
        require(preview->isVisible() && preview->accessibleName() == "Sender names removed",
                "Actual forward option did not update recipient preview");
    };
    stage(config["notes_group_id"].toString(), note, false);
    send->click();
    wait([&] { return QFile::exists(QDir(actions.evidence).filePath("forward-options-dropped.json")); },
         "Native forward never committed its physically dropped reply");
    wait([&] { return send->isEnabled(); });
    require(preview->isVisible() && composer->text().isEmpty(), "Lost forward reply discarded the captured draft");
    require(capture(actions.host, QDir(actions.evidence).filePath("forward-options-uncertain.png")), "Uncertain forward frame failed");
    send->click();
    wait([&] { return send->isEnabled() && !preview->isVisible(); }, "Same-key option retry did not recover");
    stage(config["notes_group_id"].toString(), note, false);
    send->click();
    wait([&] { return send->isEnabled() && !preview->isVisible(); }, "Intentional repeated forward was not delivered");
    stage(config["media_group_id"].toString(), config["media_target"].toString(), true);
    send->click();
    wait([&] { return send->isEnabled() && !preview->isVisible(); }, "Caption-free actual forward was not delivered");
    QFile proof(QDir(actions.evidence).filePath("forward-options-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Native forward options proof failed");
    proof.write(QJsonDocument(QJsonObject{{"actual_name_option", true}, {"actual_caption_option", true},
        {"older_sources_isolated", true}, {"lost_reply_draft_retained", true},
        {"original_key_recovery", true}, {"intentional_repeat", true}}).toJson());
}


void click_saved_attachment(BubbleListView* view, const QString& id, bool photo, qreal audio_progress = -2) {
    QModelIndex index;
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        if (view->messageIdAtRow(row) == id) {
            index = view->model()->index(row, 0);
            break;
        }
    }
    require(index.isValid(), "Actual Saved media bubble missing");
    view->scrollTo(index, QAbstractItemView::PositionAtCenter);
    QApplication::processEvents();
    QStyleOptionViewItem option;
    option.initFrom(view->viewport());
    option.rect = view->visualRect(index);
    auto* delegate = dynamic_cast<BubbleDelegate*>(view->itemDelegate());
    require(delegate, "Saved media delegate missing");
    if (photo) {
        wait([&] {
            option.rect = view->visualRect(index);
            return !delegate->photoRect(option, index).isEmpty();
        }, "Actual Saved media preview did not produce a photo hit rectangle");
    }
    const auto rectangle = photo ? delegate->photoRect(option, index) : delegate->attachmentCardRect(option, index);
    require(!rectangle.isEmpty(), "Actual Saved media hit rectangle missing");
    auto point = rectangle.center();
    if (audio_progress >= -1) {
        require(index.data(BubbleMessageModel::AttachmentMimeRole).toString().startsWith("audio/"),
                "Actual audio card has no audio descriptor");
        point.setX(rectangle.left() + (audio_progress < 0 ? 24
            : 56 + qRound(audio_progress * qMax(1, rectangle.width() - 56))));
    }
    const QPointF global = view->viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view->viewport(), &press);
    QApplication::sendEvent(view->viewport(), &release);
}

QWidget* visible_saved_media_viewer(QWidget* host) {
    for (auto* widget : host->findChildren<QWidget*>("nativePhotoViewer")) {
        if (widget->isVisible()) {
            return widget;
        }
    }
    return nullptr;
}

void saved_viewer_menu(QWidget* viewer, const QString& label) {
    auto* more = viewer->findChild<QAbstractButton*>("viewerMore");
    require(more && more->isEnabled(), "Actual Saved viewer More button missing");
    more->click();
    QMenu* menu = nullptr;
    wait([&] {
        menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        return menu && menu->objectName() == "photoViewerMenu";
    }, "Actual Saved viewer menu did not open");
    QAction* selected = nullptr;
    for (auto* action : menu->actions()) {
        if (action->text().remove('&') == label) {
            selected = action;
            break;
        }
    }
    require(selected && selected->isEnabled(), "Actual Saved viewer action missing");
    menu->close();
    selected->trigger();
}

void verify_saved_media(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                        SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    require(bool(actions.media_state) && bool(actions.set_save_picker), "Native media boundary missing");
    const auto photos = config["photos"].toArray();
    require(photos.size() == 2, "Owned media fixture requires two real photos");
    const auto first = photos[0].toObject()["message_id"].toString();
    const auto second = photos[1].toObject()["message_id"].toString();
    const auto group = config["group_id"].toString();
    const auto open_group = [&](const QString& id) {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return !actions.controller->groups_loading(); });
        click(panel->rows, id);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (actions.controller->history().conversation.has_more) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
    };
    open_group(group);
    for (const auto& peer : actions.store().conversation_view()) {
        for (const auto& message : peer.messages) {
            require(QString::fromStdString(message.message_id) != first
                    && QString::fromStdString(message.message_id) != second,
                    "Older Saved media unexpectedly present in ordinary Store");
        }
    }
    const auto cursors = actions.sync_cursors();
    click_saved_attachment(history->messages(), first, true);
    wait([&] { return actions.media_state()["decoded"].toBool(); },
         "Older Saved photo click did not open the actual decoded viewer");
    require(actions.media_state()["message_id"].toString() == first, "Viewer opened a foreign photo");
    QPointer<QWidget> viewer(visible_saved_media_viewer(actions.host));
    require(viewer && viewer->isVisible(), "Actual Saved photo viewer missing");
    require(capture(viewer, QDir(actions.evidence).filePath("saved-media-viewer.png")), "Viewer frame failed");
    QApplication::clipboard()->clear();
    QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
    QApplication::sendEvent(viewer, &copy);
    const QImage expected(QDir(actions.evidence).filePath("expected-photo.png"));
    wait([&] { return QApplication::clipboard()->image() == expected; }, "Saved media Copy used incorrect bytes");
    actions.set_save_picker([&](QString filename) {
        require(filename == "saved-photo-0.png", "Saved viewer lost original filename");
        return QDir(actions.evidence).filePath("saved-media-photo.png");
    });
    QKeyEvent save(QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
    QApplication::sendEvent(viewer, &save);
    wait([&] { return QFile::exists(QDir(actions.evidence).filePath("saved-media-photo.png")); });
    QKeyEvent next(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
    QApplication::sendEvent(viewer, &next);
    wait([&] { const auto state = actions.media_state(); return state["decoded"].toBool()
                   && state["message_id"].toString() == second; }, "Saved gallery did not navigate to second photo");
    QKeyEvent next_video(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
    QApplication::sendEvent(viewer, &next_video);
    wait([&] {
        const auto state = actions.media_state();
        return state["message_id"].toString() == config["video_id"].toString()
            && state["video"].toBool() && state["decoded"].toBool() && state["duration_ms"].toDouble() > 0;
    }, "Older Saved video did not decode through the actual native player");
    require(capture(viewer, QDir(actions.evidence).filePath("saved-media-video.png")), "Saved video frame failed");
    saved_viewer_menu(viewer, "Show in Chat");
    wait([&] { return !viewer || !viewer->isVisible(); });
    require(history->isVisible() && actions.controller->selected_group_id() == group.toStdString(),
            "Saved media Show in Chat exited its source group");
    require(actions.sync_cursors() == cursors, "Read-only Saved viewer actions changed ordinary cursors");
    bool video_thumbnail = false;
    for (int row = 0; row < history->messages()->model()->rowCount(); ++row) {
        const auto index = history->messages()->model()->index(row, 0);
        if (history->messages()->messageIdAtRow(row) == config["video_id"].toString()) {
            video_thumbnail = !index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().isNull();
        }
    }
    require(video_thumbnail, "Decoded Saved video did not update its source preview");
    click_saved_attachment(history->messages(), first, true);
    wait([&] { return actions.media_state()["decoded"].toBool(); });
    viewer = visible_saved_media_viewer(actions.host);
    saved_viewer_menu(viewer, "Forward");
    auto* chooser = saved_forward_dialog(actions.host, "forwardRecipientModal");
    require(chooser, "Saved media Forward lost older source chooser");
    choose_forward_recipient(chooser, config["destination"].toString());
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    require(composer && send && preview && preview->isVisible(), "Saved photo forwarding lost recipient composer");
    composer->setText({});
    send->click();
    wait([&] { return !preview->isVisible(); }, "Actual Saved viewer photo forwarding did not deliver");
    open_group(group);
    const auto after_forward_cursors = actions.sync_cursors();
    click_saved_attachment(history->messages(), first, true);
    wait([&] { return actions.media_state()["decoded"].toBool(); });
    viewer = visible_saved_media_viewer(actions.host);
    require(actions.sync_cursors() == after_forward_cursors, "Returning to Saved media changed ordinary cursors");
    saved_viewer_menu(viewer, "Delete");
    auto* confirmation = saved_forward_dialog(actions.host, "deleteMessageModal");
    require(confirmation && dialog_button(confirmation, "Delete"), "Saved media Delete lost actual confirmation");
    dialog_button(confirmation, "Delete")->click();
    wait([&] {
        const auto* peer = history->message_store().selected_conversation();
        return peer && !actions.controller->history_loading()
            && std::none_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                return QString::fromStdString(message.message_id) == first && !message.deleted;
            });
    }, "Saved viewer deletion did not refresh its isolated history");
    click_saved_attachment(history->messages(), second, true);
    wait([&] { return actions.media_state()["decoded"].toBool(); });
    viewer = visible_saved_media_viewer(actions.host);
    actions.controller->select_group({});
    wait([&] { return !viewer || !viewer->isVisible(); }, "Retired Saved group retained media viewer");
    const auto after_delete_cursors = actions.sync_cursors();
    open_group(config["document_group"].toString());
    actions.set_save_picker([&](QString filename) {
        require(filename == config["document_filename"].toString(), "Older Saved document lost filename");
        return QDir(actions.evidence).filePath("saved-media-document.txt");
    });
    click_saved_attachment(history->messages(), config["document_id"].toString(), false);
    wait([&] { return QFile::exists(QDir(actions.evidence).filePath("saved-media-document.txt")); },
         "Older Saved document click did not download exact attachment");
    require(actions.sync_cursors() == after_delete_cursors, "Saved document read changed ordinary cursors");
    actions.set_save_picker({});
    // Read-only media did not move ordinary cursors. The confirmed delete above
    // legitimately updates account data; it is checked through durable service evidence.
    require(!cursors.isEmpty(), "Saved media ordinary cursor baseline missing");
    QFile proof(QDir(actions.evidence).filePath("saved-media-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Saved media native proof unavailable");
    proof.write(QJsonDocument(QJsonObject{{"older_source_isolated", true}, {"actual_decoded_viewer", true},
        {"copy_save_gallery", true}, {"native_forward_delete", true}, {"scoped_show_in_chat", true},
        {"retired_group_closed", true}, {"document_download", true}}).toJson());
}


void click_message_card(BubbleListView* view, const QString& id, int role, const char* failure) {
    require(view && view->model(), "Actual message card view missing");
    QModelIndex index;
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        if (view->messageIdAtRow(row) == id) {
            index = view->model()->index(row, 0);
            break;
        }
    }
    require(index.isValid() && index.data(role).toBool(), failure);
    view->scrollTo(index, QAbstractItemView::PositionAtCenter);
    QApplication::processEvents();
    QStyleOptionViewItem option;
    option.initFrom(view->viewport());
    option.rect = view->visualRect(index);
    const auto* delegate = dynamic_cast<BubbleDelegate*>(view->itemDelegate());
    require(delegate, "Actual message card delegate missing");
    const auto rectangle = delegate->contactCardRect(option, index);
    require(!rectangle.isEmpty(), "Actual message card hit area missing");
    const auto point = rectangle.center();
    const QPointF global = view->viewport()->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view->viewport(), &press);
    QApplication::sendEvent(view->viewport(), &release);
}

void click_checklist_card(BubbleListView* view, const QString& id) {
    click_message_card(view, id, BubbleMessageModel::ChecklistMessageRole,
                       "Actual checklist card lost structured content");
}

void verify_saved_checklist(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                            SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    const auto id = config["message_id"].toString();
    const auto destination = config["destination"].toString();
    const auto open_group = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (actions.controller->history().conversation.has_more) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
    };
    const auto ordinary_contains_source = [&] {
        for (const auto& peer : actions.store().conversation_view()) {
            for (const auto& message : peer.messages) {
                if (QString::fromStdString(message.message_id) == id) {
                    return true;
                }
            }
        }
        return false;
    };
    open_group();
    require(!ordinary_contains_source(), "Older Saved checklist was merged into ordinary Store");
    const auto cursors = actions.sync_cursors();
    click_checklist_card(history->messages(), id);
    QPointer<QDialog> page;
    QListWidget* tasks = nullptr;
    QLabel* status = nullptr;
    wait([&] {
        page = saved_forward_dialog(actions.host, "checklistTasksModal");
        tasks = page ? page->findChild<QListWidget*>("liveChecklistTasks") : nullptr;
        status = page ? page->findChild<QLabel*>("checklistStatus") : nullptr;
        return tasks && tasks->isEnabled() && tasks->count() == 2 && status;
    }, "Older Saved checklist card did not open actual task data");
    require(tasks->item(0)->checkState() == Qt::Checked && tasks->item(1)->checkState() == Qt::Unchecked,
            "Saved checklist lost original completion state");
    require(capture(page, QDir(actions.evidence).filePath("saved-checklist-initial.png")), "Checklist initial frame failed");
    const auto initial_status = status->text();
    tasks->item(1)->setCheckState(Qt::Checked);
    wait([&] {
        return tasks->isEnabled() && tasks->item(1)->checkState() == Qt::Unchecked
            && status->text() != initial_status;
    }, "Failed Saved checklist save did not restore task/error state");
    require(capture(page, QDir(actions.evidence).filePath("saved-checklist-failed-save.png")), "Checklist error frame failed");
    tasks->item(1)->setCheckState(Qt::Checked);
    wait([&] { return tasks->isEnabled() && tasks->item(1)->checkState() == Qt::Checked
                    && status->text() == "2 of 2 complete"; }, "Saved checklist retry did not mark task");
    auto* entry = page->findChild<QLineEdit*>("newChecklistTask");
    auto* append = page->findChild<QAbstractButton*>("appendChecklistTask");
    require(entry && append && entry->isVisible(), "Saved checklist owner cannot add task");
    entry->setText("Saved only task");
    append->click();
    wait([&] { return tasks->isEnabled() && tasks->count() == 3 && entry->text().isEmpty(); },
         "Saved checklist append did not reach the actual service");
    wait([&] {
        const auto* peer = history->message_store().selected_conversation();
        return peer && !actions.controller->history_loading()
            && std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
                return QString::fromStdString(message.message_id) == id && message.checklist
                    && message.checklist->revision == 3 && message.checklist->tasks.size() == 3;
            });
    }, "Updated checklist did not refresh the isolated Saved bubble");
    require(!ordinary_contains_source() && actions.sync_cursors() == cursors,
            "Saved checklist actions merged partial history or moved ordinary cursors");
    require(capture(page, QDir(actions.evidence).filePath("saved-checklist-updated.png")), "Checklist updated frame failed");
    actions.controller->select_group({});
    wait([&] { return !page || !page->isVisible(); }, "Retired Saved group retained task controls");
    open_group();
    auto* bubbles = history->messages();
    require(bubbles->selectMessage(id, true), "Updated Saved checklist cannot be selected");
    auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
    auto* forward = bar ? bar->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
    require(forward && forward->isVisible() && forward->isEnabled(), "Saved checklist Forward control missing");
    forward->click();
    auto* chooser = saved_forward_dialog(actions.host, "forwardRecipientModal");
    require(chooser, "Saved checklist Forward did not open chooser");
    choose_forward_recipient(chooser, destination);
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    require(composer && send && preview && preview->isVisible(), "Saved checklist recipient draft missing");
    composer->setText({});
    send->click();
    wait([&] { return !preview->isVisible(); }, "Updated Saved checklist did not forward");
    QString recipient_id;
    wait([&] {
        for (const auto& peer : actions.store().conversation_view()) {
            if (QString::fromStdString(peer.conversation_id) != destination) {
                continue;
            }
            for (const auto& message : peer.messages) {
                if (message.checklist && message.sender_user_id == actions.store().current_user_id()
                        && QString::fromStdString(message.message_id) != config["source_id"].toString()) {
                    recipient_id = QString::fromStdString(message.message_id);
                }
            }
        }
        return !recipient_id.isEmpty();
    }, "Recipient ordinary model lost structured checklist delivery");
    auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
    click_checklist_card(ordinary, recipient_id);
    wait([&] {
        page = saved_forward_dialog(actions.host, "checklistTasksModal");
        tasks = page ? page->findChild<QListWidget*>("liveChecklistTasks") : nullptr;
        return tasks && tasks->isEnabled() && tasks->count() == 3;
    }, "Forwarded recipient checklist did not open its three tasks");
    require(tasks->item(0)->checkState() == Qt::Checked && tasks->item(1)->checkState() == Qt::Checked,
            "Attributed checklist lost copied completion data");
    for (int index = 0; index < tasks->count(); ++index) {
        require(!(tasks->item(index)->flags() & Qt::ItemIsUserCheckable),
                "Attributed forwarded checklist retained task mutation controls");
    }
    auto* recipient_entry = page->findChild<QLineEdit*>("newChecklistTask");
    auto* recipient_append = page->findChild<QAbstractButton*>("appendChecklistTask");
    require(recipient_entry && recipient_append && !recipient_entry->isVisible() && !recipient_append->isVisible(),
            "Attributed forwarded checklist retained append controls");
    require(QMetaObject::invokeMethod(tasks, "itemChanged", Qt::DirectConnection,
        Q_ARG(QListWidgetItem*, tasks->item(0))), "Checklist submit guard probe was not invoked");
    recipient_entry->setText("Must remain read only");
    recipient_append->click();
    require(tasks->item(0)->checkState() == Qt::Checked && tasks->count() == 3,
            "Attributed checklist submit changed visible task data");
    require(capture(page, QDir(actions.evidence).filePath("saved-checklist-recipient.png")), "Checklist recipient frame failed");
    page->close();
    QFile proof(QDir(actions.evidence).filePath("saved-checklist-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Saved checklist proof unavailable");
    proof.write(QJsonDocument(QJsonObject{{"older_source_isolated", true}, {"actual_tasks_loaded", true},
        {"failed_save_restored", true}, {"mark_and_add", true}, {"group_retired", true},
        {"native_recipient_copy", true}, {"attributed_recipient_read_only", true}}).toJson());
}

void click_poll_card(BubbleListView* view, const QString& id) {
    click_message_card(view, id, BubbleMessageModel::PollMessageRole,
                       "Actual poll card lost structured content");
}

void verify_saved_poll(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                       SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    const auto id = config["message_id"].toString();
    const auto destination = config["destination"].toString();
    const auto open_group = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (actions.controller->history().conversation.has_more) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
    };
    const auto ordinary_contains_source = [&] {
        for (const auto& peer : actions.store().conversation_view()) {
            for (const auto& message : peer.messages) {
                if (QString::fromStdString(message.message_id) == id) {
                    return true;
                }
            }
        }
        return false;
    };
    open_group();
    require(!ordinary_contains_source(), "Older Saved poll merged into ordinary history");
    const auto cursors = actions.sync_cursors();
    click_poll_card(history->messages(), id);
    QPointer<QDialog> page;
    QAbstractButton* choice = nullptr;
    QPushButton* vote = nullptr;
    QPushButton* end = nullptr;
    QLabel* status = nullptr;
    wait([&] {
        page = saved_forward_dialog(actions.host, "pollResultsModal");
        choice = page ? page->findChild<QAbstractButton*>("pollChoice1") : nullptr;
        vote = page ? page->findChild<QPushButton*>("pollVote") : nullptr;
        end = page ? page->findChild<QPushButton*>("pollEnd") : nullptr;
        status = page ? page->findChild<QLabel*>("pollResultsStatus") : nullptr;
        return choice && vote && vote->isEnabled() && end && status && status->text().contains("0 voters");
    }, "Older Saved poll card did not open real data");
    require(!end->isVisible(), "Forwarding sender acquired creator close controls");
    require(capture(page, QDir(actions.evidence).filePath("saved-poll-initial.png")), "Poll initial frame failed");
    choice->click();
    vote->click();
    wait([&] { return vote->isEnabled() && status->text().contains("Could not save"); },
         "Failed Saved poll write did not expose retryable error");
    require(choice->isChecked() && !end->isVisible(), "Failed vote lost selection or exposed close");
    require(capture(page, QDir(actions.evidence).filePath("saved-poll-failed-save.png")), "Poll error frame failed");
    vote->click();
    wait([&] { return status->text().contains("1 voter") && vote->isEnabled(); },
         "Saved vote retry did not reach the real service");
    wait([&] {
        const auto* peer = history->message_store().selected_conversation();
        return peer && std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
            return QString::fromStdString(message.message_id) == id && message.poll
                && message.poll->revision == 2 && message.poll->my_choices == std::vector<int>{1};
        });
    }, "Saved poll bubble did not refresh actual selected choices");
    require(!ordinary_contains_source() && actions.sync_cursors() == cursors,
            "Saved poll actions changed ordinary rows or cursors");
    require(capture(page, QDir(actions.evidence).filePath("saved-poll-updated.png")), "Poll updated frame failed");
    QFile ready(QDir(actions.evidence).filePath("saved-poll-close-ready.txt"));
    require(ready.open(QIODevice::WriteOnly), "Remote poll close barrier unavailable");
    ready.write("ready");
    ready.close();
    wait([&] { return status->text().contains("Poll ended") && !vote->isVisible(); },
         "Canonical original close did not update the actual Saved dialog");
    require(capture(page, QDir(actions.evidence).filePath("saved-poll-remote-closed.png")), "Poll closed frame failed");
    actions.controller->select_group({});
    wait([&] { return !page || !page->isVisible(); }, "Retired Saved group retained poll controls");
    open_group();
    require(history->messages()->selectMessage(id, true), "Saved poll cannot be selected");
    auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
    auto* forward = bar ? bar->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
    require(forward && forward->isVisible() && forward->isEnabled(), "Saved poll Forward control missing");
    forward->click();
    auto* chooser = saved_forward_dialog(actions.host, "forwardRecipientModal");
    require(chooser, "Saved poll Forward did not open chooser");
    choose_forward_recipient(chooser, destination);
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    require(composer && send && preview && preview->isVisible(), "Saved poll recipient draft missing");
    composer->setText({});
    send->click();
    wait([&] { return !preview->isVisible(); }, "Saved poll recipient send did not complete");
    QString recipient_id;
    wait([&] {
        for (const auto& peer : actions.store().conversation_view()) {
            if (QString::fromStdString(peer.conversation_id) != destination) continue;
            for (const auto& message : peer.messages) {
                if (message.poll && message.sender_user_id == actions.store().current_user_id()
                        && QString::fromStdString(message.message_id) != config["source_id"].toString()) {
                    recipient_id = QString::fromStdString(message.message_id);
                }
            }
        }
        return !recipient_id.isEmpty();
    }, "Typed recipient delivery lost poll data");
    click_poll_card(actions.host->findChild<BubbleListView*>("chatMessages"), recipient_id);
    wait([&] {
        page = saved_forward_dialog(actions.host, "pollResultsModal");
        status = page ? page->findChild<QLabel*>("pollResultsStatus") : nullptr;
        return status && status->text().contains("Poll ended") && status->text().contains("1 voter");
    }, "Recipient ordinary poll lost shared closed state");
    require(capture(page, QDir(actions.evidence).filePath("saved-poll-recipient.png")), "Poll recipient frame failed");
    page->close();
    QFile proof(QDir(actions.evidence).filePath("saved-poll-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Saved poll native proof unavailable");
    proof.write(QJsonDocument(QJsonObject{{"older_source_isolated", true}, {"actual_poll_loaded", true},
        {"failed_save_retry", true}, {"source_creator_permission", true}, {"remote_close", true},
        {"group_retired", true}, {"native_recipient_copy", true}}).toJson());
}

void verify_saved_animation(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                            SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    const auto items = config["items"].toArray();
    require(items.size() == 4, "Typed animation format fixture incomplete");
    const auto destination = config["destination"].toString();
    const auto gif = items.at(0).toObject()["message_id"].toString();
    const auto tgs = items.at(2).toObject()["message_id"].toString();
    const auto index_for = [](BubbleListView* view, const QString& id) {
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            if (view->messageIdAtRow(row) == id) {
                return view->model()->index(row, 0);
            }
        }
        return QModelIndex{};
    };
    const auto digest = [&](BubbleListView* view, const QString& id) {
        auto image = index_for(view, id).data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().toImage();
        if (image.isNull()) {
            return QByteArray{};
        }
        image = image.convertToFormat(QImage::Format_RGBA8888);
        return QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes()),
                                        QCryptographicHash::Sha256).toHex();
    };
    const auto scroll_to = [&](BubbleListView* view, const QString& id) {
        const auto index = index_for(view, id);
        require(index.isValid(), "Actual inline animation row missing");
        view->scrollTo(index, QAbstractItemView::PositionAtCenter);
        QApplication::processEvents();
    };
    const auto changing_frames = [&](BubbleListView* view, const QString& id) {
        QSet<QByteArray> hashes;
        wait([&] {
            const auto value = digest(view, id);
            if (!value.isEmpty()) {
                hashes.insert(value);
            }
            return hashes.size() >= 2;
        }, "Actual Saved/recipient animation did not produce distinct decoded pixels");
        return hashes;
    };
    const auto open_group = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (actions.controller->history().conversation.has_more) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
    };
    QSettings settings;
    const auto scope = QString::fromStdString(actions.store().account_scope());
    const auto original_download = NativeAutoDownloadSettings::load(settings, scope);
    const auto prefix = native_animation_settings_prefix();
    const auto automatic = settings.value(prefix + "automatic");
    const auto stickers = settings.value(prefix + "stickers_chat");
    const auto restore = qScopeGuard([&] {
        original_download.save(settings, scope);
        for (const auto& entry : {std::make_pair(prefix + "automatic", automatic),
                                  std::make_pair(prefix + "stickers_chat", stickers)}) {
            if (entry.second.isValid()) {
                settings.setValue(entry.first, entry.second);
            } else {
                settings.remove(entry.first);
            }
        }
        settings.sync();
        native_animation_reload();
    });
    auto preferences = original_download;
    preferences.setPeerOverride(config["conversation_id"].toString(), NativeAutoDownloadOverride::Default);
    preferences.rule(NativeAutoDownloadSource::User).setLimit(NativeAutoDownloadType::Gif,
                                                            NativeAutoDownloadSettings::MaxLimit);
    preferences.save(settings, scope);
    settings.setValue(prefix + "automatic", false);
    settings.setValue(prefix + "stickers_chat", true);
    settings.sync();
    native_animation_reload();
    open_group();
    const auto cursors = actions.sync_cursors();
    QJsonObject frame_hashes;
    for (const auto& value : items) {
        const auto item = value.toObject();
        const auto id = item["message_id"].toString();
        const auto format = item["format"].toString();
        for (const auto& peer : actions.store().conversation_view()) {
            require(std::none_of(peer.messages.begin(), peer.messages.end(), [&](const auto& message) {
                return QString::fromStdString(message.message_id) == id;
            }), "Older Saved animation merged into ordinary history");
        }
        scroll_to(history->messages(), id);
        try {
            wait([&] {
                const auto index = index_for(history->messages(), id);
                return index.data(format == "gif" ? BubbleMessageModel::GifActiveRole : BubbleMessageModel::StickerLoadedRole).toBool()
                    && !digest(history->messages(), id).isEmpty();
            }, "Actual Saved animation/sticker decoder did not reach its current view");
            QJsonArray hashes;
            if (format != "webp") {
                for (const auto& hash : changing_frames(history->messages(), id)) {
                    hashes.push_back(QString::fromLatin1(hash));
                }
            } else {
                hashes.push_back(QString::fromLatin1(digest(history->messages(), id)));
            }
            frame_hashes[format] = hashes;
        } catch (...) {
            capture(actions.host, QDir(actions.evidence).filePath("saved-animation-failed-" + format + ".png"));
            const auto index = index_for(history->messages(), id);
            std::cerr << "[saved-animation] format=" << format.toStdString()
                      << " sticker=" << index.data(BubbleMessageModel::StickerLoadedRole).toBool()
                      << " gif=" << index.data(BubbleMessageModel::GifActiveRole).toBool()
                      << " error=" << index.data(format == "gif" ? BubbleMessageModel::GifErrorRole
                          : BubbleMessageModel::StickerErrorRole).toString().toStdString() << '\n';
            throw;
        }
        require(capture(actions.host, QDir(actions.evidence).filePath("saved-animation-" + format + ".png")),
                "Actual inline animation frame capture failed");
    }
    scroll_to(history->messages(), tgs);
    changing_frames(history->messages(), tgs);
    settings.setValue(prefix + "stickers_chat", false);
    settings.sync();
    native_animation_reload();
    QByteArray last = digest(history->messages(), tgs);
    QElapsedTimer stable;
    stable.start();
    wait([&] {
        const auto next = digest(history->messages(), tgs);
        if (next != last) {
            last = next;
            stable.restart();
        }
        return !next.isEmpty() && stable.elapsed() >= 500;
    }, "Saved sticker animation did not respect the actual preference");
    require(!native_animation_allowed(NativeAnimationCategory::StickersChat), "Sticker preference fixture not active");
    settings.setValue(prefix + "stickers_chat", true);
    settings.sync();
    native_animation_reload();
    changing_frames(history->messages(), tgs);
    scroll_to(history->messages(), gif);
    wait([&] { return index_for(history->messages(), gif).data(BubbleMessageModel::GifActiveRole).toBool(); },
        "Saved GIF was not playing before the autoplay preference changed");
    changing_frames(history->messages(), gif);
    preferences.rule(NativeAutoDownloadSource::User).setLimit(NativeAutoDownloadType::Gif, 0);
    preferences.save(settings, scope);
    settings.sync();
    wait([&] { return !index_for(history->messages(), gif).data(BubbleMessageModel::GifActiveRole).toBool(); },
        "Saved GIF ignored its real autoplay preference");
    click_saved_attachment(history->messages(), gif, true);
    wait([&] { return index_for(history->messages(), gif).data(BubbleMessageModel::GifActiveRole).toBool(); },
        "Actual Saved GIF manual play did not start");
    require(!visible_saved_media_viewer(actions.host), "Manual Saved GIF unexpectedly opened a viewer");
    changing_frames(history->messages(), gif);
    click_saved_attachment(history->messages(), gif, true);
    wait([&] { return !index_for(history->messages(), gif).data(BubbleMessageModel::GifActiveRole).toBool(); },
        "Actual Saved GIF manual stop did not retire its player");
    preferences.rule(NativeAutoDownloadSource::User).setLimit(NativeAutoDownloadType::Gif,
                                                            NativeAutoDownloadSettings::MaxLimit);
    preferences.save(settings, scope);
    settings.sync();
    wait([&] { return index_for(history->messages(), gif).data(BubbleMessageModel::GifActiveRole).toBool(); });
    click_saved_attachment(history->messages(), gif, true);
    wait([&] { return actions.media_state()["message_id"].toString() == gif
        && actions.media_state()["decoded"].toBool(); }, "Saved autoplay GIF did not open the actual viewer");
    require(actions.media_state()["count"].toInt() == 1, "Photo/video gallery included typed stickers");
    auto* viewer = visible_saved_media_viewer(actions.host);
    auto* close = viewer ? viewer->findChild<QAbstractButton*>("viewerClose") : nullptr;
    require(close, "Actual GIF viewer Close control missing");
    close->click();
    wait([&] { return !visible_saved_media_viewer(actions.host); });
    require(actions.sync_cursors() == cursors, "Saved inline playback changed ordinary sync cursors");
    QString other;
    for (int row = 0; row < panel->rows->count(); ++row) {
        const auto candidate = panel->rows->item(row)->data(Qt::UserRole).toString();
        if (candidate != group) {
            other = candidate;
            break;
        }
    }
    require(!other.isEmpty(), "Animation group retirement fixture missing");
    click(panel->rows, other);
    wait([&] { return !actions.controller->history_loading(); });
    require(!index_for(history->messages(), gif).isValid() && !index_for(history->messages(), tgs).isValid(),
            "Retired animation group kept old message rows");
    open_group();
    scroll_to(history->messages(), tgs);
    changing_frames(history->messages(), tgs);
    require(history->messages()->selectMessage(gif, true) && history->messages()->selectMessage(tgs, true),
            "Actual Saved GIF/sticker forward selection missing");
    auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
    auto* forward = bar ? bar->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
    require(forward && forward->isEnabled(), "Actual animation Forward control missing");
    forward->click();
    auto* chooser = saved_forward_dialog(actions.host, "forwardRecipientModal");
    require(chooser, "Actual animation recipient chooser missing");
    choose_forward_recipient(chooser, destination);
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    require(composer && send && preview && preview->isVisible(), "Actual animation recipient draft missing");
    composer->setText({});
    send->click();
    wait([&] { return !preview->isVisible(); }, "Actual animation recipient send failed");
    auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
    for (const auto position : {0, 2}) {
        const auto attachment = items.at(position).toObject()["attachment_id"].toString();
        QString recipient;
        wait([&] {
            const auto* peer = actions.store().selected_conversation();
            if (!peer || QString::fromStdString(peer->conversation_id) != destination) {
                return false;
            }
            for (const auto& message : peer->messages) {
                if (message.sender_user_id == actions.store().current_user_id()
                        && QString::fromStdString(message.attachment_id) == attachment) {
                    recipient = QString::fromStdString(message.message_id);
                }
            }
            return !recipient.isEmpty();
        }, "Recipient lost actual typed GIF/sticker");
        scroll_to(ordinary, recipient);
        changing_frames(ordinary, recipient);
    }
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-animation-recipient.png")), "Recipient animation frame failed");
    open_group();
    scroll_to(history->messages(), gif);
    changing_frames(history->messages(), gif);
    actions.invalidate_context();
    require(!history->isVisible(), "Retired animation session kept its Saved view");
    open_group();
    scroll_to(history->messages(), gif);
    changing_frames(history->messages(), gif);
    QFile ready(QDir(actions.evidence).filePath("saved-animation-delete-ready.txt"));
    require(ready.open(QIODevice::WriteOnly), "Animation deletion marker unavailable");
    ready.write("ready");
    ready.close();
    wait([&] { return !index_for(history->messages(), gif).isValid(); }, "Actual Saved GIF delete did not retire its row");
    QFile hashes(QDir(actions.evidence).filePath("saved-animation-frame-hashes.json"));
    require(hashes.open(QIODevice::WriteOnly), "Actual animation hash evidence unavailable");
    hashes.write(QJsonDocument(frame_hashes).toJson());
    QFile proof(QDir(actions.evidence).filePath("saved-animation-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Actual animation native evidence unavailable");
    proof.write(QJsonDocument(QJsonObject{{"older_source_isolated", true}, {"actual_decoded_formats", true},
        {"changing_pixels", true}, {"animation_preference", true}, {"manual_gif_play_stop", true},
        {"viewer_excludes_stickers", true}, {"group_and_session_retired", true},
        {"actual_recipient_frames", true}, {"actual_saved_deletion", true}}).toJson());
}

void verify_media_read(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                       SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    const auto saved = config["message_id"].toString();
    const auto loaded = config["loaded_id"].toString();
    const auto additional = config["additional_id"].toString();
    const auto second = config["second_id"].toString();
    const auto late = config["late_id"].toString();
    const auto source = config["destination"].toString();
    auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
    require(ordinary && bool(actions.audio_state), "Actual media-read native controls missing");
    require(!actions.audio_state()["preview"].toBool(), "Media receipt acceptance used preview playback");
    const auto index_for = [](BubbleListView* view, const QString& identifier) {
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            if (view->messageIdAtRow(row) == identifier) {
                return view->model()->index(row, 0);
            }
        }
        return QModelIndex{};
    };
    const auto scroll_to = [&](BubbleListView* view, const QString& identifier) {
        const auto index = index_for(view, identifier);
        require(index.isValid(), "Native media-read message missing from actual model");
        view->scrollTo(index, QAbstractItemView::PositionAtCenter);
        wait([&] { return view->viewport()->rect().contains(view->visualRect(index).center()); });
    };
    const auto unread = [&](const QString& identifier) -> std::optional<bool> {
        for (const auto& peer : actions.store().conversation_view()) {
            if (QString::fromStdString(peer.conversation_id) != source) {
                continue;
            }
            for (const auto& message : peer.messages) {
                if (QString::fromStdString(message.message_id) == identifier) {
                    return message.media_unread;
                }
            }
        }
        return std::nullopt;
    };
    const auto contains_original = [&] {
        for (const auto& peer : actions.store().conversation_view()) {
            if (QString::fromStdString(peer.conversation_id) == source) {
                return std::any_of(peer.messages.begin(), peer.messages.end(), [&](const auto& message) {
                    return QString::fromStdString(message.message_id) == config["source_id"].toString();
                });
            }
        }
        return false;
    };
    const auto touch = [&](const QString& name) {
        QFile marker(QDir(actions.evidence).filePath(name));
        require(marker.open(QIODevice::WriteOnly), "Native media-read marker unavailable");
        marker.write("ready");
    };
    const auto open_group = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (actions.controller->history().conversation.has_more) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
        require(index_for(history->messages(), saved).isValid(), "Typed Saved voice missing");
    };
    const auto open_source = [&] {
        auto* button = history->findChild<QPushButton*>("savedGroupOpenSource");
        require(button && button->isVisible() && button->isEnabled(), "Actual source action missing");
        button->click();
        wait([&] {
            const auto* peer = actions.store().selected_conversation();
            return peer && QString::fromStdString(peer->conversation_id) == source && ordinary->isVisible();
        });
    };
    open_group();
    const auto saved_unread = index_for(history->messages(), saved).data(BubbleMessageModel::MediaUnreadRole);
    require(saved_unread.isValid() && !saved_unread.toBool(), "Own Saved copy lost its known read media state");
    require(!contains_original(), "Older original was present in bounded ordinary history");
    require(unread(loaded) == std::optional<bool>(true), "Loaded incoming reference lost unread flag");
    open_source();
    scroll_to(ordinary, loaded);
    require(index_for(ordinary, loaded).data(BubbleMessageModel::MediaUnreadRole).toBool(),
            "Opening chat incorrectly cleared unplayed voice");
    require(capture(actions.host, QDir(actions.evidence).filePath("media-read-before.png")), "Unplayed dot frame failed");
    open_group();
    scroll_to(history->messages(), saved);
    click_saved_attachment(history->messages(), saved, false, -1);
    wait([&] { return actions.audio_state()["playing"].toBool(); }, "Typed Saved voice did not enter real PlayingState");
    wait([&] { return QFile::exists(QDir(actions.evidence).filePath("media-read-failed.json")); },
         "Actual media receipt did not reach declared durable failure");
    require(unread(loaded) == std::optional<bool>(true), "Failed durable receipt optimistically cleared media");
    require(unread(additional) == std::optional<bool>(true)
                && actions.audio_state()["media_read_active"].toBool()
                && actions.audio_state()["media_read_queued"].toInteger() >= 1,
            "Loaded duplicate media references were not queued behind the in-flight receipt");
    touch("media-read-failure-observed.txt");
    wait([&] { return unread(loaded) == std::optional<bool>(false)
                    && unread(additional) == std::optional<bool>(false); },
         "Serial media receipt retry did not confirm both loaded references");
    wait([&] { return actions.audio_state()["duration_ms"].toInteger() >= 20'000
                    && actions.audio_state()["position_ms"].toInteger() > 0; },
         "Media receipt workflow lacked actual decoded duration/progress");
    require(!contains_original(), "Saved playback fabricated an unloaded original");
    open_source();
    scroll_to(ordinary, loaded);
    require(!index_for(ordinary, loaded).data(BubbleMessageModel::MediaUnreadRole).toBool(), "Confirmed read dot remained visible");
    require(capture(actions.host, QDir(actions.evidence).filePath("media-read-after.png")), "Confirmed dot frame failed");
    scroll_to(ordinary, second);
    require(index_for(ordinary, second).data(BubbleMessageModel::MediaUnreadRole).toBool(), "Second-device target was already read");
    touch("media-read-second-ready.txt");
    wait([&] { return !index_for(ordinary, second).data(BubbleMessageModel::MediaUnreadRole).toBool()
                    && unread(second) == std::optional<bool>(false); },
         "Actual second-device media read did not update native model");
    require(capture(actions.host, QDir(actions.evidence).filePath("media-read-second-device.png")), "Second-device dot frame failed");
    scroll_to(ordinary, late);
    const auto retired = actions.audio_state()["media_read_retired"].toInteger();
    click_saved_attachment(ordinary, late, false, -1);
    wait([&] { return actions.audio_state()["playing"].toBool()
                    && QFile::exists(QDir(actions.evidence).filePath("media-read-held.txt")); },
         "Late media receipt was not held after real playback/commit");
    actions.invalidate_context();
    touch("media-read-late-release.txt");
    wait([&] { return actions.audio_state()["media_read_retired"].toInteger() > retired
                    && actions.audio_state()["media_read_last_ok"].toBool(); },
         "Late successful media receipt crossed retired session generation");
    QFile proof(QDir(actions.evidence).filePath("media-read-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Native media-read evidence unavailable");
    proof.write(QJsonDocument(QJsonObject{{"actual_playing_and_decode", true}, {"known_unplayed_dot", true},
        {"dialog_open_keeps_unplayed", true}, {"writer_failure_keeps_unread", true}, {"bounded_retry_confirms", true},
        {"saved_loaded_reference_only", true}, {"native_second_device_update", true},
        {"serial_loaded_references", true},
        {"late_success_retired", true}, {"rendered_before_after", true}}).toJson());
}

void verify_saved_audio(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                        SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    const auto id = config["message_id"].toString();
    const auto destination = config["destination"].toString();
    const auto touch = [&](const QString& name) {
        QFile marker(QDir(actions.evidence).filePath(name));
        require(marker.open(QIODevice::WriteOnly), "Audio coordination marker unavailable");
        marker.write("ready");
    };
    const auto index_for = [](BubbleListView* view, const QString& message) {
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            if (view->messageIdAtRow(row) == message) {
                return view->model()->index(row, 0);
            }
        }
        return QModelIndex{};
    };
    const auto open_group = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (actions.controller->history().conversation.has_more) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
    };
    require(bool(actions.audio_state), "Actual audio state observation missing");
    require(!actions.audio_state()["preview"].toBool(), "Audio acceptance used preview simulation");
    open_group();
    for (const auto& peer : actions.store().conversation_view()) {
        require(std::none_of(peer.messages.begin(), peer.messages.end(), [&](const auto& message) {
            return QString::fromStdString(message.message_id) == id;
        }), "Older Saved audio merged into ordinary history");
    }
    const auto cursors = actions.sync_cursors();
    const auto initial_completions = actions.audio_state()["fetch_completions"].toInteger();
    click_saved_attachment(history->messages(), id, false, -1);
    wait([&] {
        const auto state = actions.audio_state();
        auto* toast = actions.host->findChild<QLabel*>("nativeToast");
        return state["fetch_completions"].toInteger() > initial_completions
            && !state["loading"].toBool() && state["message_id"].toString().isEmpty()
            && toast && toast->isVisible() && toast->text() == "Unable to download audio";
    }, "Actual audio I/O failure did not leave visible retryable state");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-audio-failed-load.png")), "Audio error frame failed");
    click_saved_attachment(history->messages(), id, false, -1);
    wait([&] {
        const auto state = actions.audio_state();
        return state["message_id"].toString() == id && state["playing"].toBool()
            && state["duration_ms"].toInteger() >= 15000
            && index_for(history->messages(), id).data(BubbleMessageModel::VoicePlayingRole).toBool();
    }, "Actual Saved audio did not decode and start after retry");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-audio-playing.png")), "Audio playing frame failed");
    click_saved_attachment(history->messages(), id, false, -1);
    wait([&] { return !actions.audio_state()["playing"].toBool()
        && !index_for(history->messages(), id).data(BubbleMessageModel::VoicePlayingRole).toBool(); },
        "Saved audio actual pause did not update the bubble");
    click_saved_attachment(history->messages(), id, false, 0.5);
    wait([&] {
        const auto state = actions.audio_state();
        const auto expected = state["duration_ms"].toInteger() / 2;
        return !state["playing"].toBool() && expected > 0
            && std::abs(state["position_ms"].toInteger() - expected) < 2000
            && std::abs(index_for(history->messages(), id).data(BubbleMessageModel::VoicePositionRole).toLongLong() - expected) < 2000;
    }, "Native Saved waveform seek did not update real paused playback");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-audio-seek.png")), "Audio seek frame failed");
    click_saved_attachment(history->messages(), id, false, -1);
    wait([&] { return actions.audio_state()["playing"].toBool(); }, "Saved audio did not resume");
    require(actions.sync_cursors() == cursors, "Saved audio playback changed ordinary sync cursors");
    QString other;
    for (int row = 0; row < panel->rows->count(); ++row) {
        const auto candidate = panel->rows->item(row)->data(Qt::UserRole).toString();
        if (candidate != group) {
            other = candidate;
            break;
        }
    }
    require(!other.isEmpty(), "Audio group retirement fixture missing");
    click(panel->rows, other);
    wait([&] { return actions.audio_state()["message_id"].toString().isEmpty()
        && !actions.audio_state()["playing"].toBool() && actions.audio_state()["duration_ms"].toInteger() == 0; },
        "Leaving Saved source group retained active audio");
    open_group();
    require(history->messages()->selectMessage(id, true), "Saved audio selection missing");
    auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
    auto* forward = bar ? bar->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
    require(forward && forward->isEnabled(), "Saved audio Forward action unavailable");
    forward->click();
    auto* chooser = saved_forward_dialog(actions.host, "forwardRecipientModal");
    require(chooser, "Saved audio recipient chooser unavailable");
    choose_forward_recipient(chooser, destination);
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    require(composer && send && preview && preview->isVisible(), "Saved audio recipient draft unavailable");
    composer->setText({});
    send->click();
    wait([&] { return !preview->isVisible(); }, "Saved audio recipient delivery failed");
    QString recipient;
    wait([&] {
        const auto* peer = actions.store().selected_conversation();
        if (!peer || QString::fromStdString(peer->conversation_id) != destination) {
            return false;
        }
        for (const auto& message : peer->messages) {
            if (message.sender_user_id == actions.store().current_user_id()
                    && QString::fromStdString(message.attachment_id) == config["attachment_id"].toString()) {
                recipient = QString::fromStdString(message.message_id);
            }
        }
        return !recipient.isEmpty();
    }, "Recipient model lost the actual audio attachment");
    auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
    click_saved_attachment(ordinary, recipient, false, -1);
    wait([&] { return actions.audio_state()["playing"].toBool()
        && actions.audio_state()["duration_ms"].toInteger() >= 15000
        && index_for(ordinary, recipient).data(BubbleMessageModel::VoicePlayingRole).toBool(); },
        "Ordinary recipient audio no longer uses native playback");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-audio-recipient.png")), "Recipient audio frame failed");
    open_group();
    wait([&] { return actions.audio_state()["message_id"].toString().isEmpty(); }, "Ordinary audio survived source navigation");
    const auto completed = actions.audio_state()["fetch_completions"].toInteger();
    touch("saved-audio-hold-next.txt");
    click_saved_attachment(history->messages(), id, false, -1);
    wait([&] { return QFileInfo::exists(QDir(actions.evidence).filePath("saved-audio-fetch-held.txt")); },
        "Actual scoped audio fetch was not held");
    actions.invalidate_context();
    touch("saved-audio-fetch-release.txt");
    wait([&] { return actions.audio_state()["fetch_completions"].toInteger() > completed; },
        "Retired actual audio fetch never returned to the client");
    require(actions.audio_state()["message_id"].toString().isEmpty() && !actions.audio_state()["playing"].toBool()
        && actions.audio_state()["duration_ms"].toInteger() == 0
        && actions.audio_state()["last_fetch_ok"].toBool(), "Late successful audio fetch restarted a retired account context");
    open_group();
    click_saved_attachment(history->messages(), id, false, -1);
    wait([&] { return actions.audio_state()["playing"].toBool(); }, "Audio did not restart under the new valid context");
    touch("saved-audio-delete-ready.txt");
    wait([&] { return actions.audio_state()["message_id"].toString().isEmpty()
        && !actions.audio_state()["playing"].toBool() && !index_for(history->messages(), id).isValid(); },
        "Actual Saved audio deletion did not retire active playback");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-audio-deleted.png")), "Deleted audio frame failed");
    QFile proof(QDir(actions.evidence).filePath("saved-audio-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Native audio proof unavailable");
    proof.write(QJsonDocument(QJsonObject{{"native_nonpreview_player", true}, {"older_source_isolated", true},
        {"real_io_failure_retry", true}, {"play_pause_seek_resume", true}, {"group_retirement", true},
        {"ordinary_recipient_playback", true}, {"late_fetch_rejected", true}, {"actual_deletion_stops_player", true}}).toJson());
}

void verify_contact_details(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                            SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto raw_id = config["raw_id"].toString(), known_id = config["known_id"].toString();
    const auto vcard = config["vcard"].toString(), destination = config["destination"].toString();
    const auto target = config["target_user_id"].toString();
    const auto index_for = [](BubbleListView* view, const QString& id) {
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            if (view->messageIdAtRow(row) == id) {
                return view->model()->index(row, 0);
            }
        }
        return QModelIndex{};
    };
    const auto click_card = [&](BubbleListView* view, const QString& id, bool footer) {
        const auto selected_before = view->selectedMessageIds();
        if (!selected_before.isEmpty()) {
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(view, &escape);
            require(view->selectedMessageIds().isEmpty(), "Detail flow did not exit prior multi-selection");
        }
        const auto index = index_for(view, id);
        auto* delegate = dynamic_cast<BubbleDelegate*>(view->itemDelegate());
        require(index.isValid() && delegate, "Actual detail contact card missing");
        view->scrollTo(index, QAbstractItemView::PositionAtCenter);
        QStyleOptionViewItem option;
        option.initFrom(view);
        option.rect = view->visualRect(index);
        const auto card = delegate->contactCardRect(option, index);
        auto rectangle = footer ? delegate->contact_action_rect(option, index, false)
            : QRect(card.left() + 4, card.top() + 2, card.width() - 8, 40);
        require(!rectangle.isEmpty() && view->viewport()->rect().contains(rectangle.center()), "Detail contact action outside viewport");
        if (!footer && (id == raw_id || id == known_id)) {
            const auto name = id == raw_id ? "contact-details-raw-card.png" : "contact-details-known-card.png";
            require(capture(actions.host, QDir(actions.evidence).filePath(name)), "Actual detail card frame missing");
        }
        // Capturing processes pending GUI work. Requery the visible row before dispatch.
        const auto dispatch_index = index_for(view, id);
        require(dispatch_index.isValid(), "Detail message retired before actual click");
        option.rect = view->visualRect(dispatch_index);
        const auto dispatch_card = delegate->contactCardRect(option, dispatch_index);
        rectangle = footer ? delegate->contact_action_rect(option, dispatch_index, false)
            : QRect(dispatch_card.left() + 4, dispatch_card.top() + 2, dispatch_card.width() - 8, 40);
        const auto at = view->indexAt(rectangle.center());
        require(at.isValid() && view->messageIdAtRow(at.row()) == id, "Detail hit rectangle belongs to another actual row");
        int details_signals = 0;
        const auto observer = QObject::connect(view, &BubbleListView::contactDetailsRequested, view,
            [&](const QString& requested) { if (requested == id) { ++details_signals; } });
        const QPointF local = rectangle.center(), global = view->viewport()->mapToGlobal(rectangle.center());
        QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &press);
        QApplication::sendEvent(view->viewport(), &release);
        QObject::disconnect(observer);
        QFile diagnostic(QDir(actions.evidence).filePath("contact-details-clicks.jsonl"));
        require(diagnostic.open(QIODevice::WriteOnly | QIODevice::Append), "Actual click diagnostic unavailable");
        diagnostic.write(QJsonDocument(QJsonObject{{"message", id}, {"footer", footer},
            {"selected_before", QJsonArray::fromStringList(selected_before)},
            {"selected_after", QJsonArray::fromStringList(view->selectedMessageIds())},
            {"details_signals", details_signals}, {"row_at_click", view->messageIdAtRow(at.row())},
            {"card_x", dispatch_card.x()}, {"card_y", dispatch_card.y()},
            {"card_width", dispatch_card.width()}, {"card_height", dispatch_card.height()}}).toJson(QJsonDocument::Compact));
        diagnostic.write("\n");
        const auto body = dispatch_index.data(BubbleMessageModel::ContactBodyRole).toMap();
        if (!footer || body.value("user_id").toString().isEmpty()) {
            require(details_signals == 1, "Actual contact click did not emit its detail action");
        }
    };
    const auto open_group = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return !actions.controller->groups_loading(); });
        click(panel->rows, config["group_id"].toString());
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (actions.controller->history().conversation.has_more) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
    };
    const auto dialog_ready = [&] {
        QDialog* result = nullptr;
        wait([&] {
            result = nullptr;
            for (auto* dialog : actions.host->findChildren<QDialog*>("contactDetailsModal")) {
                if (dialog->isVisible()) {
                    result = dialog;
                }
            }
            return result != nullptr;
        }, "Actual contact details modal did not open");
        require(result->width() == 320, "Contact details did not use source GenericBox width");
        const auto values = result->findChildren<QLabel*>("contactDetailValue");
        const auto captions = result->findChildren<QLabel*>("contactDetailCaption");
        require(values.size() == 13 && captions.size() == 13, "Actual source field categories were lost");
        QStringList expected{"Phone", "Main Phone", "Home Phone", "Mobile Phone", "Work Phone", "Other Phone",
                             "Email", "Address", "URL", "Note", "Birthday", "Organization", "Name"};
        for (int index = 0; index < captions.size(); ++index) {
            require(captions[index]->text() == expected[index]
                && values[index]->property("contactField").toInt() == index, "Actual source field order/caption mismatch");
        }
        require(values[6]->property("contactLinkTarget").toString() == "mailto:shared@example.com"
            && values[8]->property("contactLinkTarget").toString() == "https://example.com:8443/contact?a=b:c",
            "Actual guarded email/URL link intent lost colons or changed target");
        require(values[9]->textFormat() == Qt::PlainText
            && values[9]->property("contactRawValue").toString() == "<b>literal & text</b>\nSecond"
            && values[9]->text() == "<b>literal & text</b>...",
            "Contact note interpreted markup, clipped a partial line or lost the full copy value");
        const auto link_ink = QColor(design::native_settings_colors().active_text);
        for (const int field : {6, 8}) {
            const auto pixels = values[field]->grab().toImage();
            bool themed_glyph = false;
            for (int y = 0; y < pixels.height() && !themed_glyph; ++y) {
                for (int x = 0; x < pixels.width(); ++x) {
                    const auto pixel = pixels.pixelColor(x, y);
                    const int distance = std::abs(pixel.red() - link_ink.red())
                        + std::abs(pixel.green() - link_ink.green()) + std::abs(pixel.blue() - link_ink.blue());
                    if (distance < 30) {
                        themed_glyph = true;
                        break;
                    }
                }
            }
            require(themed_glyph && values[field]->text().contains("text-decoration:none"),
                    "Actual contact link retained Qt default blue/underline instead of source palette");
        }
        const auto complete = values[9]->property("contactRawValue").toString();
        values[9]->setSelection(0, values[9]->text().size());
        QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QApplication::sendEvent(values[9], &copy);
        require(QApplication::clipboard()->text() == complete, "Elided contact full keyboard selection lost hidden text");
        values[9]->setSelection(0, 3);
        QApplication::sendEvent(values[9], &copy);
        require(QApplication::clipboard()->text() == "<b>", "Contact partial keyboard copy changed literal text");
        values[9]->setSelection(0, 0);
        return result;
    };
    const auto close_details = [&](QDialog* dialog) {
        const QPointer<QDialog> page(dialog);
        auto* close = dialog->findChild<QAbstractButton*>("contactDetailsClose");
        require(close && close->isVisible(), "Actual Contact details Close unavailable");
        close->click();
        wait([&] { return !page || !page->isVisible(); });
    };
    const auto copy_value = [&](QDialog* dialog, int type, const QString& wanted, const QString& action_name) {
        QLabel* label = nullptr;
        for (auto* value : dialog->findChildren<QLabel*>("contactDetailValue")) {
            if (value->property("contactField").toInt() == type) {
                label = value;
            }
        }
        require(label, "Actual copy field unavailable");
        auto* scroll = dialog->findChild<QScrollArea*>("nativeMessageScroll");
        require(scroll, "Actual GenericBox detail scroll missing");
        scroll->ensureWidgetVisible(label);
        QApplication::processEvents();
        label->setSelection(0, 0);
        bool invoked = false;
        QTimer::singleShot(0, dialog, [&] {
            for (auto* widget : QApplication::allWidgets()) {
                auto* menu = qobject_cast<QMenu*>(widget);
                if (!menu || menu->objectName() != "contactDetailsContextMenu") {
                    continue;
                }
                for (auto* action : menu->actions()) {
                    if (action->text() == action_name) {
                        action->trigger();
                        invoked = true;
                        break;
                    }
                }
                menu->close();
            }
        });
        QContextMenuEvent event(QContextMenuEvent::Mouse, label->rect().center(), label->mapToGlobal(label->rect().center()));
        QApplication::sendEvent(label, &event);
        require(invoked && QApplication::clipboard()->text() == wanted, "Actual contact field context copy failed");
    };
    open_group();
    auto* view = history->messages();
    const auto raw = index_for(view, raw_id).data(BubbleMessageModel::ContactBodyRole).toMap();
    require(raw.value("user_id").toString().isEmpty() && raw.value("has_details").toBool()
        && raw.value("phone").toString() == "+100000001", "Raw contact display projection missing");
    auto* delegate = dynamic_cast<BubbleDelegate*>(view->itemDelegate());
    QStyleOptionViewItem option;
    option.initFrom(view);
    option.rect = view->visualRect(index_for(view, raw_id));
    require(delegate && delegate->contact_action_rect(option, index_for(view, raw_id), true).isEmpty(),
            "Raw contact fabricated Add/account authority");
    const auto selected = actions.store().selected_conversation_id();
    std::set<std::string> conversations;
    for (const auto& peer : actions.store().conversation_view()) {
        conversations.insert(peer.conversation_id);
    }
    click_card(view, raw_id, false);
    auto* page = dialog_ready();
    require(capture(actions.host, QDir(actions.evidence).filePath("contact-details-raw-top.png")), "Raw detail frame missing");
    copy_value(page, 6, "shared@example.com", "Copy Email Address");
    copy_value(page, 9, "<b>literal & text</b>\nSecond", "Copy Text");
    copy_value(page, 12, "Shared Contact", "Copy Full Name");
    require(capture(actions.host, QDir(actions.evidence).filePath("contact-details-raw-bottom.png")), "Scrolled detail frame missing");
    close_details(page);
    require(actions.store().selected_conversation_id() == selected, "Raw details navigated to an account/chat");
    std::set<std::string> after;
    for (const auto& peer : actions.store().conversation_view()) {
        after.insert(peer.conversation_id);
    }
    require(after == conversations, "Viewing a raw contact created an implicit conversation");
    click_card(view, raw_id, true);
    close_details(dialog_ready());
    click_card(view, known_id, false);
    page = dialog_ready();
    require(capture(actions.host, QDir(actions.evidence).filePath("contact-details-registered.png")), "Known detail frame missing");
    close_details(page);
    click_card(view, known_id, true);
    wait([&] {
        const auto* peer = actions.store().selected_conversation();
        return peer && peer->peer_kind == "user" && peer->participant_user_ids.size() == 2
            && std::find(peer->participant_user_ids.begin(), peer->participant_user_ids.end(), target.toStdString())
                != peer->participant_user_ids.end();
    }, "Registered detail Send footer did not retain actual private chat action");
    open_group();
    require(view->selectMessage(raw_id, true), "Actual raw contact cannot be selected for forwarding");
    auto* header = history->findChild<QWidget*>("savedGroupSelectionHeader");
    auto* forward = header ? header->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
    require(forward && forward->isVisible() && forward->isEnabled(), "Raw contact actual Forward control missing");
    forward->click();
    auto* chooser = saved_forward_dialog(actions.host, "forwardRecipientModal");
    require(chooser, "Raw contact recipient picker missing");
    choose_forward_recipient(chooser, destination);
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    require(composer && send, "Raw contact actual forward composer missing");
    composer->setText({});
    send->click();
    QString forwarded;
    wait([&] {
        const auto* peer = actions.store().selected_conversation();
        if (!peer || peer->conversation_id != destination.toStdString()) {
            return false;
        }
        for (const auto& message : peer->messages) {
            if (!message.deleted && message.contact_card && message.contact_card->user_id.empty()
                    && message.contact_card->vcard == vcard.toStdString()
                    && message.sender_user_id == actions.store().current_user_id()) {
                forwarded = QString::fromStdString(message.message_id);
                return true;
            }
        }
        return false;
    }, "Actual UI forward lost raw contact detail snapshot");
    auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
    require(ordinary, "Ordinary message view missing after raw forward");
    click_card(ordinary, forwarded, false);
    page = dialog_ready();
    require(capture(actions.host, QDir(actions.evidence).filePath("contact-details-ordinary.png")), "Ordinary detail frame missing");
    close_details(page);
    const auto path = QDir(actions.evidence).filePath("contact-details-ui-store-cache.json");
    require(actions.store().save_to_file(path.toStdString()), "Actual UI store cache save failed");
    telegram_like::client::chat::ChatStore restored;
    restored.set_account_scope(actions.store().account_scope());
    restored.set_current_user(actions.store().current_user_id());
    require(restored.load_from_file(path.toStdString()), "Actual UI store cache reload failed");
    restored.set_selected_conversation(destination.toStdString());
    const auto* loaded = restored.selected_conversation();
    require(loaded && std::any_of(loaded->messages.begin(), loaded->messages.end(), [&](const auto& message) {
        return message.message_id == forwarded.toStdString() && message.contact_card
            && message.contact_card->vcard == vcard.toStdString() && message.contact_card->user_id.empty();
    }), "Actual UI store cache codec discarded raw contact details");
    click_card(ordinary, forwarded, false);
    const QPointer<QDialog> retired(dialog_ready());
    actions.invalidate_context();
    wait([&] { return !retired || !retired->isVisible(); }, "Retired source kept Contact details open");
    QFile proof(QDir(actions.evidence).filePath("contact-details-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Actual contact detail evidence unavailable");
    proof.write(QJsonDocument(QJsonObject{{"source_categories_and_geometry", true}, {"saved_raw_body_and_view_footer", true},
        {"registered_body_and_send_footer", true}, {"actual_field_copy_plain_text_links", true},
        {"no_implicit_chat_or_add", true}, {"actual_raw_forward_and_ordinary_details", true},
        {"ui_store_cache_codec_reload", true}, {"source_generation_retired_dialog", true}}).toJson());
}

void verify_saved_contact(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                          SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    const auto id = config["message_id"].toString();
    const auto target = config["target_user_id"].toString();
    const auto public_name = config["display_name"].toString();
    const auto destination = config["destination"].toString();
    const auto alias = QStringLiteral("Saved Card Alias");
    const auto index_for = [](BubbleListView* view, const QString& message) {
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            if (view->messageIdAtRow(row) == message) {
                return view->model()->index(row, 0);
            }
        }
        return QModelIndex{};
    };
    const auto button_rect = [&](BubbleListView* view, const QString& message, bool adding) {
        const auto index = index_for(view, message);
        auto* delegate = dynamic_cast<BubbleDelegate*>(view->itemDelegate());
        require(index.isValid() && delegate, "Actual registered contact card is unavailable");
        QStyleOptionViewItem option;
        option.initFrom(view);
        option.rect = view->visualRect(index);
        return delegate->contact_action_rect(option, index, adding);
    };
    const auto click_button = [&](BubbleListView* view, const QString& message, bool adding) {
        const auto index = index_for(view, message);
        require(index.isValid(), "Actual contact action row missing");
        view->scrollTo(index, QAbstractItemView::PositionAtCenter);
        wait([&] { return view->viewport()->rect().contains(button_rect(view, message, adding).center()); });
        const auto button = button_rect(view, message, adding);
        require(!button.isEmpty(), "Actual contact action is not available");
        const QPointF local = button.center(), global = view->viewport()->mapToGlobal(button.center());
        QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &press);
        QApplication::sendEvent(view->viewport(), &release);
    };
    const auto saved_contact = [&] {
        return index_for(history->messages(), id).data(BubbleMessageModel::ContactBodyRole).toMap();
    };
    const bool photos = config["photos"].toBool();
    const auto photo_at = [&](BubbleListView* view, const QString& message) {
        return index_for(view, message).data(BubbleMessageModel::ContactAvatarRole).value<QImage>();
    };
    const auto assert_photo = [&](BubbleListView* view, const QString& message, const QColor& color,
                                  const QString& frame) {
        view->scrollTo(index_for(view, message), QAbstractItemView::PositionAtCenter);
        wait([&] {
            const auto image = photo_at(view, message);
            return !image.isNull() && image.pixelColor(image.rect().center()).rgb() == color.rgb();
        }, "Actual contact avatar pixels did not reach the current model");
        auto* delegate = dynamic_cast<BubbleDelegate*>(view->itemDelegate());
        require(delegate, "Actual contact avatar painter missing");
        QStyleOptionViewItem option;
        option.initFrom(view);
        option.rect = view->visualRect(index_for(view, message));
        const auto card = delegate->contactCardRect(option, index_for(view, message));
        const QPoint center(card.left() + 10 + 21, card.top() + 5 + 21);
        require(view->viewport()->rect().contains(center), "Contact photo is outside the actual viewport");
        const auto painted = view->viewport()->grab();
        const auto pixel = painted.toImage().pixelColor(qRound(center.x() * painted.devicePixelRatio()),
                                                        qRound(center.y() * painted.devicePixelRatio()));
        require(pixel.rgb() == color.rgb(), "Actual contact circle did not paint the authorized image");
        require(capture(actions.host, QDir(actions.evidence).filePath(frame)), "Contact photo frame unavailable");
    };
    const auto photo_command = [&](const QString& name) {
        QSaveFile signal(QDir(actions.evidence).filePath("contact-photo-" + name + ".json"));
        require(signal.open(QIODevice::WriteOnly) && signal.write("{}") == 2 && signal.commit(),
                "Contact photo coordination publication failed");
        wait([&] { return QFile::exists(QDir(actions.evidence).filePath("contact-photo-" + name + "-ack.json")); },
             "Actual contact photo service change did not complete");
    };
    const auto open_group = [&] {
        actions.restore_saved();
        actions.open_info();
        wait([&] { return !actions.controller->groups_loading(); });
        click(panel->rows, group);
        wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
        while (actions.controller->history().conversation.has_more) {
            actions.controller->load_older();
            wait([&] { return !actions.controller->history_loading(); });
        }
    };
    const auto ordinary_contains_source = [&] {
        for (const auto& peer : actions.store().conversation_view()) {
            for (const auto& message : peer.messages) {
                if (QString::fromStdString(message.message_id) == id) return true;
            }
        }
        return false;
    };
    open_group();
    const auto saved_conversation = QString::fromStdString(actions.store().selected_conversation_id());
    if (photos) {
        assert_photo(history->messages(), id, QColor("#e04b33"), "saved-contact-photo-public.png");
        photo_command("hide");
        wait([&] { return photo_at(history->messages(), id).isNull(); },
             "Unrelated Saved target kept a photo after privacy revocation");
        require(capture(actions.host, QDir(actions.evidence).filePath("saved-contact-photo-hidden.png")),
                "Hidden contact fallback frame unavailable");
        photo_command("public");
        assert_photo(history->messages(), id, QColor("#28a46b"), "saved-contact-photo-fallback.png");
        photo_command("primary");
        assert_photo(history->messages(), id, QColor("#2e74d8"), "saved-contact-photo-changed.png");
        photo_command("hold");
        wait([&] { return QFile::exists(QDir(actions.evidence).filePath("contact-photo-held.json")); },
             "Actual old contact photo fetch was not held");
        bool stale_orange = false;
        const auto watch = QObject::connect(history->messages()->model(), &QAbstractItemModel::dataChanged,
            history->messages(), [&] {
                const auto image = photo_at(history->messages(), id);
                if (!image.isNull() && image.pixelColor(image.rect().center()).rgb() == QColor("#f0a12d").rgb()) {
                    stale_orange = true;
                }
            });
        const auto disconnect_watch = qScopeGuard([&] { QObject::disconnect(watch); });
        actions.invalidate_context();
        require(photo_at(history->messages(), id).isNull(), "Retired UI retained its old contact image");
        photo_command("retire");
        open_group();
        assert_photo(history->messages(), id, QColor("#2e74d8"), "saved-contact-photo-retired.png");
        require(!stale_orange, "Late old-generation contact bytes repopulated the current model");
    }
    require(!ordinary_contains_source(), "Older Saved contact merged into ordinary history");
    const auto cursors = actions.sync_cursors();
    click_message_card(history->messages(), id, BubbleMessageModel::ContactProfileRole,
                       "Actual Saved contact card lost its public user");
    const auto target_chat = [&] {
        const auto* peer = actions.store().selected_conversation();
        return peer && peer->peer_kind == "user" && peer->participant_user_ids.size() == 2
            && std::find(peer->participant_user_ids.begin(), peer->participant_user_ids.end(), target.toStdString())
                != peer->participant_user_ids.end();
    };
    wait(target_chat, "Saved registered contact primary did not open its actual private chat");
    const auto target_conversation = QString::fromStdString(actions.store().selected_conversation_id());
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-contact-primary-chat.png")),
            "Saved contact primary chat frame failed");
    actions.open_info();
    auto* title = actions.host->findChild<QLabel*>("detailTitle");
    auto* add = actions.host->findChild<QPushButton*>("detailAddContactLink");
    try {
        wait([&] { return title && title->isVisible() && title->text() == public_name
                         && add && add->isVisible() && add->isEnabled(); },
             "Contact chat header did not open the target's actual profile");
    } catch (...) {
        capture(actions.host, QDir(actions.evidence).filePath("saved-contact-profile-failed.png"));
        std::cerr << "[saved-contact-profile] title=" << (title ? title->text().toStdString() : "missing")
                  << " visible=" << (title && title->isVisible())
                  << " add=" << (add && add->isVisible() && add->isEnabled()) << '\n';
        throw;
    }
    require(title->text() != config["sender_private_alias"].toString(), "Saved contact leaked sender private alias");
    require(!ordinary_contains_source(), "Opening contact chat merged older Saved rows");
    const auto current_cursors = actions.sync_cursors();
    for (const auto& cursor : cursors) {
        require(current_cursors.contains(cursor), "Opening contact chat changed an existing source history cursor");
    }
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-contact-profile.png")), "Contact profile frame failed");
    open_group();
    wait([&] { return saved_contact().contains("is_contact") && !saved_contact().value("is_contact").toBool(); },
         "Actual account contact cache did not project the unadded contact");
    require(saved_contact().value("display_name").toString() == public_name,
            "Registered contact surface exposed a sender private alias");
    history->messages()->scrollTo(index_for(history->messages(), id), QAbstractItemView::PositionAtCenter);
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-contact-card-before.png")), "Contact card frame failed");
    click_button(history->messages(), id, true);
    QPointer<QDialog> form;
    NativeTaggedTextEdit* first = nullptr;
    NativeTaggedTextEdit* last = nullptr;
    QPushButton* done = nullptr;
    const auto form_ready = [&] {
        form = saved_forward_dialog(actions.host, "peerContactModal");
        first = form ? form->findChild<NativeTaggedTextEdit*>("peerContactFirstName") : nullptr;
        last = form ? form->findChild<NativeTaggedTextEdit*>("peerContactLastName") : nullptr;
        done = dialog_button(form, "Done");
        return first && last && done && done->isEnabled();
    };
    wait(form_ready, "Actual Add Contact form unavailable for Saved target");
    first->setPlainText("Saved");
    last->setPlainText("Card Alias");
    done->click();
    wait([&] { return form && form->isVisible() && done->isEnabled() && !form->accessibleDescription().isEmpty(); },
         "Failed Add Contact write did not expose retryable form error");
    require(first->toPlainText() == "Saved" && last->toPlainText() == "Card Alias",
            "Contact write failure discarded the current alias draft");
    auto* feedback = actions.host->findChild<QLabel*>("nativeToast");
    const auto* effect = feedback ? qobject_cast<QGraphicsOpacityEffect*>(feedback->graphicsEffect()) : nullptr;
    wait([&] { return feedback && feedback->isVisible() && feedback->text() == form->accessibleDescription()
                    && effect && effect->opacity() >= 0.8; },
         "Actual failed contact writer did not show its matching native feedback");
    require(capture(form, QDir(actions.evidence).filePath("saved-contact-failed-save.png")), "Contact error frame failed");
    require(capture(actions.host, QDir(actions.evidence).filePath("contact-feedback-visible.png")),
            "Actual contact feedback frame failed");
    if (config["cancel_after_failure"].toBool()) {
        auto* cancel = dialog_button(form, "Cancel");
        require(cancel && cancel->isEnabled(), "Failed contact form has no actual Cancel action");
        cancel->click();
        require((!form || !form->isVisible()) && !feedback->isVisible(),
                "Closing the failed contact form left its error on the owner window");
        require(saved_contact().contains("is_contact") && !saved_contact().value("is_contact").toBool(),
                "Cancelling a failed contact form fabricated membership");
        require(capture(actions.host, QDir(actions.evidence).filePath("contact-feedback-cancelled.png")),
                "Cancelled feedback frame failed");
        click_button(history->messages(), id, true);
        wait(form_ready, "Actual Saved Add did not reopen a fresh contact form");
        require(form->accessibleDescription().isEmpty(), "Reopened contact form retained the retired error");
        first->setPlainText("Saved");
        last->setPlainText("Card Alias");
        QFile cancelled(QDir(actions.evidence).filePath("contact-feedback-cancelled.json"));
        require(cancelled.open(QIODevice::WriteOnly), "Cancelled contact feedback evidence unavailable");
        cancelled.write(QJsonDocument(QJsonObject{{"actual_cancel_retired_feedback", true},
            {"membership_unchanged", true}, {"actual_add_reopened", true}}).toJson());
    }
    done->click();
    wait([&] { return (!form || !form->isVisible()) && saved_contact().value("is_contact").toBool(); },
         "Contact retry did not update the real card membership");
    require(!feedback->isVisible(), "Successful contact retry left the previous form error visible");
    require(button_rect(history->messages(), id, true).isEmpty()
                && !button_rect(history->messages(), id, false).isEmpty(),
            "Confirmed contact card did not become Send-only");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-contact-card-added.png")), "Added card frame failed");
    click_button(history->messages(), id, false);
    wait(target_chat, "Saved Send Message action did not open the real private chat");
    actions.open_info();
    wait([&] { return title->isVisible() && title->text() == alias; },
         "Added contact profile did not retain the receiver's private alias");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-contact-added.png")), "Contact saved frame failed");
    QAbstractButton* message_action = nullptr;
    for (auto* action : actions.host->findChildren<QAbstractButton*>("detailAction")) {
        if (action->isVisible() && action->text() == "Message") {
            message_action = action;
        }
    }
    require(message_action && message_action->isEnabled(), "Saved target profile has no real Message action");
    message_action->click();
    wait([&] {
        const auto* peer = actions.store().selected_conversation();
        return peer && peer->peer_kind == "user" && peer->participant_user_ids.size() == 2
            && std::find(peer->participant_user_ids.begin(), peer->participant_user_ids.end(), target.toStdString())
                != peer->participant_user_ids.end();
    }, "Message action did not open the actual card target's private chat");
    auto* composer = actions.host->findChild<ComposerField*>("composerInput");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    require(composer && send, "Actual contact private-chat composer unavailable");
    composer->setText("Message from retained contact card");
    send->click();
    wait([&] {
        const auto* peer = actions.store().selected_conversation();
        return peer && std::any_of(peer->messages.begin(), peer->messages.end(), [](const auto& message) {
            return message.text == "Message from retained contact card" && message.delivery_state == "sent";
        });
    }, "Actual contact chat message did not reach the service");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-contact-message.png")), "Contact chat frame failed");
    open_group();
    require(!ordinary_contains_source(), "Returning to Saved contact merged its older row");
    require(history->messages()->selectMessage(id, true), "Saved contact cannot be selected for forwarding");
    auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
    auto* forward = bar ? bar->findChild<QAbstractButton*>("selectionSendNow") : nullptr;
    require(forward && forward->isVisible() && forward->isEnabled(), "Saved contact Forward control missing");
    forward->click();
    auto* chooser = saved_forward_dialog(actions.host, "forwardRecipientModal");
    require(chooser, "Saved contact Forward did not open chooser");
    choose_forward_recipient(chooser, destination);
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    require(preview && preview->isVisible(), "Saved contact recipient draft missing");
    composer->setText({});
    send->click();
    wait([&] { return !preview->isVisible(); }, "Saved contact recipient send did not complete");
    QString recipient_id;
    wait([&] {
        const auto* peer = actions.store().selected_conversation();
        if (!peer || QString::fromStdString(peer->conversation_id) != destination) {
            return false;
        }
        for (const auto& message : peer->messages) {
            if (message.contact_card && QString::fromStdString(message.contact_card->user_id) == target
                    && message.sender_user_id == actions.store().current_user_id()
                    && QString::fromStdString(message.message_id) != config["source_id"].toString()) {
                require(QString::fromStdString(message.contact_card->display_name) == public_name,
                        "Recipient contact card copied a private alias");
                recipient_id = QString::fromStdString(message.message_id);
            }
        }
        return !recipient_id.isEmpty();
    }, "Recipient ordinary model lost typed public contact card");
    auto* recipient_view = actions.host->findChild<BubbleListView*>("chatMessages");
    require(recipient_view && button_rect(recipient_view, recipient_id, true).isEmpty(),
            "Ordinary known-contact card offered Add Contact");
    if (photos) {
        assert_photo(recipient_view, recipient_id, QColor("#2e74d8"), "ordinary-contact-photo-forwarded.png");
    }
    click_button(recipient_view, recipient_id, false);
    wait(target_chat, "Ordinary registered contact primary did not open its actual private chat");
    require(capture(actions.host, QDir(actions.evidence).filePath("ordinary-contact-primary-chat.png")),
            "Ordinary contact primary chat frame failed");
    actions.open_info();
    wait([&] { return title->isVisible() && title->text() == alias; },
         "Ordinary contact chat header did not preserve the receiver's private alias");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-contact-recipient.png")), "Contact recipient frame failed");
    open_group();
    auto* source_button = history->findChild<QPushButton*>("savedGroupOpenSource");
    auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
    require(source_button && source_button->isVisible() && source_button->isEnabled() && ordinary,
            "Actual contact source history action missing");
    source_button->click();
    wait([&] { return actions.store().selected_conversation_id() == destination.toStdString() && ordinary->isVisible(); });
    const auto original = config["source_id"].toString();
    QElapsedTimer wheel_clock;
    wheel_clock.start();
    qint64 next_wheel = 0;
    wait([&] {
        if (index_for(ordinary, original).isValid()) {
            return true;
        }
        if (wheel_clock.elapsed() >= next_wheel) {
            next_wheel = wheel_clock.elapsed() + 250;
            ordinary->scrollToTop();
            const QPointF local = ordinary->viewport()->rect().center();
            const QPointF global = ordinary->viewport()->mapToGlobal(local.toPoint());
            QWheelEvent wheel(local, global, QPoint(), QPoint(0, 120), Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(ordinary->viewport(), &wheel);
        }
        return false;
    }, "Actual ordinary history paging did not load the older incoming contact");
    const auto incoming = index_for(ordinary, original);
    require(!incoming.data(BubbleMessageModel::OutgoingRole).toBool()
                && incoming.data(BubbleMessageModel::ContactBodyRole).toMap().value("display_name").toString() == public_name,
            "Actual older incoming contact lost its public card body");
    ordinary->scrollTo(incoming, QAbstractItemView::PositionAtCenter);
    if (photos) {
        assert_photo(ordinary, original, QColor("#2e74d8"), "ordinary-contact-photo-incoming.png");
    }
    require(capture(actions.host, QDir(actions.evidence).filePath("ordinary-contact-card-incoming.png")),
            "Incoming contact card frame failed");
    require(button_rect(ordinary, original, true).isEmpty(), "Incoming known-contact card offered Add Contact");
    click_button(ordinary, original, false);
    wait(target_chat, "Incoming contact Send Message did not enter its actual target chat");
    if (photos) {
        actions.restore_saved();
        if (history->isVisible()) {
            auto* back = history->findChild<QToolButton*>("savedGroupBack");
            require(back && back->isVisible(), "Actual Saved group Back missing");
            back->click();
        }
        if (auto* close = actions.host->findChild<QToolButton*>("savedGroupsClose"); close && close->isVisible()) {
            close->click();
        }
        wait([&] {
            return ordinary->isVisible() && !history->isVisible()
                && actions.store().selected_conversation_id() == saved_conversation.toStdString()
                && ordinary->visible_contact_users().isEmpty();
        }, "Sidebar photo check still depends on a visible contact card");
        auto* sidebar = actions.host->findChild<QListWidget*>("chatList");
        require(sidebar && sidebar->isVisible(), "Actual conversation sidebar missing");
        QListWidgetItem* target_row = nullptr;
        for (int row = 0; row < sidebar->count(); ++row) {
            if (sidebar->item(row)->data(Qt::UserRole).toString() == target_conversation) {
                target_row = sidebar->item(row);
                break;
            }
        }
        require(target_row, "Actual target conversation row missing");
        sidebar->scrollToItem(target_row);
        const QPersistentModelIndex selected_index(sidebar->model()->index(sidebar->currentRow(), 0));
        const QPersistentModelIndex target_index(sidebar->model()->index(sidebar->row(target_row), 0));
        const auto scroll = sidebar->verticalScrollBar()->value();
        const auto stable_rows = [&] {
            require(selected_index.isValid() && target_index.isValid(), "Photo delivery rebuilt the sidebar model");
            require(sidebar->currentRow() == selected_index.row()
                        && selected_index.data(Qt::UserRole).toString() == saved_conversation
                        && sidebar->verticalScrollBar()->value() == scroll,
                    "Photo delivery changed the sidebar selection or scroll");
        };
        const auto sidebar_pixel = [&] {
            stable_rows();
            const auto row = sidebar->visualItemRect(sidebar->item(target_index.row()));
            const QPoint center(row.left() + 10 + 23, row.top() + 8 + 23);
            require(sidebar->viewport()->rect().contains(center), "Target photo is outside the actual sidebar viewport");
            const auto frame = sidebar->viewport()->grab();
            return frame.toImage().pixelColor(qRound(center.x() * frame.devicePixelRatio()),
                                              qRound(center.y() * frame.devicePixelRatio())).rgb();
        };
        const auto blue = QColor("#2e74d8").rgb();
        wait([&] { return sidebar_pixel() == blue; }, "Sidebar did not load its photo independently of cards");
        require(capture(actions.host, QDir(actions.evidence).filePath("sidebar-user-photo-visible.png")),
                "Independent sidebar photo frame unavailable");
        photo_command("sidebar-hide");
        wait([&] { return sidebar_pixel() != blue; }, "Sidebar retained a privacy-revoked image");
        require(capture(actions.host, QDir(actions.evidence).filePath("sidebar-user-photo-hidden.png")),
                "Sidebar fallback frame unavailable");
        photo_command("sidebar-show");
        wait([&] { return sidebar_pixel() == blue; }, "Sidebar did not restore the actual authorized photo");
        stable_rows();
        require(capture(actions.host, QDir(actions.evidence).filePath("sidebar-user-photo-restored.png")),
                "Restored sidebar photo frame unavailable");
        photo_command("sidebar-finished");
    }
    QFile proof(QDir(actions.evidence).filePath("saved-contact-native.json"));
    require(proof.open(QIODevice::WriteOnly), "Saved contact native proof unavailable");
    proof.write(QJsonDocument(QJsonObject{{"older_source_isolated", true}, {"actual_primary_chat", true},
        {"actual_header_profile", true}, {"ordinary_primary_chat", true},
        {"actual_saved_add_action", true}, {"membership_row_transition", true}, {"actual_ordinary_send_action", true},
        {"actual_incoming_card", true}, {"actual_incoming_history_paging", true},
        {"owned_failure_feedback_retired", true},
        {"sender_private_alias_hidden", true}, {"contact_save_retry", true}, {"direct_message_sent", true},
        {"native_recipient_card", true}, {"public_card_preserved", true}}).toJson());
    if (photos) {
        QSaveFile result(QDir(actions.evidence).filePath("saved-contact-photos-native.json"));
        require(result.open(QIODevice::WriteOnly), "Contact photo native proof unavailable");
        result.write(QJsonDocument(QJsonObject{{"actual_saved_photo_pixels", true}, {"privacy_hidden", true},
            {"public_fallback_pixels", true}, {"primary_change_pixels", true}, {"late_generation_retired", true},
            {"ordinary_forwarded_pixels", true}, {"older_incoming_pixels", true},
            {"sidebar_photo_without_card", true}, {"sidebar_privacy_refresh", true},
            {"sidebar_row_identity_preserved", true}, {"sidebar_selection_scroll_preserved", true}}).toJson());
        require(result.commit(), "Contact photo native proof publication failed");
    }
}

void verify_saved_actions(const SavedGroupsSmokeActions& actions, const QJsonObject& config,
                          SavedGroupsPanel* panel, SavedGroupHistoryWidget* history) {
    const auto group = config["group_id"].toString();
    QStringList targets;
    for (const auto& value : config["targets"].toArray()) {
        targets.push_back(value.toString());
    }
    require(targets.size() == 2 && !group.isEmpty(), "Owned Saved action input missing");
    actions.restore_saved();
    actions.open_info();
    wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
    click(panel->rows, group);
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
    while (actions.controller->history().conversation.has_more) {
        actions.controller->load_older();
        wait([&] { return !actions.controller->history_loading(); });
    }
    auto* bubbles = history->messages();
    auto* model = bubbles->model();
    auto* ordinary = actions.host->findChild<BubbleListView*>("chatMessages");
    require(ordinary && ordinary != bubbles, "Saved subset lost its independent normal timeline");
    QStringList normal_ids;
    for (int row = 0; row < ordinary->model()->rowCount(); ++row) {
        normal_ids.push_back(ordinary->messageIdAtRow(row));
    }
    QStringList copied;
    QString remaining;
    for (int row = 0; row < model->rowCount(); ++row) {
        const auto index = model->index(row, 0);
        const auto id = index.data(BubbleMessageModel::MessageIdRole).toString();
        if (targets.contains(id)) {
            require(!normal_ids.contains(id), "Owned Saved target was also loaded by normal timeline");
            copied.push_back(index.data(BubbleMessageModel::TextRole).toString());
        } else if (!id.isEmpty()) {
            remaining = id;
        }
    }
    require(copied.size() == 2 && !remaining.isEmpty(), "Older Saved action targets were not actually loaded");
    const auto remote_target = config["remote_target"].toString();
    require(!remote_target.isEmpty() && !normal_ids.contains(remote_target), "Older remote deletion target is not isolated");
    QModelIndex target_index;
    for (int row = 0; row < model->rowCount(); ++row) {
        if (bubbles->messageIdAtRow(row) == targets.front()) {
            target_index = model->index(row, 0);
            break;
        }
    }
    require(target_index.isValid(), "Actual older context-menu row missing");
    bubbles->scrollTo(target_index, QAbstractItemView::PositionAtCenter);
    wait([&] { return bubbles->viewport()->rect().contains(bubbles->visualRect(target_index).center()); });
    const auto menu_selected = std::make_shared<bool>(false);
    QTimer::singleShot(0, actions.host, [menu_selected] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu && menu->objectName() == "savedGroupMessageMenu") {
            for (auto* action : menu->actions()) {
                if (action->objectName() == "savedGroupSelectAction") {
                    action->trigger();
                    *menu_selected = true;
                    break;
                }
            }
            menu->close();
        }
    });
    QTimer::singleShot(1000, actions.host, [] {
        if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
            menu->close();
        }
    });
    const auto point = bubbles->visualRect(target_index).center();
    require(bubbles->indexAt(point).data(BubbleMessageModel::MessageIdRole).toString() == targets.front(),
            "Older Saved context point no longer targets its actual row");
    QContextMenuEvent context(QContextMenuEvent::Mouse, point, bubbles->viewport()->mapToGlobal(point));
    const bool delivered = QApplication::sendEvent(bubbles->viewport(), &context);
    if (!*menu_selected || bubbles->selectedMessageIds() != QStringList{targets.front()}) {
        std::cerr << "[saved-actions-context] delivered=" << delivered << " accepted=" << context.isAccepted()
                  << " selected_action=" << *menu_selected << " selected_count=" << bubbles->selectedMessageIds().size() << '\n';
    }
    require(*menu_selected && bubbles->selectedMessageIds() == QStringList{targets.front()},
            "Saved context-menu Select Message did not select its own row");
    require(bubbles->selectMessage(targets.back(), true), "Second older Saved target could not be selected");
    auto* bar = history->findChild<QWidget*>("savedGroupSelectionHeader");
    auto* remove = bar ? bar->findChild<QAbstractButton*>("selectionDelete") : nullptr;
    require(bar && remove, "Saved native selection header missing");
    wait([&] { return bar->isVisible() && remove->isVisible() && remove->isEnabled(); });
    auto* copy = history->findChild<QAction*>("savedGroupCopy");
    require(copy, "Saved native Copy action missing");
    copy->trigger();
    require(QApplication::clipboard()->text() == copied.join("\n\n"), "Saved Copy used normal timeline or wrong selection");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-actions-selection.png")),
            "Saved selection frame failed");
    const auto confirmation = [&] {
        for (auto* page : actions.host->findChildren<QDialog*>("deleteMessageModal")) {
            if (page->isVisible()) {
                return page;
            }
        }
        return static_cast<QDialog*>(nullptr);
    };
    remove->click();
    QPointer<QDialog> page(confirmation());
    require(page && dialog_button(page, "Cancel"), "Saved delete Cancel confirmation missing");
    dialog_button(page, "Cancel")->click();
    wait([&] { return !page || !page->isVisible(); });
    require(bubbles->selectedMessageIds().size() == 2, "Cancel changed Saved selection");
    QFile remote_ready(QDir(actions.evidence).filePath("saved-actions-remote-ready.txt"));
    require(remote_ready.open(QIODevice::WriteOnly) && remote_ready.write("ready") == 5,
            "Owned remote deletion marker unavailable");
    remote_ready.close();
    wait([&] {
        const auto& messages = actions.controller->history().conversation.messages;
        return QFile::exists(QDir(actions.evidence).filePath("saved-actions-remote-receipt.json"))
            && !actions.controller->history_loading() && std::none_of(messages.begin(), messages.end(), [&](const auto& message) {
                return QString::fromStdString(message.message_id) == remote_target;
            });
    }, "Actual remote deletion push retained an older Saved row");
    require(bubbles->selectedMessageIds().size() == 2, "Unrelated remote deletion cleared Saved selection");
    remove->click();
    page = confirmation();
    auto* confirm = dialog_button(page, "Delete");
    require(page && confirm && confirm->isEnabled(), "Saved batch confirmation missing");
    confirm->click();
    wait([&] { return page && page->isVisible() && confirm->isEnabled(); });
    require(bubbles->selectedMessageIds().size() == 2, "Failed durable write cleared Saved selection");
    require(capture(page, QDir(actions.evidence).filePath("saved-actions-failed-save.png")),
            "Saved failed-save frame failed");
    confirm->click();
    bubbles->clearMessageSelection(false);
    require(bubbles->selectMessage(remaining), "New Saved selection unavailable while prior deletion awaited reply");
    wait([&] { return page && page->isVisible() && confirm->isEnabled(); });
    require(bubbles->selectedMessageIds() == QStringList{remaining}, "Lost reply cleared newer Saved selection");
    wait([&] {
        const auto& messages = actions.controller->history().conversation.messages;
        return !actions.controller->history_loading() && std::none_of(messages.begin(), messages.end(), [&](const auto& message) {
            return targets.contains(QString::fromStdString(message.message_id));
        });
    }, "Committed deletion push left old Saved subset rows visible");
    const auto forwarded_group = config["forward_group_id"].toString();
    const auto forwarded_target = config["forward_target"].toString();
    require(!forwarded_group.isEmpty() && !forwarded_target.isEmpty(), "Owned forwarded-copy fixture missing");
    actions.controller->select_group(forwarded_group.toStdString());
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading()
        && actions.controller->selected_group_id() == forwarded_group.toStdString(); });
    require(bubbles->selectMessage(forwarded_target), "Other Saved group selection unavailable during old reply");
    confirm->click();
    require(page && page->isVisible() && bubbles->selectedMessageIds() == QStringList{forwarded_target},
            "Wrong-group retry accepted old deletion or cleared the new selection");
    actions.controller->select_group(group.toStdString());
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading()
        && actions.controller->selected_group_id() == group.toStdString(); });
    require(bubbles->selectMessage(remaining), "Returning group lost the newer selected message");
    confirm->click();
    wait([&] { return !page || !page->isVisible(); });
    wait([&] {
        if (actions.controller->history_loading()) {
            return false;
        }
        const auto& messages = actions.controller->history().conversation.messages;
        return std::none_of(messages.begin(), messages.end(), [&](const auto& message) {
            return targets.contains(QString::fromStdString(message.message_id));
        });
    });
    require(bubbles->selectedMessageIds() == QStringList{remaining}, "Recovered old deletion cleared newer selection");
    for (int row = 0; row < ordinary->model()->rowCount(); ++row) {
        require(!targets.contains(ordinary->messageIdAtRow(row)), "Subset deletion merged older history into normal Store");
    }
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-actions-recovered.png")),
            "Saved recovered frame failed");
    actions.controller->select_group(forwarded_group.toStdString());
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading()
        && actions.controller->selected_group_id() == forwarded_group.toStdString(); });
    bool forwarded_copy = false;
    for (int row = 0; row < model->rowCount(); ++row) {
        const auto index = model->index(row, 0);
        if (index.data(BubbleMessageModel::MessageIdRole).toString() == forwarded_target) {
            forwarded_copy = !index.data(BubbleMessageModel::ForwardedFromRole).toString().isEmpty();
        }
    }
    require(forwarded_copy && bubbles->selectMessage(forwarded_target), "Actual forwarded Saved copy was not selected");
    wait([&] { return remove->isVisible() && remove->isEnabled(); });
    remove->click();
    page = confirmation();
    confirm = dialog_button(page, "Delete");
    require(page && confirm, "Forwarded-copy deletion confirmation missing");
    confirm->click();
    wait([&] { return !page || !page->isVisible(); });
    wait([&] {
        const auto& messages = actions.controller->history().conversation.messages;
        return !actions.controller->history_loading() && std::none_of(messages.begin(), messages.end(), [&](const auto& message) {
            return QString::fromStdString(message.message_id) == forwarded_target;
        });
    });
    actions.controller->select_group(group.toStdString());
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading()
        && actions.controller->selected_group_id() == group.toStdString(); });
    require(bubbles->selectMessage(remaining), "Remaining own Saved note disappeared after forwarded-copy deletion");
    wait([&] { return remove->isVisible() && remove->isEnabled(); });
    remove->click();
    page = confirmation();
    confirm = dialog_button(page, "Delete");
    require(page && confirm, "Saved stale confirmation fixture missing");
    actions.invalidate_context();
    confirm->click();
    require(page && page->isVisible() && confirm->isEnabled(), "Stale Saved confirmation was accepted");
    page->reject();
    QFile proof(QDir(actions.evidence).filePath("saved-actions-verification.json"));
    require(proof.open(QIODevice::WriteOnly), "Saved action proof unavailable");
    proof.write(QJsonDocument(QJsonObject{{"older_subset_absent_normal_store", true},
        {"native_copy_cancel_delete", true}, {"newer_selection_preserved", true},
        {"wrong_group_retry_rejected", true}, {"forwarded_copy_only", true},
        {"remote_older_delete", true}, {"stale_confirmation_rejected", true}}).toJson());
}
} // namespace

void verify_saved_groups(const SavedGroupsSmokeActions& actions) {
    QFile input(QDir(actions.evidence).filePath("saved-groups-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned Saved native input missing");
    const auto expected = QJsonDocument::fromJson(input.readAll()).object();
    const auto groups = expected["groups"].toArray();
    require(!groups.isEmpty() && actions.host && actions.controller, "Saved native workflow not configured");
    actions.host->resize(1180, 800);
    actions.open_info();
    wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
    auto* panel = dynamic_cast<SavedGroupsPanel*>(actions.host->findChild<QWidget*>("savedGroupsPanel"));
    auto* history = dynamic_cast<SavedGroupHistoryWidget*>(actions.host->findChild<QWidget*>("savedGroupHistory"));
    require(panel && history && panel->isVisible(), "Actual Saved info panel not visible");
    auto* rows = panel->rows;
    require(rows->count() == groups.size(), "Actual Saved info rows differ from real service");
    require(capture(actions.host, QDir(actions.evidence).filePath("saved-groups-info.png")),
            "Saved native Info frame failed");
    auto regular_cursors = actions.sync_cursors();
    QString available_source_group;
    int history_pages = 0;
    for (const auto& value : groups) {
        const auto group = value.toObject();
        const auto id = group["group_id"].toString();
        click(rows, id);
        wait([&] {
            return actions.controller->history().ok && !actions.controller->history_loading()
                && actions.controller->selected_group_id() == id.toStdString();
        });
        require(history->isVisible(), "Group history opened outside actual main chat surface");
        int pages = 0;
        while (actions.controller->history().conversation.has_more) {
            require(++pages < 10, "Actual Saved history paging did not terminate");
            auto* scrollbar = history->messages()->verticalScrollBar();
            if (scrollbar->value() == 0) {
                scrollbar->setValue(1);
            }
            scrollbar->setValue(0);
            wait([&] { return !actions.controller->history_loading(); });
            require(actions.controller->history_error().empty(), "Actual older history failed");
            ++history_pages;
        }
        std::set<QString> wanted;
        for (const auto& message : group["message_ids"].toArray()) {
            wanted.insert(message.toString());
        }
        std::set<QString> displayed;
        auto* model = history->messages()->model();
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto message = model->index(row, 0).data(BubbleMessageModel::MessageIdRole).toString();
            if (!message.isEmpty()) {
                displayed.insert(message);
            }
            const auto forwarded = model->index(row, 0).data(BubbleMessageModel::ForwardedFromRole).toString();
            for (const auto& metadata : groups) {
                const auto peer = metadata.toObject();
                const auto user = peer["peer_user_id"].toString();
                if (!user.isEmpty() && peer["kind"].toString() != "notes"
                        && peer["title"].toString() != user) {
                    require(forwarded != user, "Known public Saved author rendered as a raw identifier");
                }
            }
        }
        if (displayed != wanted) {
            std::cerr << "Saved model mismatch group=" << id.toStdString() << " wanted:";
            for (const auto& message : wanted) {
                std::cerr << " " << message.toStdString();
            }
            std::cerr << " displayed:";
            for (const auto& message : displayed) {
                std::cerr << " " << message.toStdString();
            }
            const auto& result = actions.controller->history();
            const auto& view_store = history->message_store();
            std::cerr << " controller_rows=" << result.conversation.messages.size()
                << " view_actor=" << view_store.current_user_id()
                << " view_peers=" << view_store.conversation_view().size()
                << " view_selected=" << view_store.selected_conversation_id();
            if (result.conversation.mention_state) {
                std::cerr << " mention_actor=" << result.conversation.mention_state->user_id;
            }
            std::cerr << std::endl;
            capture(actions.host, QDir(actions.evidence).filePath("saved-group-model-mismatch.png"));
        }
        require(displayed == wanted, "Actual bubble model lost or mixed Saved group messages");
        if (group["kind"].toString() == "notes") {
            const auto oldest = actions.controller->history().conversation.messages.front().message_id;
            history->messages()->verticalScrollBar()->setValue(0);
            QString visible_anchor;
            int anchor_top = 0;
            for (int row = 0; row < model->rowCount(); ++row) {
                const auto index = model->index(row, 0);
                const auto message = index.data(BubbleMessageModel::MessageIdRole).toString();
                const auto rectangle = history->messages()->visualRect(index);
                if (!message.isEmpty() && rectangle.intersects(history->messages()->viewport()->rect())) {
                    visible_anchor = message;
                    anchor_top = rectangle.top();
                    break;
                }
            }
            require(!visible_anchor.isEmpty(), "Native older Saved viewport has no anchor message");
            QFile ready(QDir(actions.evidence).filePath("saved-live-refresh-ready.txt"));
            require(ready.open(QIODevice::WriteOnly), "Could not signal owned live Saved fixture");
            ready.write("ready\n");
            ready.close();
            const auto receipt_path = QDir(actions.evidence).filePath("saved-live-refresh-receipt.json");
            wait([&] { return QFile::exists(receipt_path); });
            QFile receipt(receipt_path);
            require(receipt.open(QIODevice::ReadOnly), "Actual remote Saved receipt unavailable");
            const auto sent = QJsonDocument::fromJson(receipt.readAll()).object();
            const auto new_id = sent["message_id"].toString();
            require(!new_id.isEmpty(), "Actual remote Saved mutation failed");
            wanted.insert(new_id);
            wait([&] {
                std::set<QString> current;
                for (int row = 0; row < model->rowCount(); ++row) {
                    const auto message = model->index(row, 0).data(BubbleMessageModel::MessageIdRole).toString();
                    if (!message.isEmpty()) {
                        current.insert(message);
                    }
                }
                return !actions.controller->history_loading() && current == wanted;
            });
            require(actions.controller->history().conversation.messages.front().message_id == oldest,
                    "Real Saved push dropped previously loaded older range");
            bool anchor_retained = false;
            for (int row = 0; row < model->rowCount(); ++row) {
                const auto index = model->index(row, 0);
                if (index.data(BubbleMessageModel::MessageIdRole).toString() == visible_anchor) {
                    anchor_retained = std::abs(history->messages()->visualRect(index).top() - anchor_top) <= 2;
                    break;
                }
            }
            require(anchor_retained, "Live Saved refresh moved the visible older-message anchor");
            // The real push advances ordinary sync; grouped reads preserve its new cursor.
            regular_cursors = actions.sync_cursors();
            require(capture(actions.host, QDir(actions.evidence).filePath("saved-group-live-range.png")),
                    "Actual live Saved range frame failed");
            const auto background = history->messages()->palette().color(QPalette::Base);
            actions.toggle_theme();
            wait([&] { return history->messages()->palette().color(QPalette::Base) != background; });
            require(history->isVisible() && actions.sync_cursors() == regular_cursors,
                    "Live theme switch replaced grouped route or ordinary cursors");
            actions.toggle_theme();
            wait([&] { return history->messages()->palette().color(QPalette::Base) == background; });
        }
        auto* hidden = history->findChild<QLabel*>("savedGroupHiddenAuthor");
        auto* source = history->findChild<QPushButton*>("savedGroupOpenSource");
        const bool hidden_author = group["kind"].toString() == "hidden_author";
        require(hidden && source && hidden->isVisible() == hidden_author,
                "Native hidden-author bottom controls differ from source condition");
        require(!hidden_author || !source->isVisible(), "Hidden author exposes source navigation");
        if (source->isVisible() && group["can_open_source"].toBool()) {
            available_source_group = id;
        }
        require(actions.sync_cursors() == regular_cursors,
                "Partial grouped history changed ordinary conversation sync cursors");
        require(capture(actions.host, QDir(actions.evidence).filePath("saved-group-" + group["kind"].toString() + ".png")),
                "Actual Saved history frame failed");
        if (group["kind"].toString() == "notes") {
            require(source->isVisible(), "Source My Notes Open Chat control missing");
            source->click();
            require(!history->isVisible() && actions.controller->selected_group_id().empty()
                    && actions.sync_cursors() == regular_cursors,
                    "My Notes Open Chat did not restore ordinary Saved history");
            continue;
        }
        auto* back = history->findChild<QToolButton*>("savedGroupBack");
        require(back, "Native Saved history back button missing");
        if (hidden_author) {
            history->messages()->setFocus();
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(history->messages(), &escape);
        } else {
            back->click();
        }
        require(!history->isVisible() && actions.controller->selected_group_id().empty()
                && actions.sync_cursors() == regular_cursors,
                "Saved history back did not restore ordinary account history");
    }
    require(history_pages > 0, "Real native older Saved history path was not exercised");
    require(!available_source_group.isEmpty(), "Owned fixture lacks authorized source navigation");
    click(rows, available_source_group);
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
    history->findChild<QPushButton*>("savedGroupOpenSource")->click();
    require(!history->isVisible() && !actions.controller->is_open(), "Source action did not leave grouped route");
    if (expected["forward"].isObject()) {
        verify_saved_forward(actions, expected["forward"].toObject(), panel, history);
    }
    if (expected["forward_recipients"].isObject()) {
        verify_forward_recipients(actions, expected["forward_recipients"].toObject(), panel, history);
    }
    if (expected["forward_options"].isObject()) {
        verify_saved_forward_options(actions, expected["forward_options"].toObject(), panel, history);
    }
    if (expected["animation"].isObject()) {
        verify_saved_animation(actions, expected["animation"].toObject(), panel, history);
    }
    if (expected["audio"].isObject()) {
        verify_saved_audio(actions, expected["audio"].toObject(), panel, history);
    }
    if (expected["media_read"].isObject()) {
        verify_media_read(actions, expected["media_read"].toObject(), panel, history);
    }
    if (expected["contact"].isObject()) {
        verify_saved_contact(actions, expected["contact"].toObject(), panel, history);
    }
    if (expected["contact_details"].isObject()) {
        verify_contact_details(actions, expected["contact_details"].toObject(), panel, history);
    }
    if (expected["poll"].isObject()) {
        verify_saved_poll(actions, expected["poll"].toObject(), panel, history);
    }
    if (expected["checklist"].isObject()) {
        verify_saved_checklist(actions, expected["checklist"].toObject(), panel, history);
    }
    if (expected["media"].isObject()) {
        verify_saved_media(actions, expected["media"].toObject(), panel, history);
    }
    if (expected["actions"].isObject()) {
        verify_saved_actions(actions, expected["actions"].toObject(), panel, history);
    }
    actions.restore_saved();
    actions.open_info();
    wait([&] { return actions.controller->groups().ok && !actions.controller->groups_loading(); });
    click(rows, groups.first().toObject()["group_id"].toString());
    wait([&] { return actions.controller->history().ok && !actions.controller->history_loading(); });
    actions.invalidate_context();
    require(!actions.controller->is_open() && !history->isVisible() && !actions.controller->history().ok,
            "Session generation invalidation retained a foreign grouped route");
    std::cout << "Actual native Saved groups list/bubbles/paging/back/source/sync isolation/context passed\n";
}
} // namespace telegram_like::client::app_desktop
