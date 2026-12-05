#include "app_desktop/tests/recurring_schedule_smoke.h"

#include "app_desktop/bubble_list_view.h"
#include "chat/chat_store.h"
#include "transport/control_plane_client.h"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSaveFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QThread>

#include <stdexcept>
#include <optional>
#include <vector>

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
    auto* view = actions.window->findChild<BubbleListView*>();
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
    actions.open_queue();
    require(wait([&] { return actions.window->findChild<BubbleListView*>()->model()->rowCount() >= 5; }),
            "Actual owner scheduled history did not open");
    check_footer(actions, original.message_id, 86400);
    capture(actions, actions.window, "recurring-queue-daily");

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
