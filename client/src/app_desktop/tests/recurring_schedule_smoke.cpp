#include "app_desktop/tests/recurring_schedule_smoke.h"

#include "app_desktop/bubble_list_view.h"
#include "chat/chat_store.h"
#include "transport/control_plane_client.h"

#include <QAction>
#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSaveFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QThread>

#include <stdexcept>
#include <optional>
#include <vector>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
bool wait(const std::function<bool()>& condition, int timeout_ms = 10000) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeout_ms) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return condition();
}
QDialog* page(const QString& name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == name && widget->isVisible()) {
            return dynamic_cast<QDialog*>(widget);
        }
    }
    return nullptr;
}
void choose(QMenu* menu, const QString& text) {
    require(menu && menu->isVisible(), "Actual schedule menu is not visible");
    QAction* chosen = nullptr;
    for (auto* action : menu->actions()) {
        if (action->text() == text) {
            chosen = action;
            break;
        }
    }
    require(chosen && chosen->isEnabled(), "Actual schedule action is unavailable");
    menu->close();
    chosen->trigger();
    QApplication::processEvents();
}
void capture(const RecurringScheduleSmokeActions& actions, QWidget* widget, const QString& name) {
    require(widget && widget->isVisible(), "Recurring capture has no actual visible widget");
    QApplication::processEvents();
    require(widget->grab().save(QDir(actions.evidence).filePath(name + ".png")), "Recurring capture failed");
}
BubbleListView* chat_messages(const RecurringScheduleSmokeActions& actions) {
    auto* view = actions.window->findChild<BubbleListView*>("chatMessages");
    require(view && view->model() && view->isVisible() && view->window() == actions.window->window(),
            "Actual visible primary chat model is unavailable");
    return view;
}
void record_queue_state(const RecurringScheduleSmokeActions& actions, const QString& phase) {
    QJsonArray views;
    const auto* first = actions.window->findChild<BubbleListView*>();
    for (auto* view : actions.window->findChildren<BubbleListView*>()) {
        QJsonArray ids;
        if (view->model()) {
            for (int row = 0; row < view->model()->rowCount() && row < 12; ++row) {
                ids.push_back(view->model()->index(row, 0).data(BubbleMessageModel::MessageIdRole).toString());
            }
        }
        views.push_back(QJsonObject{{"name", view->objectName()}, {"first_match", view == first},
                                    {"visible", view->isVisible()},
                                    {"rows", view->model() ? view->model()->rowCount() : -1}, {"ids", ids},
                                    {"parent", view->parentWidget() ? view->parentWidget()->objectName() : QString()}});
    }
    QJsonArray messages;
    const auto* peer = actions.store().selected_conversation();
    if (peer) {
        for (const auto& message : peer->messages) {
            messages.push_back(QJsonObject{{"id", QString::fromStdString(message.message_id)},
                                           {"scheduled", message.scheduled}, {"deleted", message.deleted},
                                           {"period", message.schedule_repeat_period}});
        }
    }
    QJsonArray dialogs;
    for (auto* widget : QApplication::allWidgets()) {
        if (dynamic_cast<QDialog*>(widget) && widget->isVisible()) {
            dialogs.push_back(widget->objectName());
        }
    }
    QJsonArray queue_titles;
    for (auto* label : actions.window->findChildren<QLabel*>()) {
        if (label->isVisible() && label->text() == "Scheduled Messages") {
            queue_titles.push_back(label->objectName());
        }
    }
    const auto* button = actions.window->findChild<QAbstractButton*>("composerScheduled");
    const auto* popup = QApplication::activePopupWidget();
    const auto* modal = QApplication::activeModalWidget();
    const auto bytes = QJsonDocument(QJsonObject{
        {"phase", phase}, {"views", views}, {"stored_messages", messages}, {"visible_dialogs", dialogs},
        {"queue_titles", queue_titles}, {"window_enabled", actions.window->isEnabled()},
        {"peer", peer ? QString::fromStdString(peer->conversation_id) : QString()},
        {"queue_button_present", button != nullptr}, {"queue_button_visible", button && button->isVisible()},
        {"queue_button_enabled", button && button->isEnabled()},
        {"queue_button_signals_blocked", button && button->signalsBlocked()},
        {"active_popup", popup ? popup->objectName() : QString()},
        {"active_modal", modal ? modal->objectName() : QString()}}).toJson();
    QSaveFile proof(QDir(actions.evidence).filePath("recurring-queue-state-" + phase + ".json"));
    require(proof.open(QIODevice::WriteOnly) && proof.write(bytes) == bytes.size() && proof.commit(),
            "Actual recurring queue state proof could not commit");
}
void fixture_command(const RecurringScheduleSmokeActions& actions, const QString& operation) {
    QSaveFile request(QDir(actions.evidence).filePath(operation + ".request"));
    require(request.open(QIODevice::WriteOnly) && request.write("owned-test-fixture\n") > 0,
            "Owned recurring fixture command could not be written");
    require(request.commit(), "Owned recurring fixture command could not be committed");
    const auto answer = QDir(actions.evidence).filePath(operation + ".ack");
    require(wait([&] { return QFile::exists(answer); }), "Owned recurring fixture command timed out");
}
void choose_repeat(QDialog* dialog, int index) {
    auto* repeat = dialog->findChild<QPushButton*>("scheduleRepeat");
    require(repeat && repeat->isVisible(), "Native Repeat row is missing");
    repeat->click();
    auto* menu = dialog->findChild<QMenu*>("scheduleRepeatMenu");
    require(menu && menu->isVisible() && menu->actions().size() == 8,
            "Native production Repeat periods are unavailable");
    const QStringList labels{"Never",   "Daily",         "Weekly",        "Biweekly",
                             "Monthly", "Every 3 month", "Every 6 month", "Yearly"};
    for (int i = 0; i < labels.size(); ++i) {
        require(menu->actions()[i]->text() == labels[i], "Native Repeat period ordering changed");
    }
    choose(menu, labels[index]);
}
QPushButton* submit(QDialog* dialog) {
    auto* button = dialog->findChild<QPushButton*>("dateTimeSubmit");
    require(button && button->isEnabled(), "Native schedule submit is unavailable");
    return button;
}
std::vector<chat::Message> queued(const RecurringScheduleSmokeActions& actions) {
    std::vector<chat::Message> result;
    const auto* peer = actions.store().selected_conversation();
    require(peer, "Recurring fixture lost the selected conversation");
    for (const auto& message : peer->messages) {
        if (message.scheduled && !message.deleted && !message.message_id.starts_with("local_")) {
            result.push_back(message);
        }
    }
    return result;
}
std::optional<chat::Message> find_queued(const RecurringScheduleSmokeActions& actions, const std::string& text,
                                         int period) {
    for (const auto& message : queued(actions)) {
        if (message.text == text && message.schedule_repeat_period == period) {
            return message;
        }
    }
    return {};
}
void check_footer(const RecurringScheduleSmokeActions& actions, const std::string& id, int period) {
    auto* view = chat_messages(actions);
    require(view && view->model(), "Actual queue model is unavailable");
    bool found = false;
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto index = view->model()->index(row, 0);
        if (index.data(BubbleMessageModel::MessageIdRole).toString().toStdString() == id) {
            require(index.data(BubbleMessageModel::ScheduleRepeatPeriodRole).toInt() == period,
                    "Actual scheduled bubble dropped its repeat period");
            found = true;
        }
    }
    require(found, "Actual scheduled bubble was not rendered");
}
struct ReplyFixtureOptions {
    bool include_target = true;
    bool target_in_other_peer = false;
    bool scheduled = true;
    bool switch_peer = false;
    std::string peer_kind = "user";
    bool switch_scope = false;
    bool reorder_cache = false;
    bool refresh_index = false;
};
struct ReplyFixtureProjection {
    QString text;
    QString sender;
    QString color_seed;
};
ReplyFixtureProjection project_cached_reply(backend::SyncedMessage target, const ReplyFixtureOptions& options = {}) {
    DesktopChatStore store;
    store.set_account_scope("owned/reply-projection-fixture");
    store.set_current_user("fixture_alice");
    const auto now = QDateTime::currentMSecsSinceEpoch();
    target.created_at_ms = now - 1000;
    backend::SyncedMessage reply;
    reply.message_id = "fixture_reply";
    reply.sender_user_id = "fixture_alice";
    reply.text = "A reply in the selected view";
    reply.reply_to_message_id = target.message_id;
    reply.scheduled = options.scheduled;
    reply.scheduled_at_ms = options.scheduled ? now + 86400000 : 0;
    reply.schedule_repeat_period = options.scheduled ? 86400 : 0;
    reply.created_at_ms = options.scheduled ? reply.scheduled_at_ms : now;
    backend::SyncedConversation peer;
    peer.conversation_id = "fixture_peer";
    peer.title = "Owned fixture peer";
    peer.peer_kind = options.peer_kind;
    peer.participant_user_ids = {"fixture_alice", "fixture_bob"};
    peer.full_snapshot = true;
    if (options.include_target && !options.target_in_other_peer) {
        peer.messages.push_back(target);
    }
    peer.messages.push_back(reply);
    backend::SyncResult snapshot;
    snapshot.ok = true;
    snapshot.full_snapshot = true;
    snapshot.conversations.push_back(peer);
    if (options.target_in_other_peer || options.switch_peer) {
        auto other = peer;
        other.conversation_id = "fixture_other_peer";
        auto private_target = target;
        private_target.text = "Other peer private body";
        other.messages = {private_target};
        snapshot.conversations.push_back(std::move(other));
    }
    store.apply_sync(snapshot);
    store.set_selected_conversation("fixture_peer");
    BubbleMessageModel model;
    model.setDateSeparatorsEnabled(false);
    model.setScheduledMode(options.scheduled);
    model.setData(&store, "fixture_alice");
    model.setSenderNames({{"fixture_alice", "Fixture Alice"}, {"fixture_bob", "Fixture Bob"}});
    QModelIndex reply_index;
    for (int row = 0; row < model.rowCount(); ++row) {
        const auto index = model.index(row);
        if (index.data(BubbleMessageModel::MessageIdRole).toString() == "fixture_reply") {
            reply_index = index;
            break;
        }
    }
    require(reply_index.isValid(), "Owned Qt reply boundary fixture did not render its row");
    if (options.switch_peer) {
        store.set_selected_conversation("fixture_other_peer");
    }
    if (options.switch_scope) {
        store.set_account_scope("owned/other-reply-scope");
        store.set_current_user("fixture_alice");
        auto replacement = snapshot;
        for (auto& message : replacement.conversations.front().messages) {
            if (message.message_id == target.message_id) {
                message.text = "Other account-scope private body";
            }
        }
        store.apply_sync(replacement);
        store.set_selected_conversation("fixture_peer");
    }
    if (options.reorder_cache) {
        auto replacement = snapshot;
        auto decoy = target;
        decoy.message_id = "unrelated_cached_position";
        decoy.text = "Unrelated position private body";
        decoy.created_at_ms = now - 2000;
        replacement.conversations.front().messages.insert(replacement.conversations.front().messages.begin(), decoy);
        store.apply_sync(replacement);
        store.set_selected_conversation("fixture_peer");
        if (options.refresh_index) {
            model.setData(&store, "fixture_alice");
            for (int row = 0; row < model.rowCount(); ++row) {
                const auto index = model.index(row);
                if (index.data(BubbleMessageModel::MessageIdRole).toString() == "fixture_reply") {
                    reply_index = index;
                    break;
                }
            }
        }
    }
    return {reply_index.data(BubbleMessageModel::ReplyToTextRole).toString(),
            reply_index.data(BubbleMessageModel::ReplyToSenderRole).toString(),
            reply_index.data(BubbleMessageModel::ReplyToColorSeedRole).toString()};
}
void verify_cached_reply_boundaries(const RecurringScheduleSmokeActions& actions) {
    backend::SyncedMessage target;
    target.message_id = "fixture_target";
    target.sender_user_id = "fixture_bob";
    target.text = "Existing cached target body";
    const auto visible = project_cached_reply(target, {.scheduled = false});
    const auto hidden = project_cached_reply(target);
    require(visible.text == QString::fromStdString(target.text) && hidden.text == visible.text &&
                hidden.sender == visible.sender && hidden.sender == "Fixture Bob" &&
                hidden.color_seed == visible.color_seed && hidden.color_seed == "fixture_bob",
            "Hidden cached reply changed visible body/sender/color semantics");
    const auto missing = project_cached_reply(target, {.include_target = false});
    require(missing.text == "Message unavailable" && missing.sender == "Message" && missing.color_seed.isEmpty(),
            "Missing reply target was fabricated or acquired a color seed");
    auto deleted_target = target;
    deleted_target.deleted = true;
    deleted_target.text = "Deleted private body";
    const auto deleted = project_cached_reply(deleted_target);
    require(deleted.text == "Deleted message" && deleted.sender == "Message" && deleted.color_seed.isEmpty(),
            "Deleted hidden reply exposed its body/name/color");
    auto spoiler_target = target;
    spoiler_target.text = "Private spoiler body";
    spoiler_target.formatting.spans.push_back({0, 7, "||"});
    require(project_cached_reply(spoiler_target).text == "Spoiler", "Hidden reply exposed spoiler text");
    auto media_target = target;
    media_target.text.clear();
    media_target.attachment_id = "owned_fixture_attachment";
    media_target.mime_type = "application/pdf";
    media_target.filename = "owned-report.pdf";
    media_target.size_bytes = 12;
    const auto visible_media = project_cached_reply(media_target, {.scheduled = false});
    const auto hidden_media = project_cached_reply(media_target);
    require(!hidden_media.text.isEmpty() && hidden_media.text != "Message unavailable" &&
                hidden_media.text == visible_media.text && hidden_media.sender == visible_media.sender &&
                hidden_media.color_seed == visible_media.color_seed,
            "Hidden media reply changed original preview summary");
    const auto other = project_cached_reply(target, {.target_in_other_peer = true});
    require(other.text == "Message unavailable" && other.sender == "Message" && other.color_seed.isEmpty(),
            "Reply target was resolved through another conversation");
    const auto switched = project_cached_reply(target, {.scheduled = false, .switch_peer = true});
    require(switched.text == "Message unavailable" && switched.sender == "Message" && switched.color_seed.isEmpty(),
            "Stale reply row resolved data after a selected-peer switch");
    const auto channel = project_cached_reply(target, {.peer_kind = "channel"});
    require(channel.text == QString::fromStdString(target.text) && channel.sender == "Fixture Bob" &&
                channel.color_seed == "fixture_peer",
            "Hidden channel reply lost original peer color semantics");
    const auto switched_scope = project_cached_reply(target, {.switch_scope = true});
    require(switched_scope.text == "Message unavailable" && switched_scope.sender == "Message" &&
                switched_scope.color_seed.isEmpty(),
            "Stale reply index resolved data from another account scope");
    const auto stale_position = project_cached_reply(target, {.reorder_cache = true});
    require(stale_position.text == "Message unavailable" && stale_position.sender == "Message" &&
                stale_position.color_seed.isEmpty(),
            "Stale cached reply position exposed another message");
    const auto refreshed = project_cached_reply(target, {.reorder_cache = true, .refresh_index = true});
    require(refreshed.text == QString::fromStdString(target.text) && refreshed.sender == "Fixture Bob" &&
                refreshed.color_seed == "fixture_bob",
            "Reply index was not rebuilt after cache reset");
    QFile output(QDir(actions.evidence).filePath("scheduled-reply-boundaries.json"));
    require(output.open(QIODevice::WriteOnly), "Owned Qt reply boundary record could not be written");
    output.write(QJsonDocument(QJsonObject{{"fixture_only", true},
                                           {"cases", 11},
                                           {"visible_hidden", true},
                                           {"missing", true},
                                           {"deleted", true},
                                           {"spoiler", true},
                                           {"media", true},
                                           {"other_peer", true},
                                           {"peer_switch", true},
                                           {"channel_color", true},
                                           {"account_scope", true},
                                           {"stale_position", true},
                                           {"index_reset", true}})
                     .toJson());
}
void measure_large_cached_reply_lookup(const RecurringScheduleSmokeActions& actions) {
    constexpr int cached_messages = 5000;
    constexpr int query_count = 10000;
    DesktopChatStore store;
    store.set_account_scope("owned/reply-lookup-measurement");
    store.set_current_user("lookup_alice");
    backend::SyncedConversation peer;
    peer.conversation_id = "lookup_peer";
    peer.peer_kind = "user";
    peer.full_snapshot = true;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (int i = 0; i < cached_messages; ++i) {
        backend::SyncedMessage message;
        message.message_id = "cached_" + std::to_string(i);
        message.sender_user_id = "lookup_bob";
        message.text = "Owned cached history";
        message.created_at_ms = now - cached_messages + i;
        peer.messages.push_back(std::move(message));
    }
    backend::SyncedMessage reply;
    reply.message_id = "lookup_reply";
    reply.sender_user_id = "lookup_alice";
    reply.text = "Missing target must remain unavailable";
    reply.reply_to_message_id = "target_missing";
    reply.scheduled = true;
    reply.scheduled_at_ms = now + 86400000;
    reply.created_at_ms = reply.scheduled_at_ms;
    peer.messages.push_back(std::move(reply));
    backend::SyncResult snapshot;
    snapshot.ok = true;
    snapshot.full_snapshot = true;
    snapshot.conversations.push_back(std::move(peer));
    store.apply_sync(snapshot);
    store.set_selected_conversation("lookup_peer");
    BubbleMessageModel model;
    model.setDateSeparatorsEnabled(false);
    model.setScheduledMode(true);
    QElapsedTimer rebuild_timer;
    rebuild_timer.start();
    model.setData(&store, "lookup_alice");
    const auto rebuild_ms = rebuild_timer.elapsed();
    require(model.rowCount() == 1, "Owned large-history reply fixture has unexpected visible rows");
    const auto index = model.index(0);
    QElapsedTimer timer;
    timer.start();
    int unavailable = 0;
    for (int i = 0; i < query_count; ++i) {
        if (index.data(BubbleMessageModel::ReplyToTextRole).toString() == "Message unavailable") {
            ++unavailable;
        }
    }
    const auto elapsed = timer.elapsed();
    require(unavailable == query_count, "Large cached history fabricated a missing reply target");
    QFile output(QDir(actions.evidence).filePath("scheduled-reply-large-history.json"));
    require(output.open(QIODevice::WriteOnly), "Owned reply lookup measurement could not be written");
    output.write(QJsonDocument(QJsonObject{{"fixture_only", true},
                                           {"cached_messages", cached_messages},
                                           {"index_rebuild_ms", rebuild_ms},
                                           {"queries", query_count},
                                           {"unavailable", unavailable},
                                           {"elapsed_ms", elapsed}})
                     .toJson());
}
} // namespace

