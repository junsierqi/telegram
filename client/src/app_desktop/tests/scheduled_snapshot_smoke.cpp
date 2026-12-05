#include "app_desktop/tests/scheduled_snapshot_smoke.h"
#include "transport/control_plane_client.h"

#include <QApplication>
#include <QAction>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QWidget>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {
using transport::ControlPlaneClient;
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
bool wait(const std::function<bool()>& condition, int timeout_ms = 8000) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeout_ms) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return condition();
}
QWidget* page(const QString& name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == name && widget->isVisible()) {
            return widget;
        }
    }
    return nullptr;
}
class GatedScheduledClient final : public ControlPlaneClient {
public:
    std::atomic<int> reads{0};
    std::atomic<bool> captured{false};
    std::atomic<bool> timed_out{false};

    void arm() {
        std::lock_guard lock(mutex_);
        armed_ = true;
        released_ = false;
        captured = false;
    }
    void release() {
        std::lock_guard lock(mutex_);
        released_ = true;
        changed_.notify_all();
    }
    backend::ScheduledMessagesResult list_scheduled_messages(const std::string& peer) override {
        ++reads;
        auto result = ControlPlaneClient::list_scheduled_messages(peer);
        std::unique_lock lock(mutex_);
        if (armed_ && result.ok && result.messages.empty()) {
            armed_ = false;
            captured = true;
            if (!changed_.wait_for(lock, std::chrono::seconds(20), [this] { return released_; })) {
                timed_out = true;
            }
        }
        return result;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool armed_ = false;
    bool released_ = false;
};
} // namespace

