#include "app_desktop/tests/photo_album_forward_smoke.h"

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_local_passcode.h"
#include "chat/chat_store.h"

#include <QAction>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMenu>
#include <QPixmap>
#include <QThread>
#include <QWidget>
#include <algorithm>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <unordered_set>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
bool wait_for(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 30000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return predicate();
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Owned forward file unavailable");
    return file.readAll();
}
chat::ChatStore disk(const PhotoAlbumForwardSmokeActions& actions) {
    const auto sealed = read(actions.cache_path());
    require(!sealed.trimmed().startsWith('{'), "Forward snapshot was not protected");
    auto clear = open_local_cache(sealed, actions.cache_key());
    require(clear.has_value(), "Forward snapshot authentication failed");
    std::istringstream input(clear->toStdString());
    clear_local_passcode_key(*clear);
    chat::ChatStore result;
    require(result.load_from_stream(input), "Forward snapshot graph decode failed");
    return result;
}
std::optional<chat::PendingPhotoAlbumForward> pending(const chat::ChatStore& store) {
    for (const auto& room : store.conversation_view()) {
        for (const auto& row : room.messages) {
            if (row.send_forward_source) {
                return store.pending_photo_album_forward(room.conversation_id, row.message_id);
            }
        }
    }
    return {};
}
bool failed(const chat::ChatStore& store) {
    const auto intent = pending(store);
    if (!intent) {
        return false;
    }
    std::size_t count = 0;
    for (const auto& room : store.conversation_view()) {
        for (const auto& row : room.messages) {
            if (row.send_request_id == intent->request_id) {
                if (row.delivery_state != "failed") {
                    return false;
                }
                ++count;
            }
        }
    }
    return count == intent->parts.size();
}
bool frames_match(const PhotoAlbumForwardSmokeActions& actions, const std::vector<std::string>& identifiers,
        int photo_offset = 0, BubbleListView* source_view = nullptr,
        bool media_album = false, bool videos_only = false) {
    auto* view = source_view ? source_view : actions.host->findChild<BubbleListView*>("chatMessages");
    if (!view || !view->model() || identifiers.empty()) {
        return false;
    }
    std::unordered_set<std::string> seen;
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto index = view->model()->index(row, 0);
        auto group = index.data(BubbleMessageModel::PhotoGroupRole).toList();
        if (group.empty()) {
            group.push_back(QVariantMap{{"id", index.data(BubbleMessageModel::MessageIdRole)},
                {"frame", index.data(BubbleMessageModel::ThumbnailRole)},
                {"video", index.data(BubbleMessageModel::AttachmentMimeRole).toString() == "video/mp4"},
                {"duration_ms", index.data(BubbleMessageModel::VideoDurationRole)}});
        }
        for (const auto& value : group) {
            const auto item = value.toMap();
            const auto identifier = item.value("id").toString().toStdString();
            const auto found = std::find(identifiers.begin(), identifiers.end(), identifier);
            if (found == identifiers.end()) {
                continue;
            }
            const auto frame = item.value("frame").value<QPixmap>();
            if (frame.isNull() || !seen.insert(identifier).second) {
                return false;
            }
            const auto photo_index = static_cast<std::size_t>(found - identifiers.begin()) + photo_offset;
            const auto image = frame.toImage();
            const bool video = media_album && (videos_only || photo_index % 2 == 1);
            if (item.value("video").toBool() != video) {
                return false;
            }
            if (video) {
                if (item.value("duration_ms").toLongLong() != 1000 || image.width() <= 0 || image.height() <= 0) {
                    return false;
                }
                continue;
            }
            const auto expected = photo_index % 2 == 0 ? QColor(220, 40, 60) : QColor(20, 100, 210);
            if (image.pixelColor(image.width() / 2, image.height() / 2) != expected) {
                return false;
            }
        }
    }
    return seen.size() == identifiers.size();
}
QAction* action(QMenu* menu, const QString& name) {
    require(menu, "Forward outbox menu unavailable");
    for (auto* item : menu->actions()) {
        if (item->objectName() == name) {
            return item;
        }
    }
    throw std::runtime_error("Forward outbox action unavailable");
}
void write(const QDir& folder, const QString& phase, const QJsonObject& result) {
    QFile file(folder.filePath("album-forward-" + phase + ".json"));
    const auto bytes = QJsonDocument(result).toJson(QJsonDocument::Indented);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Forward proof write failed");
}
void capture(const PhotoAlbumForwardSmokeActions& actions, const QDir& folder, const QString& name) {
    require(wait_for([&] {
        auto* toast = actions.host->findChild<QLabel*>("nativeToast");
        return !toast || !toast->isVisible();
    }), "Transient forward feedback did not settle");
    qApp->processEvents(QEventLoop::AllEvents, 20);
    require(actions.host->grab().save(folder.filePath(name)), "Forward page capture failed");
}