void verify_recurring_schedule(const RecurringScheduleSmokeActions& actions) {
    require(wait(actions.premium_ready), "Actual account entitlement did not reach the desktop");
    const std::vector<std::pair<int, QString>> labels{
        {86400, "daily"},       {604800, "weekly"},      {1209600, "biweekly"}, {2592000, "monthly"},
        {7862400, "3-monthly"}, {15724800, "6-monthly"}, {31536000, "yearly"}};
    for (const auto& [period, label] : labels) {
        require(native_schedule_repeat_label(period) == label, "Pinned repeat footer label changed");
    }
    require(native_schedule_repeat_label(0).isEmpty() && native_schedule_repeat_label(60).isEmpty(),
            "One-off or nonproduction period acquired a footer label");

    transport::ControlPlaneClient owner;
    transport::ControlPlaneClient recipient;
    require(owner.connect(actions.host, actions.port) && owner.login("alice", "alice_pw", "recurring-ui-owner").ok,
            "Real secondary owner SDK login failed");
    require(recipient.connect(actions.host, actions.port) &&
                recipient.login("bob", "bob_pw", "recurring-ui-recipient").ok,
            "Real recipient SDK login failed");
    const auto peer = actions.store().selected_conversation_id();
    const auto owner_queue = [&] {
        const auto result = owner.list_scheduled_messages(peer);
        require(result.ok, "Actual owner queue read failed");
        return result.messages;
    };
    QJsonArray created;
    const auto open_text = [&](const QString& text, bool stash, const QString& reply = {}, bool formatted = false) {
        actions.prepare_text(text, reply, formatted);
        if (stash) {
            require(actions.stash_text(), "Actual composer exchange did not stash the draft");
        }
        choose(actions.open_send_menu(stash), "Schedule message");
        auto* dialog = page(stash ? "scheduleStashModal" : "scheduleMessageModal");
        require(dialog, "Actual recurring text schedule dialog is missing");
        actions.choose_day(dialog, 1);
        return dialog;
    };
    const QString first_text = "Recurring UI text";
    QPointer<QDialog> first = open_text(first_text, false);
    choose_repeat(first, 1);
    capture(actions, first, "recurring-create");
    const auto initial_due = actions.choose_day(first, 1);
    fixture_command(actions, "revoke");
    submit(first)->click();
    require(wait([&] {
                return first && first->isVisible() && first->findChild<QPushButton*>("dateTimeSubmit")->isEnabled();
            }),
            "A real entitlement denial did not restore the schedule form");
    require(actions.composer_text() == first_text && actions.choose_day(first, -1) == initial_due,
            "A real entitlement denial lost text or selected time");
    require(first->findChild<QPushButton*>("scheduleRepeat")->accessibleName() == "Repeat: Daily",
            "A real entitlement denial lost the selected interval");
    require(owner_queue().empty(), "Denied recurrence changed durable queue");
    capture(actions, first, "recurring-denied-kept");
    fixture_command(actions, "restore");
    submit(first)->click();
    require(wait([&] {
                return (!first || !first->isVisible()) &&
                       find_queued(actions, first_text.toStdString(), 86400).has_value();
            }),
            "Actual text Repeat submit did not reach the service queue");
    const auto original = *find_queued(actions, first_text.toStdString(), 86400);
    created.push_back(
        QJsonObject{{"id", QString::fromStdString(original.message_id)}, {"period", 86400}, {"kind", "text"}});

    QPointer<QDialog> legacy = open_text("Recurring UI old server", false);
    const auto legacy_due = actions.choose_day(legacy, -1);
    choose_repeat(legacy, 2);
    fixture_command(actions, "capability-off");
    submit(legacy)->click();
    require(wait([&] {
                return legacy && legacy->isVisible() && legacy->findChild<QPushButton*>("dateTimeSubmit")->isEnabled();
            }),
            "Old-capability preflight did not retain the native form");
    require(actions.composer_text() == "Recurring UI old server" && actions.choose_day(legacy, -1) == legacy_due &&
                legacy->findChild<QPushButton*>("scheduleRepeat")->accessibleName() == "Repeat: Weekly",
            "Old-capability preflight lost the draft or interval");
    capture(actions, legacy, "recurring-old-server-kept");
    fixture_command(actions, "capability-on");
    legacy->reject();

    const auto reply_target = actions.store().selected_conversation()->messages.front().message_id;
    const auto create_text = [&](const QString& text, int period, int choice, bool stash, bool rich) {
        QPointer<QDialog> dialog =
            open_text(text, stash, rich ? QString::fromStdString(reply_target) : QString(), rich);
        choose_repeat(dialog, choice);
        submit(dialog)->click();
        require(wait([&] {
                    return (!dialog || !dialog->isVisible()) &&
                           find_queued(actions, text.toStdString(), period).has_value();
                }),
                "Recurring reply/formatted/stashed submit did not complete through actual SDK");
        auto message = *find_queued(actions, text.toStdString(), period);
        if (rich) {
            require(message.reply_to_message_id == reply_target && !message.formatting.empty(),
                    "Recurring reply lost actual formatting or target");
        }
        if (stash) {
            require(actions.composer_text() == "Kept visible composer",
                    "Recurring stash ACK changed the kept composer");
        }
        created.push_back(QJsonObject{{"id", QString::fromStdString(message.message_id)},
                                      {"period", period},
                                      {"kind", stash ? "stash" : "formatted-reply"}});
        return message;
    };
    const auto reply = create_text("Recurring UI formatted reply", 604800, 2, false, true);
    const auto stash = create_text("Recurring UI stashed text", 1209600, 3, true, false);
    const auto file_path = QDir(actions.evidence).filePath("recurring-ui.txt");
    QFile source(file_path);
    require(source.open(QIODevice::WriteOnly) && source.write("Actual recurring UI file bytes") > 0,
            "Recurring UI attachment fixture could not be written");
    source.close();
    const auto create_file = [&](bool stashed) {
        const QString caption = stashed ? "Recurring UI stashed attachment" : "Recurring UI attachment";
        actions.prepare_text(caption, {}, false);
        actions.prepare_files({file_path}, stashed);
        if (stashed) {
            choose(actions.open_send_menu(true), "Schedule message");
        } else {
            auto* files = page("sendFilesModal");
            require(files, "Actual file confirmation is missing");
            auto* send = files->findChild<QPushButton*>("sendFilesSend");
            require(send, "Actual file Send button is missing");
            QMetaObject::invokeMethod(send, "customContextMenuRequested", Qt::DirectConnection,
                                      Q_ARG(QPoint, QPoint(1, 1)));
            choose(files->findChild<QMenu*>("sendFilesSendMenu"), "Schedule message");
        }
        QPointer<QDialog> dialog = page(stashed ? "scheduleStashModal" : "sendFilesScheduleModal");
        require(dialog, "Actual recurring attachment scheduler is missing");
        actions.choose_day(dialog, 1);
        choose_repeat(dialog, 4);
        if (stashed) {
            const auto due = actions.choose_day(dialog, -1);
            fixture_command(actions, "revoke-file");
            submit(dialog)->click();
            require(wait([&] {
                        return dialog && dialog->isVisible() &&
                               dialog->findChild<QPushButton*>("dateTimeSubmit")->isEnabled();
                    }),
                    "Failed stashed upload did not restore its actual schedule form");
            require(actions.composer_text() == "Kept visible composer" && actions.choose_day(dialog, -1) == due &&
                        dialog->findChild<QPushButton*>("scheduleRepeat")->accessibleName() == "Repeat: Monthly" &&
                        owner_queue().size() == 4,
                    "Failed stashed upload lost retained bytes/time/period or changed queue");
            capture(actions, dialog, "recurring-stashed-file-denied-kept");
            fixture_command(actions, "restore-file");
        }
        submit(dialog)->click();
        require(wait([&] {
                    return (!dialog || !dialog->isVisible()) &&
                           find_queued(actions, caption.toStdString(), 2592000).has_value();
                }),
                "Recurring configured file did not reach actual service queue");
        const auto message = *find_queued(actions, caption.toStdString(), 2592000);
        require(!message.attachment_id.empty(), "Recurring file lost actual uploaded content");
        require(!recipient.fetch_attachment(message.attachment_id).ok, "Future attachment leaked to recipient");
        created.push_back(QJsonObject{{"id", QString::fromStdString(message.message_id)},
                                      {"period", 2592000},
                                      {"kind", stashed ? "stashed-file" : "file"}});
        return message;
    };
    const auto file = create_file(false);
    const auto stashed_file = create_file(true);
    const auto recipient_queue = recipient.list_scheduled_messages(peer);
    require(queued(actions).size() == 5 && recipient_queue.ok && recipient_queue.messages.empty(),
            "Actual owner queue count or recipient privacy is incorrect");
    record_queue_state(actions, "before");
    actions.open_queue();
    record_queue_state(actions, "after-click");
    const bool queue_opened = wait([&] {
        return chat_messages(actions)->model()->rowCount() >= 5;
    });
    record_queue_state(actions, "after-wait");
    if (!queue_opened) {
        capture(actions, actions.window, "recurring-queue-open-failed");
    }
    require(queue_opened, "Actual owner scheduled history did not open");
    check_footer(actions, original.message_id, 86400);
    capture(actions, actions.window, "recurring-queue-daily");
    const chat::Message* reply_target_message = nullptr;
    for (const auto& message : actions.store().selected_conversation()->messages) {
        if (message.message_id == reply.reply_to_message_id) {
            reply_target_message = &message;
            break;
        }
    }
    require(reply_target_message && !reply_target_message->deleted && !reply_target_message->scheduled,
            "Actual quoted regular-history target is unavailable to the native fixture");
    auto* reply_view = chat_messages(actions);
    require(reply_view && reply_view->model(), "Actual scheduled reply model is unavailable");
    QModelIndex reply_index;
    for (int row = 0; row < reply_view->model()->rowCount(); ++row) {
        const auto index = reply_view->model()->index(row, 0);
        if (index.data(BubbleMessageModel::MessageIdRole).toString().toStdString() == reply.message_id) {
            reply_index = index;
            break;
        }
    }
    require(reply_index.isValid(), "Actual scheduled reply row is not rendered");
    const auto quoted_text = reply_index.data(BubbleMessageModel::ReplyToTextRole).toString();
    const auto quoted_sender = reply_index.data(BubbleMessageModel::ReplyToSenderRole).toString();
    const auto quoted_seed = reply_index.data(BubbleMessageModel::ReplyToColorSeedRole).toString();
    QFile projection(QDir(actions.evidence).filePath("scheduled-reply-projection.json"));
    require(projection.open(QIODevice::WriteOnly), "Actual scheduled reply projection record cannot be written");
    projection.write(
        QJsonDocument(QJsonObject{{"reply_id", QString::fromStdString(reply.message_id)},
                                  {"target_id", QString::fromStdString(reply_target_message->message_id)},
                                  {"target_present", true},
                                  {"target_scheduled", false},
                                  {"expected_text", QString::fromStdString(reply_target_message->text)},
                                  {"expected_sender_id", QString::fromStdString(reply_target_message->sender_user_id)},
                                  {"actual_text", quoted_text},
                                  {"actual_sender_label", quoted_sender},
                                  {"actual_color_seed", quoted_seed}})
            .toJson());
    projection.close();
    require(quoted_text == QString::fromStdString(reply_target_message->text) && !quoted_sender.isEmpty() &&
                quoted_sender != "Message" &&
                quoted_seed == QString::fromStdString(reply_target_message->sender_user_id),
            "Existing regular-history target was lost from scheduled reply preview roles");
    capture(actions, actions.window, "scheduled-reply-resolved");
    verify_cached_reply_boundaries(actions);
    measure_large_cached_reply_lookup(actions);

    actions.select_messages({QString::fromStdString(stash.message_id), QString::fromStdString(file.message_id)});
    require(actions.scheduled_action(QString::fromStdString(stash.message_id), "Reschedule Selected"),
            "Actual batch reschedule action missing");
    QPointer<QDialog> batch = page("rescheduleMessageModal");
    require(batch && !batch->findChild<QPushButton*>("scheduleRepeat"),
            "Batch reschedule changed individual repeat periods");
    actions.choose_day(batch, 2);
    submit(batch)->click();
    require(wait([&] { return !batch || !batch->isVisible(); }), "Actual batch time-only reschedule did not finish");
    require(find_queued(actions, stash.text, 1209600).has_value() &&
                find_queued(actions, file.text, 2592000).has_value(),
            "Batch time-only edit discarded distinct periods");
    actions.clear_selection();

    require(owner.send_pending_message_now(peer, original.message_id).ok, "Actual secondary owner Send Now failed");
    require(wait([&] {
                const auto next = find_queued(actions, original.text, 86400);
                return next && next->message_id != original.message_id && queued(actions).size() == 5;
            }),
            "Production push did not replace delivered occurrence with next queued row");
    const auto next = *find_queued(actions, original.text, 86400);
    check_footer(actions, next.message_id, 86400);
    require(actions.scheduled_action(QString::fromStdString(next.message_id), "Reschedule"),
            "Actual unchanged-period reschedule menu missing");
    QPointer<QDialog> time_only = page("rescheduleMessageModal");
    require(time_only, "Actual unchanged-period date/time dialog missing");
    const auto moved_due = actions.choose_day(time_only, 2);
    submit(time_only)->click();
    require(wait([&] {
                const auto current = find_queued(actions, original.text, 86400);
                return (!time_only || !time_only->isVisible()) && current && current->message_id == next.message_id &&
                       current->scheduled_at_ms == moved_due;
            }),
            "Single-message time-only edit did not preserve its existing interval");
    require(actions.scheduled_action(QString::fromStdString(next.message_id), "Reschedule"),
            "Actual reschedule menu missing");
    QPointer<QDialog> edit = page("rescheduleMessageModal");
    require(edit && edit->findChild<QPushButton*>("scheduleRepeat")->accessibleName() == "Repeat: Daily",
            "Native reschedule did not restore the actual interval");
    choose_repeat(edit, 2);
    capture(actions, edit, "recurring-reschedule");
    actions.choose_day(edit, 2);
    submit(edit)->click();
    require(
        wait([&] { return (!edit || !edit->isVisible()) && find_queued(actions, original.text, 604800).has_value(); }),
        "Native period edit did not reach the actual queued message");
    check_footer(actions, next.message_id, 604800);
    capture(actions, actions.window, "recurring-queue-weekly");
    require(actions.scheduled_action(QString::fromStdString(next.message_id), "Reschedule"),
            "Actual second reschedule menu missing");
    edit = page("rescheduleMessageModal");
    choose_repeat(edit, 0);
    submit(edit)->click();
    require(wait([&] { return (!edit || !edit->isVisible()) && find_queued(actions, original.text, 0).has_value(); }),
            "Native Never did not disable recurrence");
    check_footer(actions, next.message_id, 0);
    require(actions.scheduled_action(QString::fromStdString(next.message_id), "Send Now"),
            "Actual Send Now menu missing");
    require(wait([&] { return queued(actions).size() == 4; }), "Disabled recurrence created another queued copy");
    for (const auto& message : {reply, stash, file, stashed_file}) {
        require(actions.scheduled_action(QString::fromStdString(message.message_id), "Delete"),
                "Actual scheduled Delete menu missing");
        require(wait([&] {
                    for (const auto& current : queued(actions)) {
                        if (current.message_id == message.message_id) {
                            return false;
                        }
                    }
                    return true;
                }),
                "Actual queued delete did not complete");
    }
    require(owner_queue().empty(), "Durable native cancellation left a future occurrence");
    actions.leave_queue();
    actions.prepare_text("Keep multi-file draft", {}, false);
    const auto second_path = QDir(actions.evidence).filePath("recurring-ui-second.txt");
    require(QFile::copy(file_path, second_path), "Second owned file fixture could not be copied");
    actions.prepare_files({file_path, second_path}, false);
    auto* files = page("sendFilesModal");
    require(files && actions.file_count() == 2, "Actual multi-file fixture did not prepare two files");
    auto* send = files->findChild<QPushButton*>("sendFilesSend");
    QMetaObject::invokeMethod(send, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, QPoint(1, 1)));
    choose(files->findChild<QMenu*>("sendFilesSendMenu"), "Schedule message");
    auto* unsupported = page("sendFilesScheduleModal");
    require(unsupported, "Actual unsupported multi-file schedule dialog missing");
    actions.choose_day(unsupported, 1);
    choose_repeat(unsupported, 1);
    submit(unsupported)->click();
    require(unsupported->isVisible() && files->isVisible() && actions.file_count() == 2 && owner_queue().empty(),
            "Unsupported repeated multi-file send lost its draft or uploaded data");
    capture(actions, unsupported, "recurring-multifile-kept");
    unsupported->reject();
    files->reject();
    QFile trace(QDir(actions.evidence).filePath("recurring-ui-trace.json"));
    require(trace.open(QIODevice::WriteOnly), "Recurring native trace could not be written");
    trace.write(QJsonDocument(QJsonObject{{"created", created},
                                          {"production_push", true},
                                          {"entitlement_failure_kept", true},
                                          {"stashed_file_failure_kept", true},
                                          {"legacy_capability_kept", true},
                                          {"final_queue", 0},
                                          {"batch_preserved_periods", true},
                                          {"unchanged_period_preserved", true},
                                          {"footer_labels", 7}})
                    .toJson());
    owner.disconnect();
    recipient.disconnect();
}
} // namespace telegram_like::client::app_desktop