void verify_scheduled_snapshot(const ScheduledSnapshotSmokeActions& actions) {
    QFile input(QDir(actions.evidence).filePath("scheduled-snapshot-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned schedule snapshot input missing");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    const bool read_failure = config["read_failure"].toBool();
    const bool switch_peer = config["switch_peer"].toBool();
    const std::string peer = "conv_alice_bob";
    auto client = std::make_shared<GatedScheduledClient>();
    const auto release_all = qScopeGuard([client] { client->release(); });
    require(client->connect(actions.host, actions.port) &&
                client->login("alice", "alice_pw", "scheduled-snapshot-native").ok,
            "Real gated schedule SDK failed to sign in");
    std::string navigation_peer;
    if (switch_peer) {
        require(read_failure, "Navigation recovery requires the typed first-read failure");
        const auto opened = client->open_direct_conversation(client->user_id());
        require(opened.ok && !opened.conversation.conversation_id.empty(), "Real Saved Messages open failed");
        navigation_peer = opened.conversation.conversation_id;
        require(client->send_message(navigation_peer, "Scheduled read recovery navigation").ok,
                "Real Saved Messages navigation sentinel failed");
    }
    actions.bind_provider(client);
    if (switch_peer) {
        auto select_peer = [&](const std::string& id) {
            auto* list = actions.window->findChild<QListWidget*>("chatList");
            require(list, "Actual native chat list missing");
            for (int index = 0; index < list->count(); ++index) {
                auto* item = list->item(index);
                if (item->data(Qt::UserRole).toString() == QString::fromStdString(id)) {
                    list->setCurrentItem(item);
                    list->itemClicked(item);
                    return;
                }
            }
            throw std::runtime_error("Actual native navigation peer row missing");
        };
        auto record_navigation = [&](const char* stage) {
            QFile output(QDir(actions.evidence).filePath("scheduled-retry-navigation.json"));
            require(output.open(QIODevice::WriteOnly), "Native navigation trace failed");
            QJsonObject value{{"stage", stage},
                              {"reads", client->reads.load()},
                              {"pending", actions.read_pending()},
                              {"ready", actions.snapshot_ready()},
                              {"navigation_peer", QString::fromStdString(navigation_peer)}};
            output.write(QJsonDocument(value).toJson());
        };
        require(wait([&] { return client->reads == 1 && !actions.read_pending() && !actions.snapshot_ready(); }),
                "Actual typed scheduled read failure did not finish before navigation");
        record_navigation("failed-before-leave");
        select_peer(navigation_peer);
        require(wait([&] { return actions.snapshot_ready(); }), "Actual Saved Messages snapshot did not load");
        const auto reads_away = client->reads.load();
        QElapsedTimer backoff;
        backoff.start();
        require(wait([&] { return backoff.elapsed() >= 2000; }), "Navigation backoff wait did not finish");
        require(client->reads == reads_away, "Inactive failed peer issued a background retry");
        record_navigation("inactive-backoff-elapsed");
        select_peer(peer);
        record_navigation("returned-needs-snapshot");
        const bool recovered = wait([&] { return actions.snapshot_ready(); });
        record_navigation(recovered ? "recovered-on-normal-return" : "failed-on-normal-return");
        require(recovered, "Native revisit did not recover a failed scheduled snapshot after backoff");
        require(client->reads == reads_away + 1, "Normal revisit did not perform exactly one new read");
    } else {
        require(wait([&] { return client->reads >= (read_failure ? 2 : 1) && actions.snapshot_ready(); }),
                "Initial scheduled snapshot did not load/retry");
    }

    QJsonArray cases;
    auto trace = [&](const QString& stage, qint64 due = 0) {
        QFile file(QDir(actions.evidence).filePath("scheduled-snapshot-trace.json"));
        require(file.open(QIODevice::WriteOnly), "Schedule snapshot trace file failed");
        QJsonObject value{{"stage", stage},
                          {"actor", QString::fromStdString(client->user_id())},
                          {"read_pending", actions.read_pending()},
                          {"snapshot_ready", actions.snapshot_ready()},
                          {"uploads_idle", actions.uploads_idle()},
                          {"queue_visible", actions.queue_visible()},
                          {"queue_active", actions.queue_active()},
                          {"reads", client->reads.load()},
                          {"expected_due_ms", due},
                          {"cases", cases}};
        file.write(QJsonDocument(value).toJson());
    };

    for (const auto& mode : {QStringLiteral("text"), QStringLiteral("animation"), QStringLiteral("video-file")}) {
        require(!actions.queue_active() && !actions.read_pending(),
                "Scheduled case did not start in ordinary idle chat");
        const auto before = client->ControlPlaneClient::list_scheduled_messages(peer);
        require(before.ok && before.messages.empty(), "Owned queue was not clean before gate");
        const int reads_before = client->reads.load();
        client->arm();
        const auto release_case = qScopeGuard([client] { client->release(); });
        actions.refresh();
        require(wait([&] { return client->captured.load(); }) && actions.read_pending(),
                "Actual pre-commit empty snapshot was not pending");
        trace(mode + "-old-empty-held");

        const bool animation = mode == "animation";
        const bool text = mode == "text";
        const auto filename = "scheduled-snapshot-" + mode + (text ? ".txt" : ".mp4");
        const auto path = QDir(actions.evidence).filePath(filename);
        QFile source(path);
        const auto content = text ? QByteArray("Actual scheduled snapshot upload bytes") : actions.video;
        require(!content.isEmpty() && source.open(QIODevice::WriteOnly) && source.write(content) == content.size(),
                "Owned scheduled upload fixture could not be written");
        source.close();
        actions.send_file(path, animation, "**Review** " + mode);
        require(wait([] { return page("sendFilesModal") != nullptr; }), "Actual native file confirmation missing");
        QPointer<QWidget> confirmation = page("sendFilesModal");
        auto* send = confirmation->findChild<QPushButton*>("sendFilesSend");
        require(send, "Actual native file Send missing");
        QMetaObject::invokeMethod(send, "customContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, QPoint(1, 1)));
        auto* menu = confirmation->findChild<QMenu*>("sendFilesSendMenu");
        require(menu && menu->isVisible(), "Actual file send menu missing");
        QAction* schedule = nullptr;
        for (auto* action : menu->actions()) {
            if (action->text() == "Schedule message") {
                schedule = action;
            }
        }
        require(schedule, "Actual native scheduling action missing");
        menu->close();
        schedule->trigger();
        require(page("sendFilesScheduleModal"), "Actual date picker missing");
        const auto due = actions.set_tomorrow();
        require(due > QDateTime::currentMSecsSinceEpoch() + 10000, "Actual date picker did not collect a future time");
        trace(mode + "-future-intent", due);
        require(actions.submit_silent(), "Actual schedule Send without sound action missing");
        backend::ScheduledMessagesResult committed;
        require(wait([&] {
                    if (page("sendFilesModal") || !actions.uploads_idle()) {
                        return false;
                    }
                    committed = client->ControlPlaneClient::list_scheduled_messages(peer);
                    return committed.ok && committed.messages.size() == 1 && actions.uploads_idle();
                }),
                "Actual scheduled upload did not commit/finish its UI ACK");
        const auto queued = committed.messages.front();
        require(queued.scheduled && queued.silent && queued.scheduled_at_ms == due &&
                    queued.text == ("Review " + mode).toStdString() && queued.formatting.spans.size() == 1 &&
                    queued.formatting.spans.front().offset == 0 && queued.formatting.spans.front().length == 6 &&
                    queued.formatting.spans.front().tags == "**" && !queued.attachment_id.empty(),
                "Actual configured schedule/silent/caption fields changed");
        if (animation) {
            require(media::is_gifv(queued.document_media, queued.mime_type) && queued.document_media->width == 64 &&
                        queued.document_media->height == 32 && queued.document_media->duration_ms == 1000,
                    "Actual animation metadata changed");
        } else if (!text) {
            require(media::is_sent_as_file(queued.document_media) && queued.mime_type == "video/mp4",
                    "Actual video-file presentation changed");
        } else {
            require(!queued.document_media, "Plain scheduled file gained media metadata");
        }
        require(actions.read_pending() && !actions.queue_visible(),
                "Old held empty snapshot was bypassed or a synthetic queue item was injected");
        trace(mode + "-committed-force-pending", due);
        client->release();
        require(wait([&] { return actions.queue_visible() && actions.snapshot_ready(); }) && !client->timed_out,
                "Pending force did not fetch/show the actual committed scheduled record");
        require(client->reads.load() == reads_before + 2, "Forced snapshot invalidation spawned duplicate reads");
        cases.append(QJsonObject{{"mode", mode},
                                 {"message_id", QString::fromStdString(queued.message_id)},
                                 {"attachment_id", QString::fromStdString(queued.attachment_id)},
                                 {"due_ms", due},
                                 {"held_empty", true},
                                 {"race_reads", 2}});
        trace(mode + "-latest-queue-visible", due);

        actions.open_queue();
        require(wait([&] { return actions.queue_active() && actions.snapshot_ready(); }) &&
                    actions.select_message(queued.message_id),
                "Actual scheduled record did not render/select in the native queue");
        QElapsedTimer paint;
        paint.start();
        require(wait([&] { return paint.elapsed() >= 220; }), "Native queue selection did not settle");
        require(actions.window && actions.window->grab().save(
                                      QDir(actions.evidence).filePath("scheduled-snapshot-" + mode + "-queue.png")),
                "Actual scheduled queue frame failed");
        actions.send_now();
        require(wait([&] {
                    const auto remaining = client->ControlPlaneClient::list_scheduled_messages(peer);
                    return remaining.ok && remaining.messages.empty() && actions.snapshot_ready();
                }),
                "Actual native Send Now did not clean the durable queue");
        actions.leave_queue();
        require(wait([&] { return !actions.queue_active() && !actions.queue_visible() && actions.snapshot_ready(); }),
                "Actual ordinary chat did not recover after queue cleanup");
        trace(mode + "-sent-now", due);
    }
}
} // namespace telegram_like::client::app_desktop