void require_independent_source_absent(const chat::ChatStore& store, const QJsonObject& config) {
    if (!config.value("independent_source").toBool()) {
        return;
    }
    for (const auto& room : store.conversation_view()) {
        if (room.conversation_id == config.value("source").toString().toStdString()) {
            for (const auto& row : room.messages) {
                require(!config.value("ordered_ids").toArray().contains(QString::fromStdString(row.message_id)),
                    "Captured source imported into ordinary live or protected history");
            }
        }
    }
}
} // namespace

void verify_photo_album_forward(const PhotoAlbumForwardSmokeActions& actions) {
    const QDir folder(actions.evidence);
    const auto config = QJsonDocument::fromJson(read(folder.filePath("album-forward-input.json"))).object();
    const auto phase = config.value("phase").toString();
    const auto scenario = config.value("case").toString();
    const bool media_album = config.value("media_album").toBool();
    const bool videos_only = config.value("videos_only").toBool();
    if (phase == "first") {
        actions.sign_in();
    } else {
        require(phase == "restore", "Unknown forward process phase");
        actions.restore();
    }
    require(wait_for([&] { return actions.ready() && QFileInfo::exists(actions.cache_path()); }),
        "Native forward account/capability/cache unavailable");
    if (phase == "first") {
        actions.select_peer(config.value("source").toString().toStdString());
        const bool independent_source = config.value("independent_source").toBool();
        if (independent_source) {
            actions.open_source(config);
        }
        std::vector<std::string> source_ids;
        for (const auto& item : config.value("ordered_ids").toArray()) {
            source_ids.push_back(item.toString().toStdString());
        }
        require(wait_for([&] {
            return frames_match(actions, source_ids, 0, independent_source
                ? dynamic_cast<BubbleListView*>(actions.source_view()) : nullptr, media_album, videos_only);
        }),
            "Actual original source photo pixels unavailable before forwarding");
        if (media_album) {
            capture(actions, folder, "album-forward-source.png");
        }
        if (independent_source) {
            auto* view = dynamic_cast<BubbleListView*>(actions.source_view());
            require(view && view->model(), "Independent source view disappeared");
            bool located = false;
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                const auto index = view->model()->index(row, 0);
                const auto members = index.data(BubbleMessageModel::PhotoGroupRole).toList();
                if (std::any_of(members.begin(), members.end(), [&](const auto& member) {
                        return member.toMap().value("id").toString().toStdString() == source_ids.front();
                    })) {
                    view->scrollTo(index, QAbstractItemView::PositionAtCenter);
                    located = true;
                    break;
                }
            }
            require(located, "Independent source album row not found for capture");
            qApp->processEvents(QEventLoop::AllEvents, 20);
            require(view->grab().save(folder.filePath("album-forward-independent-source.png")),
                "Actual independent source pixels capture failed");
        }
        if (!independent_source) {
            auto independent = disk(actions);
            const auto destination = config.value("destination").toString().toStdString();
            const auto local = independent.add_pending_text_send(destination, "Existing original comment");
            const auto comment = independent.pending_text_send(destination, local);
            require(comment.has_value(), "Rollback control comment unavailable");
            std::vector<std::string> sources;
            for (const auto& item : config.value("ordered_ids").toArray()) {
                sources.push_back(item.toString().toStdString());
            }
            const auto source = config.value("source").toString().toStdString();
            chat::PhotoAlbumForwardSourceSnapshot captured{
                independent.account_scope(), independent.current_user_id(), source, {}};
            if (media_album) {
                for (const auto& peer : independent.conversation_view()) {
                    if (peer.conversation_id == source) {
                        for (const auto& row : peer.messages) {
                            if (std::find(sources.begin(), sources.end(), row.message_id) != sources.end()) {
                                captured.messages.push_back(row);
                            }
                        }
                    }
                }
            }
            const auto rollback = media_album
                ? independent.add_pending_media_album_forward(captured, destination, {}, *comment)
                : independent.add_pending_photo_album_forward(source, sources, destination, {}, *comment);
            require(rollback && independent.rollback_pending_photo_album_forward(*rollback),
                "Group admission rollback failed");
            const auto kept = independent.pending_text_send(destination, local);
            require(kept && kept->request_id == comment->request_id && kept->text == comment->text
                && kept->options == comment->options
                && !independent.pending_photo_album_forward(destination, rollback->parts.front().local_message_id),
                "Group admission rollback changed a pre-existing text operation");
        }
        if (config.value("media_forward_refusal").toBool()) {
            actions.send(config);
            require(!pending(actions.store()) && !pending(disk(actions)),
                "Refused media forwarding retained a pending operation");
            require(!config.value("media_quiet_refusal").toBool() || actions.draft_kept(),
                "Unsupported quiet media forwarding changed its staged draft");
            capture(actions, folder, "album-forward-refused.png");
            write(folder, phase, {{"media_forward_refused", true}});
            return;
        }
        if (scenario == "offline" || scenario == "remove") {
            actions.disconnect();
        }
        if (scenario == "cache") {
            const auto original = read(actions.cache_path());
#ifdef Q_OS_WIN
            const auto path = actions.cache_path();
            const auto relative = folder.relativeFilePath(QFileInfo(path).canonicalFilePath());
            require(!QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../"),
                "Forward snapshot fault escaped owned root");
            const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            require(handle != INVALID_HANDLE_VALUE, "Owned forward snapshot blocker unavailable");
            try {
                actions.send(config);
            } catch (...) {
                CloseHandle(handle);
                throw;
            }
            CloseHandle(handle);
#else
            throw std::runtime_error("Owned cache refusal fixture requires Windows");
#endif
            require(!pending(actions.store()) && actions.draft_kept() && read(actions.cache_path()) == original,
                "Cache refusal retained group or replaced protected snapshot");
            write(folder, phase, {{"cache_refused", true}});
            return;
        }
        actions.send(config);
        actions.select_peer(config.value("destination").toString().toStdString());
        actions.newer_draft();
        if (scenario == "closed" || scenario == "batch-retry") {
            if (scenario == "closed") {
                require(pending(actions.store()).has_value(), "Closed-window fixture missed the in-flight operation");
                qApp->setQuitOnLastWindowClosed(false);
                require(actions.host->close() && !actions.host->isVisible(), "Actual initiating window did not close");
            }
            require(wait_for([&] { return !pending(actions.store()); }) && !pending(disk(actions)),
                "Retained native operation failed after close or recipient retry");
            require(scenario != "closed" || !actions.host->isVisible(), "Late completion reopened the closed window");
            QJsonArray identifiers;
            for (const auto& room : actions.store().conversation_view()) {
                for (const auto& row : room.messages) {
                    if (room.conversation_id == config.value("destination").toString().toStdString()
                            && !row.deleted && row.sender_user_id == "u_alice" && !row.grouped_id.empty()) {
                        identifiers.push_back(QString::fromStdString(row.message_id));
                    }
                }
            }
            require(identifiers.size() == config.value("count").toInt(), "Retained native canonical group missing");
            write(folder, phase, {{"message_ids", identifiers}, {"closed_owner", scenario == "closed"},
                {"same_process_recipient_retry", scenario == "batch-retry"}});
            return;
        }
        if (scenario == "cancel") {
            const auto intent = pending(actions.store());
            require(intent.has_value(), "Immediate whole-group cancellation target missing");
            auto* menu = actions.open_menu(intent->parts.front().local_message_id);
            action(menu, "removeTextOutboxAction")->trigger();
            menu->close();
            require(wait_for(actions.idle) && !pending(actions.store()) && !pending(disk(actions)),
                "Late text completion resurrected removed group");
            require(actions.composer_text() == "Newer forward draft", "Cancellation replaced newer draft");
            QElapsedTimer feedback;
            feedback.start();
            while (feedback.elapsed() < 250) {
                qApp->processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(5);
            }
            const auto* toast = actions.host->findChild<QLabel*>("nativeToast");
            require(!toast || !toast->text().contains("Could not confirm this forwarded album"),
                "Cancelled forward published a stale Retry error");
            write(folder, phase, {{"cancelled_before_group", true}});
            return;
        }
        require(wait_for([&] { return failed(actions.store()); }), "Native complete group was not retained failed");
        const auto intent = pending(actions.store());
        require(intent && pending(disk(actions)) == intent, "Original native group was not durably retained");
        require_independent_source_absent(actions.store(), config);
        require_independent_source_absent(disk(actions), config);
        require(intent->media_album == media_album
            && intent->options.silent == config.value("silent").toBool()
            && intent->parts.size() == static_cast<std::size_t>(config.value("count").toInt()),
            "Native original member count changed");
        require(actions.composer_text() == "Newer forward draft", "Late failure replaced newer draft");
        std::vector<std::string> local_ids;
        for (const auto& part : intent->parts) {
            local_ids.push_back(part.local_message_id);
        }
        require(wait_for([&] { return frames_match(actions, local_ids, 0, nullptr, media_album, videos_only); }),
            "Native pending reference thumbnails differ from source photo pixels");
        capture(actions, folder, "album-forward-pending.png");
        write(folder, phase, {{"request_id", QString::fromStdString(intent->request_id)},
            {"comment_key", intent->comment ? QString::fromStdString(intent->comment->request_id) : QString()},
            {"comment_confirmed", actions.store().photo_album_forward_ready(*intent)},
            {"protected_original_verified", true},
            {"pending_pixels_verified", true},
            {"source_not_imported", config.value("independent_source").toBool()},
            {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        return;
    }
    const auto original = pending(actions.store());
    require(original && original->media_album == media_album && failed(actions.store()),
        "Fresh GUI failed to restore original typed failed group");
    const bool retry_comment = scenario == "comment-retry";
    require(!retry_comment || original->comment.has_value(), "Comment Retry control has no original comment");
    auto* menu = actions.open_menu(retry_comment ? original->comment->local_message_id : original->parts.back().local_message_id);
    const bool remove = scenario == "remove";
    auto* trigger = action(menu, remove ? "removeTextOutboxAction" : retry_comment ? "retryTextSendAction" : "retryPhotoAlbumForwardAction");
    require(trigger->isEnabled() && menu->grab().save(folder.filePath("album-forward-retry-menu.png")),
        "Native whole group retry/remove unavailable");
    actions.newer_draft();
    trigger->trigger();
    if (!remove) {
        trigger->trigger();
    }
    menu->close();
    require(wait_for([&] { return !pending(actions.store()); }), "Native whole group retry/remove did not finish");
    require(!pending(disk(actions)), "Settled group remained pending on disk");
    require_independent_source_absent(actions.store(), config);
    require_independent_source_absent(disk(actions), config);
    require(actions.composer_text() == "Newer forward draft", "Late forward replaced newer draft");
    QJsonArray identifiers;
    std::vector<std::string> canonical_ids;
    for (const auto& room : actions.store().conversation_view()) {
        for (const auto& row : room.messages) {
            if (room.conversation_id == original->conversation_id && !row.deleted
                    && row.sender_user_id == original->sender_user_id && !row.grouped_id.empty()
                    && row.grouped_id != original->grouped_id && row.attachment_id != "pending") {
                // The destination fixture has no other albums before this operation.
                identifiers.push_back(QString::fromStdString(row.message_id));
                canonical_ids.push_back(row.message_id);
            }
        }
    }
    require(remove ? identifiers.empty() : identifiers.size() == config.value("visible_count").toInt(static_cast<int>(original->parts.size())),
        "Native canonical result group/member mapping changed");
    if (!remove && !canonical_ids.empty()) {
        require(wait_for([&] { return frames_match(actions, canonical_ids, config.value("photo_offset").toInt(),
            nullptr, media_album, videos_only); }),
            "Native canonical forward thumbnails differ from original photo pixels");
        if (media_album) {
            std::vector<std::string> videos;
            for (const auto& peer : actions.store().conversation_view()) {
                for (const auto& row : peer.messages) {
                    if (std::find(canonical_ids.begin(), canonical_ids.end(), row.message_id) != canonical_ids.end()
                            && row.document_media && row.mime_type == "video/mp4") {
                        videos.push_back(row.message_id);
                    }
                }
            }
            if (!videos.empty()) {
                require(static_cast<bool>(actions.exercise_video), "Grouped forwarding player action unavailable");
                actions.exercise_video(videos.front());
                if (videos.back() != videos.front()) {
                    actions.exercise_video(videos.back());
                }
            }
        }
    }
    capture(actions, folder, "album-forward-restored.png");
    write(folder, phase, {{"request_id", QString::fromStdString(original->request_id)},
        {"message_ids", identifiers}, {"actual_retry", !remove}, {"whole_remove", remove},
        {"canonical_pixels_verified", !remove},
        {"source_not_imported", config.value("independent_source").toBool()},
        {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
}
} // namespace telegram_like::client::app_desktop
