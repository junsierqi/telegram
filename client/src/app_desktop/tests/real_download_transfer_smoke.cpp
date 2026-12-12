#include "app_desktop/tests/real_download_transfer_smoke.h"

#include "app_desktop/downloads/native_downloads_pane.h"
#include "app_desktop/bubble_list_view.h"
#include "backend/chat_backend.h"
#include "downloads/download_preferences.h"
#include "downloads/download_storage.h"

#include <QApplication>
#include <QDir>
#include <QCursor>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSettings>
#include <QTimer>
#include <QWidget>

#include <array>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <vector>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
bool wait(const std::function<bool()>& ready) {
    if (ready()) {
        return true;
    }
    QEventLoop loop;
    QTimer poll, deadline;
    poll.setInterval(10);
    deadline.setSingleShot(true);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (ready()) {
            loop.quit();
        }
    });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start();
    deadline.start(10000);
    loop.exec();
    return ready();
}
void control(const QString& path, const QJsonObject& value = {}) {
    QSaveFile file(path);
    const auto bytes = QJsonDocument(value).toJson(QJsonDocument::Compact);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit(),
            "The owned transfer control marker could not be written");
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "An expected transfer file is missing");
    return file.readAll();
}
std::string payload(int seed) {
    std::string result(2 * backend::attachment_chunk_max_bytes + 19, '\0');
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] = static_cast<char>((i * 37 + seed) % 256);
    }
    return result;
}
QModelIndex document(BubbleListView* view, const QString& message) {
    require(view, "The actual document timeline is missing");
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto index = view->model()->index(row, 0);
        if (index.data(BubbleMessageModel::MessageIdRole).toString() == message) {
            return index;
        }
    }
    throw std::runtime_error("The original document is missing from the actual timeline");
}
void click_document(BubbleListView* view, const QString& message, bool icon = true) {
    view->scrollTo(document(view, message), QAbstractItemView::PositionAtCenter);
    const auto index = document(view, message);
    QStyleOptionViewItem option;
    option.initFrom(view);
    option.rect = view->visualRect(index);
    const auto* delegate = qobject_cast<BubbleDelegate*>(view->itemDelegate());
    require(delegate, "The actual document delegate is missing");
    const auto card = delegate->attachmentCardRect(option, index);
    require(card.width() > 60 && card.height() == 44, "The actual document control geometry is missing");
    const auto point = card.topLeft() + QPoint(icon ? 22 : 65, 22);
    require(view->viewport()->rect().contains(point), "The real document control is outside the viewport");
    const QPointF global(view->viewport()->mapToGlobal(point));
    QMouseEvent move(QEvent::MouseMove, QPointF(point), global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view->viewport(), &move);
    if (index.data(BubbleMessageModel::DocumentDownloadingRole).toBool()) {
        require(view->viewport()->cursor().shape() == (icon ? Qt::PointingHandCursor : Qt::ArrowCursor),
                "Loading document cursor did not match its icon-only Cancel hit area");
    }
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view->viewport(), &press);
    QApplication::sendEvent(view->viewport(), &release);
}
void verify_document_projection_scope() {
    DesktopChatStore store;
    store.set_account_scope("document-scope-a");
    store.set_current_user("alice");
    backend::MessageResult value;
    value.ok = true;
    value.message_id = "document-message";
    value.attachment_id = "document-attachment";
    value.filename = "scope.bin";
    value.mime_type = "application/octet-stream";
    value.size_bytes = 131091;
    value.sender_user_id = "alice";
    for (const auto* peer : {"one", "two"}) {
        store.ensure_local_conversation(peer, peer, {"alice", "bob"});
        store.apply_sent_message(peer, value);
    }
    store.set_selected_conversation("one");
    BubbleMessageModel model;
    model.setDateSeparatorsEnabled(false);
    model.setData(&store, "alice");
    const auto row = [&] { return model.index(0, 0); };
    const QHash<QString, NativeDocumentTransfer> progress{{"document-attachment", {65536, 131091}}};
    model.set_document_transfers("one", progress);
    require(row().data(BubbleMessageModel::DocumentDownloadingRole).toBool(), "The scoped transfer was not projected");
    store.set_selected_conversation("two");
    model.setData(&store, "alice");
    require(!row().data(BubbleMessageModel::DocumentDownloadingRole).toBool(), "Peer change retained another peer's transfer");
    model.set_document_transfers("one", progress);
    require(!row().data(BubbleMessageModel::DocumentDownloadingRole).toBool(), "Foreign-peer projection became active");
    model.set_document_transfers("two", progress);
    store.set_account_scope("document-scope-b");
    store.set_current_user("alice");
    store.ensure_local_conversation("two", "two", {"alice", "bob"});
    store.apply_sent_message("two", value);
    store.set_selected_conversation("two");
    model.setData(&store, "alice");
    require(model.rowCount() == 1, "The replacement account document fixture is missing");
    require(!row().data(BubbleMessageModel::DocumentDownloadingRole).toBool(), "Same-peer account change retained old transfer");
    model.set_document_transfers("two", progress);
    model.setData(&store, "bob");
    require(!row().data(BubbleMessageModel::DocumentDownloadingRole).toBool(), "Actor change retained old transfer");
    model.setData(nullptr, {});
    require(model.rowCount() == 0, "Account removal retained old document rows");
}
void cancel(NativeDownloadsPane* pane, const QString& id) {
    require(pane && pane->isVisible(), "The actual native download pane is not visible");
    auto* list = pane->findChild<QListWidget*>("downloadHistoryList");
    require(list, "The actual native task list is missing");
    QListWidgetItem* item = nullptr;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->data(Qt::UserRole + 1).toBool() && list->item(i)->data(Qt::UserRole).toString() == id) {
            item = list->item(i);
            break;
        }
    }
    require(item, "The real pending task is missing from the other view");
    const auto point = list->visualItemRect(item).center();
    const QPointF global(list->viewport()->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &press);
    QApplication::sendEvent(list->viewport(), &release);
}
} // namespace
void verify_real_download_transfers(const RealDownloadTransferSmokeActions& a) {
    std::cout << "[qt-platform] " << QGuiApplication::platformName().toStdString() << '\n';
    require(a.provider && !a.output.isEmpty() && !a.peer.isEmpty(), "The real transfer actions are incomplete");
    const QDir root(a.output), files(root.filePath("files"));
    require(QDir().mkpath(files.path()), "The owned transfer output directory is unavailable");
    QSettings settings;
    struct Setting {
        QString key;
        QVariant value;
        bool exists;
    };
    std::array<Setting, 3> original;
    int setting_index = 0;
    for (const auto* key : {downloads::ask_path_key, downloads::directory_mode_key, downloads::custom_directory_key}) {
        original[setting_index++] = {key, settings.value(key), settings.contains(key)};
    }
    const auto cleanup = qScopeGuard([&] {
        QFile release(root.filePath("transfer-release-all"));
        if (release.open(QIODevice::WriteOnly)) {
            release.write("release");
        }
        for (const auto& value : original) {
            if (value.exists) {
                settings.setValue(value.key, value.value);
            } else {
                settings.remove(value.key);
            }
        }
        settings.sync();
    });
    require(downloads::set_ask_path(settings, false) &&
                downloads::set_directory(settings, downloads::DirectoryMode::Custom, files.path()),
            "The isolated actual download destination could not be selected");
    const auto data_a = payload(11), data_b = payload(67);
    const QByteArray bytes_a(data_a.data(), qsizetype(data_a.size()));
    const QByteArray bytes_b(data_b.data(), qsizetype(data_b.size()));
    const auto sent_a = a.provider->send_attachment(a.peer.toStdString(), "Real transfer A", "shared-stream.bin",
                                                    "application/octet-stream", data_a);
    const auto sent_b = a.provider->send_attachment(a.peer.toStdString(), "Real transfer B", "shared-stream.bin",
                                                    "application/octet-stream", data_b);
    require(sent_a.ok && sent_b.ok && sent_a.attachment_id != sent_b.attachment_id,
            "The actual SDK could not upload the two original byte sequences");
    verify_document_projection_scope();
    a.prepare_views();
    require(a.same_owner(), "Archive duplicated the provider/generation/cache or download registry/index");
    const auto index = a.index();
    require(index && index->records().isEmpty(), "The real transfer fixture started with completed history");
    require(downloads::write_selected(files.filePath("shared-stream.bin"), "existing ordinary sentinel").ok(),
            "The ordinary collision sentinel could not be created");
    std::vector<std::pair<QString, QPixmap>> captures;
    const auto snapshot = [&](const QString& name, bool archive) {
        auto* window = a.window(archive);
        require(window, "The real transfer view was lost");
        captures.emplace_back(name, window->grab());
    };
    const auto arm = [&](const QString& name, const std::string& id, qint64 offset = 65536) {
        control(root.filePath("transfer-gate.json"),
                {{"case", name}, {"attachment_id", QString::fromStdString(id)}, {"offset_bytes", double(offset)}});
    };
    const auto entered = [&](const QString& name) {
        return wait([&] { return QFileInfo::exists(root.filePath("transfer-entered-" + name + ".json")); });
    };
    const auto release = [&](const QString& name) { control(root.filePath("transfer-release-" + name)); };
    const auto settled = [&](const downloads::DownloadTask& task) {
        return wait([&] { return a.pending() == 0 && !a.task_exists(task.id, task.owner); });
    };
    const auto current = [&] {
        const auto tasks = a.active();
        require(tasks.size() == 1, "The real transfer is missing or duplicated in the shared queue");
        return tasks.front();
    };
    QPointer<NativeDownloadsPane> primary = a.open(false), archive = a.open(true);
    require(primary && archive, "The two actual download pages could not be opened");
    arm("cross-cancel", sent_a.attachment_id);
    a.close_manager(false);
    click_document(a.timeline(false), QString::fromStdString(sent_a.message_id));
    const auto first = current().id;
    primary = a.open(false);
    require(!first.isEmpty() && entered("cross-cancel"), "The real second bounded response was not held");
    require(wait([&] {
                const auto active = a.active();
                return active.size() == 1 && active.front().received_bytes == 65536 && primary->tasks().size() == 1 &&
                       archive->tasks().size() == 1;
            }),
            "The real first bounded response did not update both views");
    const auto task = current();
    const auto duplicate =
        a.start(true, QString::fromStdString(sent_a.attachment_id), QString::fromStdString(sent_a.message_id), {});
    require(first == duplicate && a.pending() == 1 && primary->tasks().size() == 1 && archive->tasks().size() == 1 &&
                primary->tasks().front().id == archive->tasks().front().id && task.received_bytes == 65536,
            "Root-to-archive ordinary requests did not share one real queue/progress entry");
    require(a.saved_count() == 0 && index->records().isEmpty() &&
                !QFileInfo::exists(files.filePath("shared-stream (2).bin")),
            "The in-flight transfer published output or completed history");
    snapshot("real-download-primary-pending", false);
    snapshot("real-download-archive-pending", true);
    a.close_manager(true);
    const auto message_a = QString::fromStdString(sent_a.message_id);
    const auto projected = [&](bool secondary) {
        const auto row = document(a.timeline(secondary), message_a);
        return row.data(BubbleMessageModel::DocumentDownloadingRole).toBool()
            && row.data(BubbleMessageModel::DocumentReceivedBytesRole).toLongLong() == 65536
            && row.data(BubbleMessageModel::DocumentTotalBytesRole).toLongLong() == 131091;
    };
    require(projected(false) && projected(true), "Both actual bubbles did not display the real shared byte progress");
    click_document(a.timeline(true), message_a, false);
    require(a.active().size() == 1 && projected(true), "Clicking loading document text cancelled or replaced the task");
    snapshot("real-document-archive-progress", true);
    click_document(a.timeline(true), message_a);
    require(!document(a.timeline(false), message_a).data(BubbleMessageModel::DocumentDownloadingRole).toBool()
                && !document(a.timeline(true), message_a).data(BubbleMessageModel::DocumentDownloadingRole).toBool(),
            "Bubble Cancel did not clear both transfer projections");
    snapshot("real-document-archive-cancelled", true);
    archive = a.open(true);
    require(primary->tasks().isEmpty() && archive && archive->tasks().isEmpty(),
            "Cross-window Cancel did not update both actual pages");
    release("cross-cancel");
    require(settled(task) && a.saved_count() == 0 && index->records().isEmpty(),
            "The cancelled in-flight response published a record or leaked a shared task");
    require(files.entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot) == QStringList{"shared-stream.bin"} &&
                read(files.filePath("shared-stream.bin")) == "existing ordinary sentinel",
            "Cancellation left partial/final bytes or modified a preexisting ordinary file");
    require(a.provider->profile_get().ok, "Cross-window Cancel disconnected the account");
    arm("closed-view", sent_a.attachment_id);
    a.start(true, QString::fromStdString(sent_a.attachment_id), QString::fromStdString(sent_a.message_id), {});
    require(entered("closed-view"), "The retained-view response was not held");
    const auto retained = current();
    a.close_manager(true);
    a.close_window(true);
    primary = a.open(false);
    require(primary && primary->tasks().size() == 1, "Closing a view lost the active account download");
    release("closed-view");
    require(settled(retained) && a.saved_count() == 1 && index->records().size() == 1 &&
                read(files.filePath("shared-stream (2).bin")) == bytes_a,
            "A retained hidden view failed to commit its original bytes/history");
    snapshot("real-download-primary-completed", false);
    a.reopen_archive();
    // Normal archive reopening clears a peer already shown in the root. This
    // fixture explicitly uses both presenters to check the same real transfer.
    a.prepare_views();
    archive = a.open(true);
    require(a.same_owner() && archive && archive->rows().size() == 1 && archive->rows().front().file.available,
            "Reopening archive lost shared history or duplicated the runtime");
    snapshot("real-download-archive-completed", true);
    for (bool secondary : {false, true}) {
        const auto row = document(a.timeline(secondary), message_a);
        require(row.data(BubbleMessageModel::DocumentAvailableRole).toBool()
                    && !row.data(BubbleMessageModel::DocumentDownloadingRole).toBool(),
                "The committed document failed to replace transient progress with local availability");
    }
    a.close_manager(true);
    snapshot("real-document-archive-completed", true);
    archive = a.open(true);
    primary = a.open(false);
    arm("second-file", sent_b.attachment_id);
    a.start(false, QString::fromStdString(sent_b.attachment_id), QString::fromStdString(sent_b.message_id), {});
    require(entered("second-file"), "The second actual document response was not held");
    const auto second = current();
    const auto late_cancel = primary->taskCancelRequested;
    release("second-file");
    require(settled(second) && a.saved_count() == 2 && index->records().size() == 2 &&
                read(files.filePath("shared-stream (3).bin")) == bytes_b &&
                read(files.filePath("shared-stream (2).bin")) == bytes_a,
            "Independent view commits overwrote bytes or dropped a durable history row");
    late_cancel(second.id);
    require(a.saved_count() == 2 && index->records().size() == 2 &&
                read(files.filePath("shared-stream (3).bin")) == bytes_b,
            "A stale completed Cancel altered a committed file/history");
    const auto selected = files.filePath("selected.bin");
    require(downloads::write_selected(selected, "selected sentinel").ok(), "The selected sentinel is missing");
    archive = a.open(true);
    arm("selected-cancel", sent_a.attachment_id);
    a.start(false, QString::fromStdString(sent_a.attachment_id), QString::fromStdString(sent_a.message_id), selected);
    require(entered("selected-cancel"), "Selected in-flight output was not held");
    const auto selected_task = current();
    require(!document(a.timeline(true), message_a).data(BubbleMessageModel::DocumentDownloadingRole).toBool()
                && document(a.timeline(true), message_a).data(BubbleMessageModel::DocumentAvailableRole).toBool(),
            "Explicit Save As replaced an ordinary loaded bubble with transfer state");
    cancel(archive, selected_task.id);
    release("selected-cancel");
    require(settled(selected_task) && read(selected) == "selected sentinel" && a.saved_count() == 2 &&
                index->records().size() == 2,
            "Selected cancellation replaced a user file or added false history");
    arm("selected-success", sent_a.attachment_id);
    a.start(false, QString::fromStdString(sent_a.attachment_id), QString::fromStdString(sent_a.message_id), selected);
    require(entered("selected-success"), "Selected successful output was not held");
    const auto selected_success = current();
    require(read(selected) == "selected sentinel", "Save As changed its target before GUI commit");
    release("selected-success");
    require(settled(selected_success) && read(selected) == bytes_a && a.saved_count() == 3 &&
                index->records().size() == 3,
            "Save As failed to commit exact bytes and durable history");
    primary = a.open(false);
    archive = a.open(true);
    require(primary->rows().size() == 2 && archive->rows().size() == 2,
            "The two pages disagree about completed attachment groups");
    snapshot("real-download-primary-history", false);
    snapshot("real-download-archive-history", true);
    const auto final_path = files.filePath("last-selected.bin");
    require(downloads::write_selected(final_path, "last sentinel").ok(), "The last-progress sentinel is missing");
    bool final_cancelled = false;
    std::optional<QString> observer_error;
    QObject completion_witness;
    a.observe(&completion_witness, [&] {
        if (final_cancelled) {
            return;
        }
        const auto tasks = a.active();
        if (tasks.size() != 1 || tasks.front().total_bytes <= 0 ||
            tasks.front().received_bytes != tasks.front().total_bytes) {
            return;
        }
        final_cancelled = true;
        try {
            snapshot("real-download-before-final-cancel", true);
            cancel(archive, tasks.front().id);
        } catch (const std::exception& error) {
            observer_error = QString::fromUtf8(error.what());
        }
    });
    arm("last-progress", sent_a.attachment_id, 131072);
    a.start(false, QString::fromStdString(sent_a.attachment_id), QString::fromStdString(sent_a.message_id), final_path);
    require(entered("last-progress"), "The final real bounded response was not held");
    const auto last = current();
    release("last-progress");
    require(settled(last) && final_cancelled && !observer_error && a.saved_count() == 3 &&
                index->records().size() == 3 && read(final_path) == "last sentinel",
            "Cancellation at final GUI progress published a selected file/history");
    const auto retired_path = files.filePath("retired.bin");
    arm("retired-view", sent_a.attachment_id);
    a.start(true, QString::fromStdString(sent_a.attachment_id), QString::fromStdString(sent_a.message_id),
            retired_path);
    require(entered("retired-view"), "The retiring source view did not have a real in-flight response");
    const auto retiring = current();
    a.retire_owner();
    release("retired-view");
    require(settled(retiring) && a.saved_count() == 3 && index->records().size() == 3 &&
                !QFileInfo::exists(retired_path) && a.provider->profile_get().ok,
            "Retired source view leaked a shared task, published stale output or disconnected the owner");
    const auto names = files.entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
    require(names == QStringList{"last-selected.bin", "selected.bin", "shared-stream (2).bin", "shared-stream (3).bin",
                                 "shared-stream.bin"},
            "A real transfer leaked an owned temporary/final file");
    downloads::LocalDownloadIndex reopened(root.filePath("local-download-index.json"));
    require(reopened.records().size() == 3, "Actual Main history did not survive independent index reload");
    for (const auto& [name, image] : captures) {
        require(!image.isNull() && image.save(root.filePath(name + ".png")),
                "A real transfer capture could not be saved");
    }
    control(root.filePath("real-download-result.json"), {{"attachment_a", QString::fromStdString(sent_a.attachment_id)},
                                                         {"attachment_b", QString::fromStdString(sent_b.attachment_id)},
                                                         {"saved_callbacks", a.saved_count()},
                                                         {"index_records", int(reopened.records().size())},
                                                         {"final_progress_cancelled", final_cancelled},
                                                         {"bubble_progress_cancel_scope", true}});
    std::cout << "[ok] real Main shared root/archive queue/index, symmetric ordinary coalescing, native "
                 "in-flight/final-progress Cancel, retained view, original bytes/collisions, selected sentinel, late "
                 "action and retired-source cleanup\n";
}
} // namespace telegram_like::client::app_desktop
