#include "app_desktop/tests/photo_album_outbox_smoke.h"

#include "app_desktop/accounts/account_cache.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_local_passcode.h"
#include "chat/chat_store.h"

#include <QAction>
#include <QAbstractButton>
#include <QApplication>
#include <QColor>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QLabel>
#include <QPixmap>
#include <QThread>
#include <QWidget>
#include <algorithm>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace telegram_like::client::app_desktop {
namespace {
constexpr auto peer = "conv_alice_bob";
constexpr auto newer_draft = "Newer album composer draft";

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
    require(file.open(QIODevice::ReadOnly), "Owned album file unavailable");
    return file.readAll();
}

void write_json(const QDir& folder, const QString& name, const QJsonObject& value) {
    QFile file(folder.filePath(name));
    const auto bytes = QJsonDocument(value).toJson(QJsonDocument::Indented);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Album proof write failed");
}

std::optional<chat::PendingPhotoAlbumSend> pending(const chat::ChatStore& store) {
    for (const auto& room : store.conversation_view()) {
        for (const auto& message : room.messages) {
            if (room.conversation_id == peer && message.send_album_size > 0 && !message.deleted) {
                return store.pending_photo_album_send(peer, message.message_id);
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
        for (const auto& message : room.messages) {
            if (message.send_request_id == intent->request_id) {
                if (message.delivery_state != "failed") {
                    return false;
                }
                ++count;
            }
        }
    }
    return count == intent->parts.size();
}

chat::ChatStore disk_store(const PhotoAlbumOutboxSmokeActions& actions) {
    const auto sealed = read(actions.cache_path());
    require(!sealed.trimmed().startsWith('{'), "Native album metadata was saved without protection");
    auto plaintext = open_local_cache(sealed, actions.cache_key());
    require(plaintext.has_value(), "Native protected metadata authentication failed");
    std::istringstream input(plaintext->toStdString());
    clear_local_passcode_key(*plaintext);
    chat::ChatStore result;
    require(result.load_from_stream(input), "Native protected album metadata decode failed");
    return result;
}

QJsonArray body_hashes(const PhotoAlbumOutboxSmokeActions& actions, const chat::PendingPhotoAlbumSend& intent) {
    auto bodies = read_prepared_photo_album_bodies(actions.cache_path(), intent.account_scope, intent, actions.cache_key());
    require(bodies && bodies->size() == intent.parts.size(), "Native complete protected original bytes missing");
    QJsonArray result;
    for (auto& body : *bodies) {
        result.push_back(QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex()));
        clear_local_passcode_key(body);
    }
    return result;
}

QAction* action(QMenu* menu, const QString& name) {
    require(menu, "Native album menu unavailable");
    for (auto* item : menu->actions()) {
        if (item->objectName() == name) {
            return item;
        }
    }
    throw std::runtime_error("Actual album Retry/Remove action missing");
}

void describe_frames(const PhotoAlbumOutboxSmokeActions& actions, const std::vector<std::string>& identifiers) {
    QJsonArray expected;
    for (const auto& identifier : identifiers) {
        expected.push_back(QString::fromStdString(identifier));
    }
    QJsonArray views;
    auto* first = actions.host->findChild<BubbleListView*>();
    for (auto* view : actions.host->findChildren<BubbleListView*>()) {
        QJsonArray frames;
        if (view->model()) {
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                for (const auto& value : view->model()->index(row, 0).data(BubbleMessageModel::PhotoGroupRole).toList()) {
                    const auto item = value.toMap();
                    const auto frame = item.value("frame").value<QPixmap>();
                    const auto image = frame.toImage();
                    frames.push_back(QJsonObject{{"id", item.value("id").toString()},
                        {"width", frame.width()}, {"height", frame.height()},
                        {"color", image.isNull() ? QString() : image.pixelColor(
                            image.width() / 2, image.height() / 2).name(QColor::HexArgb)}});
                }
            }
        }
        views.push_back(QJsonObject{{"view", view->objectName()}, {"unnamed_lookup", view == first},
            {"rows", view->model() ? view->model()->rowCount() : -1}, {"frames", frames}});
    }
    const QJsonObject report{{"expected_ids", expected}, {"views", views}};
    write_json(QDir(actions.evidence), "photo-album-frame-diagnostic.json", report);
    std::cerr << "[album-frame-diagnostic] " << QJsonDocument(report).toJson(QJsonDocument::Compact).constData() << '\n';
}

bool frames_match(const PhotoAlbumOutboxSmokeActions& actions, const std::vector<std::string>& identifiers,
        bool bounded = false) {
    static bool described = false;
    if (!described) {
        describe_frames(actions, identifiers);
        described = true;
    }
    auto* view = actions.host->findChild<BubbleListView*>("chatMessages");
    if (!view || !view->model() || identifiers.empty()) {
        return false;
    }
    std::unordered_set<std::string> seen;
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto model_index = view->model()->index(row, 0);
        auto group = model_index.data(BubbleMessageModel::PhotoGroupRole).toList();
        if (group.empty()) {
            group.push_back(QVariantMap{{"id", model_index.data(BubbleMessageModel::MessageIdRole)},
                {"frame", model_index.data(BubbleMessageModel::ThumbnailRole)},
                {"video", model_index.data(BubbleMessageModel::AttachmentMimeRole).toString() == "video/mp4"},
                {"duration_ms", model_index.data(BubbleMessageModel::VideoDurationRole)}});
        }
        for (const auto& value : group) {
            const auto item = value.toMap();
            const auto identifier = item.value("id").toString().toStdString();
            const auto found = std::find(identifiers.begin(), identifiers.end(), identifier);
            if (found == identifiers.end()) {
                continue;
            }
            const auto frame = item.value("frame").value<QPixmap>();
            if (frame.isNull() || (bounded && (frame.width() > 512 || frame.height() > 512))
                    || !seen.insert(identifier).second) {
                return false;
            }
            const auto index = static_cast<int>(found - identifiers.begin());
            const auto image = frame.toImage();
            if (item.value("video").toBool()) {
                if (item.value("duration_ms").toLongLong() != 1000 || image.width() <= 0 || image.height() <= 0) {
                    return false;
                }
                continue;
            }
            if (image.pixelColor(image.width() / 2, image.height() / 2)
                    != QColor((40 + index * 15) % 256, 90 + index * 7, 180 - index * 8)) {
                return false;
            }
        }
    }
    return seen.size() == identifiers.size();
}

void capture_settled(const PhotoAlbumOutboxSmokeActions& actions, const QDir& folder, const QString& name) {
    require(wait_for([&] {
        auto* toast = actions.host->findChild<QLabel*>("nativeToast");
        return !toast || !toast->isVisible();
    }), "Transient feedback did not settle before album capture");
    qApp->processEvents(QEventLoop::AllEvents, 20);
    require(actions.host->grab().save(folder.filePath(name)), "Settled native album capture failed");
}

// Explicit fault: deny replacement of one existing owned snapshot only.
class SnapshotBlocker final {
public:
    SnapshotBlocker(const QDir& folder, const QString& path) {
        const auto relative = folder.relativeFilePath(QFileInfo(path).canonicalFilePath());
        require(!QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../"),
            "Album snapshot fault escaped owned test root");
#ifdef Q_OS_WIN
        handle_ = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        require(handle_ != INVALID_HANDLE_VALUE, "Owned album snapshot blocker unavailable");
#else
        throw std::runtime_error("Owned snapshot blocker requires Windows");
#endif
    }
    ~SnapshotBlocker() {
#ifdef Q_OS_WIN
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
#endif
    }
    SnapshotBlocker(const SnapshotBlocker&) = delete;
    SnapshotBlocker& operator=(const SnapshotBlocker&) = delete;
private:
#ifdef Q_OS_WIN
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#endif
};
std::vector<chat::Message> split_rows(const chat::ChatStore& store, bool pending_only) {
    std::vector<chat::Message> result;
    for (const auto& room : store.conversation_view()) {
        if (room.conversation_id != peer) {
            continue;
        }
        for (const auto& message : room.messages) {
            if (!message.deleted && message.filename.starts_with("album-source-")
                    && (!pending_only || !message.send_request_id.empty())) {
                result.push_back(message);
            }
        }
    }
    return result;
}

bool fixture_video(const QJsonObject& config, int index) {
    return config.value("media_album").toBool() && (config.contains("video_indices")
        ? config.value("video_indices").toArray().contains(index)
        : config.value("videos_only").toBool() || index % 2 == 1);
}

void verify_batch_member(const chat::Message& row, const QJsonObject& config) {
    if (!config.value("media_batch").toBool()) {
        return;
    }
    const int index = QString::fromStdString(row.filename).mid(13).section('.', 0, 0).toInt();
    const bool video = fixture_video(config, index);
    require(row.mime_type == (video ? "video/mp4" : "image/png"), "Batch member MIME changed");
    require(video ? media::is_regular_album_video(row.document_media, row.mime_type)
            && row.document_media->width == 128 && row.document_media->height == 72
            && row.document_media->duration_ms == 1000 : !row.document_media,
        "Batch member document attributes changed");
}

void remove_split_sources(const QDir& folder, const QJsonObject& config, int count) {
    for (int index = 0; index < count; ++index) {
        require(QFile::remove(folder.filePath("album-source-" + QString::number(index)
            + (fixture_video(config, index) ? ".mp4" : ".png"))), "Split original source removal failed");
    }
}

void exercise_batch_videos(const PhotoAlbumOutboxSmokeActions& actions,
        const std::vector<chat::Message>& rows, const QJsonObject& config) {
    if (!config.value("media_batch").toBool()) {
        return;
    }
    std::vector<const chat::Message*> videos;
    for (const auto& row : rows) {
        verify_batch_member(row, config);
        if (media::is_regular_album_video(row.document_media, row.mime_type)) {
            videos.push_back(&row);
        }
    }
    std::sort(videos.begin(), videos.end(), [](const auto* first, const auto* second) {
        const auto index = [](const auto* row) {
            return QString::fromStdString(row->filename).mid(13).section('.', 0, 0).toInt();
        };
        return index(first) < index(second);
    });
    require(!videos.empty() && static_cast<bool>(actions.exercise_video), "Batch video/player action missing");
    std::vector<const chat::Message*> selected{videos.front(), videos.back()};
    const auto boundary = std::find_if(videos.begin(), videos.end(), [](const auto* row) {
        return QString::fromStdString(row->filename).mid(13).section('.', 0, 0).toInt() >= 10;
    });
    if (boundary != videos.end()) {
        selected.push_back(*boundary);
    }
    std::unordered_set<std::string> exercised;
    QJsonArray ids;
    for (const auto* row : selected) {
        if (exercised.insert(row->message_id).second) {
            actions.exercise_video(row->message_id);
            ids.push_back(QString::fromStdString(row->message_id));
        }
    }
    write_json(QDir(actions.evidence), "media-batch-playback-samples.json", {{"message_ids", ids},
        {"video_count", static_cast<int>(videos.size())}, {"sampling", "first,last,first-at-or-after10"}});
}

void verify_split(const PhotoAlbumOutboxSmokeActions& actions, const QDir& folder,
        const QJsonObject& config) {
    const auto phase = config.value("phase").toString();
    const auto scenario = config.value("case").toString();
    const int count = config.value("count").toInt();
    const bool direct = scenario == "direct" || scenario == "direct-stash";
    require(count == 11 || count == 12 || count == 20, "Unknown native split count");
    if (phase == "first") {
        actions.primary_sign_in();
    } else {
        require(phase == "restore" || phase == "replay", "Unknown split recovery phase");
        actions.restore();
    }
    require(wait_for([&] { return actions.logged_in() && actions.store().current_user_id() == "u_alice"
        && actions.media_ready() && QFileInfo::exists(actions.cache_path()); }), "Split account/cache unavailable");
    if (phase == "first" && scenario == "cache-save-failure") {
        const auto before = read(actions.cache_path());
        {
            SnapshotBlocker blocked(folder, actions.cache_path());
            actions.send(count, false);
        }
        require(split_rows(actions.store(), true).empty() && actions.sheet_kept()
            && read(actions.cache_path()) == before, "Refused split admission lost prepared state or published rows");
        QDirIterator files(actions.cache_path() + ".pending-media", {"send-*.bin"},
            QDir::Files, QDirIterator::Subdirectories);
        require(!files.hasNext(), "Refused split admission retained a newly published body");
        require(actions.host->grab().save(folder.filePath("photo-album-split-cache-error.png")), "Split cache capture failed");
        write_json(folder, "photo-album-first.json", {{"cache_save_failed", true},
            {"prepared_sheet_kept", true}, {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        return;
    }
    if (phase == "first") {
        if (!direct) {
            actions.disconnect_provider();
        }
        actions.send(count, scenario == "stash" || scenario == "direct-stash");
        require(direct ? split_rows(actions.store(), true).size() == static_cast<std::size_t>(count) : wait_for([&] {
            const auto rows = split_rows(actions.store(), true);
            return rows.size() == static_cast<std::size_t>(count)
                && std::all_of(rows.begin(), rows.end(), [](const auto& row) { return row.delivery_state == "failed"; });
        }), "Offline split did not retain every original member");
        const auto rows = split_rows(actions.store(), true);
        require(split_rows(disk_store(actions), true).size() == rows.size(), "Split metadata was not durably saved");
        QJsonArray members;
        std::vector<std::string> local_ids;
        std::map<std::string, std::vector<QByteArray>> album_bodies;
        std::map<std::string, int> sizes;
        for (const auto& row : rows) {
            verify_batch_member(row, config);
            QByteArray body;
            if (row.send_album_size > 0) {
                const auto intent = actions.store().pending_photo_album_send(peer, row.message_id);
                require(intent.has_value(), "Split album original intent missing");
                if (!album_bodies.contains(intent->request_id)) {
                    const auto original = read_prepared_photo_album_bodies(actions.cache_path(),
                        actions.store().account_scope(), *intent, actions.cache_key());
                    require(original.has_value(), "Split album protected original bytes unavailable");
                    album_bodies.emplace(intent->request_id, *original);
                }
                body = album_bodies.at(intent->request_id).at(row.send_album_index);
            } else {
                const auto intent = actions.store().pending_attachment_send(peer, row.message_id);
                require(intent && row.grouped_id.empty()
                    && (config.value("media_batch").toBool() || row.mime_type == "image/png"),
                    "Split tail is not an independent typed attachment");
                const auto original = read_prepared_attachment_body(actions.cache_path(),
                    actions.store().account_scope(), *intent, actions.cache_key());
                require(original.has_value(), "Split tail protected original bytes unavailable");
                body = *original;
            }
            ++sizes[row.send_request_id];
            local_ids.push_back(row.message_id);
            members.push_back(QJsonObject{{"local_id", QString::fromStdString(row.message_id)},
                {"request_id", QString::fromStdString(row.send_request_id)},
                {"grouped_id", QString::fromStdString(row.grouped_id)},
                {"filename", QString::fromStdString(row.filename)},
                {"mime_type", QString::fromStdString(row.mime_type)},
                {"text", QString::fromStdString(row.text)}, {"bold", !row.formatting.spans.empty()},
                {"body_sha256", QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex())}});
            clear_local_passcode_key(body);
        }
        for (auto& [request, bodies] : album_bodies) {
            for (auto& body : bodies) {
                clear_local_passcode_key(body);
            }
        }
        require(sizes.size() == 2, "Split must retain two source-sized operations");
        for (const auto& [request, size] : sizes) {
            require(size == 10 || size == count - 10, "Split operation exceeded source boundary");
        }
        require(wait_for([&] { return frames_match(actions, local_ids, true); }),
            "Split pending original frames, including independent tail, differ");
        remove_split_sources(folder, config, count);
        require(actions.composer_text() == newer_draft, "Split admission replaced newer draft");
        if (direct) {
            require(wait_for([&] {
                const auto unfinished = split_rows(actions.store(), true);
                const auto current = split_rows(actions.store(), false);
                std::vector<std::string> confirmed;
                std::vector<std::string> expected;
                for (const auto& row : current) {
                    if (row.send_request_id.empty()) {
                        confirmed.push_back(row.filename);
                    }
                }
                for (int index = 10; index < count; ++index) {
                    expected.push_back("album-source-" + std::to_string(index) + ".png");
                }
                // A dropped ACK leaves the first group uncertain locally.
                // Its actual commit is checked by the service driver; only the
                // later successful operation is confirmed in this GUI process.
                return unfinished.size() == 10 && confirmed == expected
                    && std::all_of(unfinished.begin(), unfinished.end(), [&](const auto& row) {
                        return row.delivery_state == "failed" && row.send_request_id == rows.front().send_request_id;
                    });
            }), "Initial ordered split did not leave only the uncertain first operation");
        }
        require(actions.composer_text() == newer_draft, "Initial split completion replaced the newer draft");
        capture_settled(actions, folder, "photo-album-split-pending.png");
        write_json(folder, "photo-album-first.json", {{"members", members}, {"operation_count", 2},
            {"original_sources_removed", true}, {"pending_pixels_verified", true},
            {"direct_partial_completion", direct},
            {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        return;
    }
    auto rows = split_rows(actions.store(), true);
    require(rows.size() == static_cast<std::size_t>(phase == "restore" ? count : 10),
        "Fresh split process did not retain exactly unfinished original operations");
    std::vector<std::string> local_ids;
    for (const auto& row : rows) {
        local_ids.push_back(row.message_id);
    }
    require(wait_for([&] { return frames_match(actions, local_ids, true); }), "Fresh split original preview pixels differ");
    std::unordered_set<std::string> retried;
    QJsonArray keys;
    for (const auto& row : rows) {
        if (!retried.insert(row.send_request_id).second) {
            continue;
        }
        auto* menu = actions.open_menu(row.message_id);
        auto* retry = action(menu, row.send_album_size > 0 ? "retryPhotoAlbumSendAction" : "retryAttachmentSendAction");
        require(retry->isEnabled(), "Split original retry is disabled");
        retry->trigger();
        retry->trigger();
        menu->close();
        require(wait_for([&] {
            const auto pending = split_rows(actions.store(), true);
            return std::none_of(pending.begin(), pending.end(), [&](const auto& current) {
                return current.send_request_id == row.send_request_id && current.delivery_state != "failed";
            });
        }), "Split retry did not settle its original operation");
        keys.push_back(QString::fromStdString(row.send_request_id));
    }
    const auto remaining = split_rows(actions.store(), true);
    if (phase == "restore" && config.value("expect_lost_first").toBool(true)) {
        require(remaining.size() == 10 && split_rows(disk_store(actions), true).size() == 10,
            "Lost first album reply did not preserve only its original pending group");
        require(std::all_of(remaining.begin(), remaining.end(), [&](const auto& row) {
            return row.send_request_id == rows.front().send_request_id && row.delivery_state == "failed";
        }), "Partial completion left wrong or mixed pending operation");
        capture_settled(actions, folder, "photo-album-split-partial.png");
    } else {
        require(remaining.empty() && split_rows(disk_store(actions), true).empty(), "Replayed split remained pending");
        const auto complete = split_rows(actions.store(), false);
        std::vector<std::string> ids;
        QJsonArray canonical;
        for (const auto& row : complete) {
            require(row.attachment_id != "pending", "Final split includes a placeholder");
            ids.push_back(row.message_id);
            canonical.push_back(QString::fromStdString(row.message_id));
        }
        require(ids.size() == static_cast<std::size_t>(count)
            && std::unordered_set<std::string>(ids.begin(), ids.end()).size() == ids.size(), "Split canonical mapping duplicated or incomplete");
        require(wait_for([&] { return frames_match(actions, ids); }), "Canonical split/tail original pixels differ");
        exercise_batch_videos(actions, complete, config);
        QDirIterator files(actions.cache_path() + ".pending-media", {"send-*.bin"}, QDir::Files, QDirIterator::Subdirectories);
        require(!files.hasNext(), "Completed split retained original body containers");
        capture_settled(actions, folder, "photo-album-split-complete.png");
        write_json(folder, "photo-album-final.json", {{"message_ids", canonical}, {"canonical_pixels_verified", true}});
    }
    require(actions.composer_text() == newer_draft, "Recovered split completion replaced the newer draft");
    write_json(folder, "photo-album-" + phase + ".json", {{"retried_keys", keys},
        {"remaining_count", static_cast<int>(remaining.size())}, {"pending_pixels_verified", true},
        {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
}
void verify_scheduled_split(const PhotoAlbumOutboxSmokeActions& actions, const QDir& folder,
        const QJsonObject& config) {
    const auto phase = config.value("phase").toString();
    const auto scenario = config.value("case").toString();
    const auto due = config.value("scheduled_at_ms").toVariant().toLongLong();
    const int count = config.value("count").toInt();
    require(due > 0 && (count == 11 || count == 12 || count == 20), "Invalid scheduled split fixture");
    const auto originals = [&] {
        auto rows = split_rows(actions.store(), true);
        std::erase_if(rows, [](const auto& row) { return !row.message_id.starts_with("local_"); });
        return rows;
    };
    const auto canonical = [&] {
        auto rows = split_rows(actions.store(), false);
        std::erase_if(rows, [](const auto& row) { return row.attachment_id == "pending"; });
        std::sort(rows.begin(), rows.end(), [](const auto& first, const auto& second) {
            const auto index = [](const auto& row) {
                return QString::fromStdString(row.filename).mid(13).section('.', 0, 0).toInt();
            };
            return index(first) < index(second);
        });
        return rows;
    };
    const auto show_history = [&](bool scheduled) {
        const auto active = [&] {
            auto* title = actions.host->findChild<QLabel*>("chatHeaderTitle");
            return title && title->text() == "Scheduled Messages";
        };
        if (active() != scheduled) {
            auto* button = actions.host->findChild<QAbstractButton*>(scheduled ? "composerScheduled" : "chatInfoBtn");
            require(button && button->isVisible(), "Scheduled split history navigation unavailable");
            button->click();
            require(wait_for([&] { return active() == scheduled; }), "Scheduled split history navigation failed");
        }
    };
    if (phase == "first") {
        actions.primary_sign_in();
    } else {
        require(phase == "recover" || phase == "due", "Unknown scheduled split phase");
        actions.restore();
    }
    require(wait_for([&] { return actions.logged_in() && actions.media_ready()
        && QFileInfo::exists(actions.cache_path()); }), "Scheduled split account/cache unavailable");
    if (phase == "first") {
        const auto before = read(actions.cache_path());
        std::ostringstream before_model;
        require(disk_store(actions).save_to_stream(before_model), "Initial split cache diagnostic unavailable");
        if (scenario == "offline") {
            actions.disconnect_provider();
        }
        if (scenario == "cache") {
            SnapshotBlocker blocked(folder, actions.cache_path());
            actions.send(count, false);
        } else {
            actions.send(count, scenario == "stash");
        }
        if (scenario == "cache" || scenario == "old-cap" || scenario == "cancel") {
            const bool media_cancel = config.value("media_batch").toBool() && scenario == "cancel";
            if (media_cancel) {
                require(wait_for([&] {
                    const auto* draft = actions.store().local_draft(peer);
                    return draft && !draft->dirty && draft->draft.text == "Album caption retained"
                        && draft->draft.reply_to_message_id == "msg_1";
                }), "Cancelled media split did not acknowledge its exact retained draft");
            }
            std::ostringstream after_model;
            require(disk_store(actions).save_to_stream(after_model), "Refused split cache diagnostic unavailable");
            write_json(folder, "photo-album-refusal-diagnostic.json", {
                {"original_count", static_cast<int>(originals().size())},
                {"canonical_count", static_cast<int>(canonical().size())},
                {"sheet_kept", actions.sheet_kept()}, {"cache_unchanged", read(actions.cache_path()) == before},
                {"before_model", QString::fromStdString(before_model.str())},
                {"after_model", QString::fromStdString(after_model.str())}});
            require(originals().empty() && canonical().empty() && actions.sheet_kept()
                && actions.composer_text() == "Album caption retained",
                    "Refused scheduled split changed original admission or input");
            if (scenario == "cache") {
                require(read(actions.cache_path()) == before, "Denied split cache replacement changed original bytes");
            } else {
                auto initial = QJsonDocument::fromJson(QByteArray::fromStdString(before_model.str())).object();
                auto current = QJsonDocument::fromJson(QByteArray::fromStdString(after_model.str())).object();
                const auto initial_drafts = initial.take("local_drafts");
                const auto current_drafts = current.take("local_drafts");
                require(initial == current, "Cancelled/unsupported split changed non-draft durable state");
                if (initial_drafts != current_drafts) {
                    const auto entries = current_drafts.toObject().value("entries").toArray();
                    require(entries.size() == 1, "Refused split changed unrelated local drafts");
                    const auto draft = entries.first().toObject();
                    if (media_cancel) {
                        require(draft.value("conversation_id").toString() == peer
                            && draft.value("text").toString() == "Album caption retained"
                            && draft.value("reply_to_message_id").toString() == "msg_1"
                            && !draft.value("dirty").toBool(), "Cancelled media split lost its acknowledged local draft");
                    } else {
                        require(draft.value("conversation_id").toString() == peer
                            && draft.value("text").toString() == "Album caption retained"
                            && draft.value("reply_to_message_id").toString() == "msg_1"
                            && draft.value("dirty").toBool(), "Refused split failed to preserve prepared local draft");
                    }
                }
            }
            QDirIterator containers(actions.cache_path() + ".pending-media", {"send-*.bin"},
                QDir::Files, QDirIterator::Subdirectories);
            require(!containers.hasNext(), "Refused scheduled split retained a new body container");
            capture_settled(actions, folder, "photo-album-split-refusal.png");
            write_json(folder, "photo-album-first.json", {{"refused", true}, {"case", scenario}});
            return;
        }
        const auto rows = originals();
        require(rows.size() == static_cast<std::size_t>(count), "Scheduled split did not admit all originals first");
        const auto disk = disk_store(actions);
        require(split_rows(disk, true).size() == rows.size(), "Scheduled split original metadata not durable");
        std::map<std::string, std::vector<QByteArray>> bodies;
        std::unordered_set<std::string> keys;
        QJsonArray members;
        for (const auto& row : rows) {
            verify_batch_member(row, config);
            QByteArray body;
            backend::MessageSendOptions options;
            if (row.send_album_size) {
                const auto intent = actions.store().pending_photo_album_send(peer, row.message_id);
                require(intent.has_value(), "Scheduled split group original missing");
                options = intent->options;
                if (!bodies.contains(intent->request_id)) {
                    const auto content = read_prepared_photo_album_bodies(actions.cache_path(),
                        intent->account_scope, *intent, actions.cache_key());
                    require(content.has_value(), "Scheduled split protected group body missing");
                    bodies.emplace(intent->request_id, *content);
                }
                body = bodies.at(intent->request_id)[row.send_album_index];
            } else {
                const auto intent = actions.store().pending_attachment_send(peer, row.message_id);
                require(intent.has_value(), "Scheduled singleton original missing");
                options = intent->options;
                const auto content = read_prepared_attachment_body(actions.cache_path(),
                    actions.store().account_scope(), *intent, actions.cache_key());
                require(content.has_value(), "Scheduled singleton protected body missing");
                body = *content;
            }
            require(options.scheduled_at_ms == due && !options.schedule_repeat_period
                && options.silent == config.value("silent").toBool() && options.reply_to_message_id == "msg_1",
                "Scheduled split changed original date/options");
            keys.insert(row.send_request_id);
            members.push_back(QJsonObject{{"local_id", QString::fromStdString(row.message_id)},
                {"request_id", QString::fromStdString(row.send_request_id)},
                {"filename", QString::fromStdString(row.filename)}, {"text", QString::fromStdString(row.text)},
                {"mime_type", QString::fromStdString(row.mime_type)},
                {"bold", !row.formatting.spans.empty()}, {"group_size", row.send_album_size},
                {"scheduled_at_ms", due}, {"singleton_scheduled", row.scheduled},
                {"body_sha256", QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex())}});
        }
        require(keys.size() == 2, "Scheduled split did not use two independent operations");
        write_json(folder, "photo-album-split-original.json", {{"members", members}, {"scheduled_at_ms", due}});
        remove_split_sources(folder, config, count);
        require(wait_for([&] {
            const auto pending = originals();
            return std::all_of(pending.begin(), pending.end(), [](const auto& row) { return row.delivery_state == "failed"; });
        }), "Scheduled split worker did not settle originals");
        const auto remaining = originals();
        const int expected = scenario == "offline" ? count : scenario == "lost-first" ? 10 : 0;
        require(remaining.size() == static_cast<std::size_t>(expected)
            && actions.composer_text() == newer_draft, "Scheduled split completion lost original state/newer input");
        if (!remaining.empty()) {
            capture_settled(actions, folder, "photo-album-split-pending.png");
            write_json(folder, "photo-album-first.json", {{"remaining_count", expected},
                {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
            return;
        }
    } else if (phase == "recover") {
        require(!originals().empty(), "Scheduled split recovery lost every original");
        while (!originals().empty()) {
            const auto row = originals().front();
            require(row.scheduled_at_ms == due && row.delivery_state == "failed",
                    "Restored scheduled split original changed date/state");
            show_history(row.scheduled);
            auto* menu = actions.open_menu(row.message_id);
            auto* retry = action(menu, row.send_album_size ? "retryPhotoAlbumSendAction" : "retryAttachmentSendAction");
            require(retry->isEnabled() && menu->grab().save(folder.filePath("photo-album-split-retry-menu.png")),
                    "Scheduled split original Retry unavailable");
            retry->trigger();
            retry->trigger();
            menu->close();
            require(wait_for([&] {
                const auto current = originals();
                return std::none_of(current.begin(), current.end(), [&](const auto& value) {
                    return value.send_request_id == row.send_request_id;
                });
            }), "Scheduled split original Retry failed to settle");
        }
    }
    require(wait_for([&] {
        const auto rows = canonical();
        return rows.size() == static_cast<std::size_t>(count)
            && std::all_of(rows.begin(), rows.end(), [&](const auto& row) {
                return phase == "due" ? !row.scheduled && !row.scheduled_at_ms
                    : row.scheduled && row.scheduled_at_ms == due;
            });
    }), "Scheduled split canonical queue/due composition missing");
    show_history(phase != "due");
    QJsonArray identifiers;
    std::vector<std::string> ids;
    for (const auto& row : canonical()) {
        identifiers.push_back(QString::fromStdString(row.message_id));
        ids.push_back(row.message_id);
    }
    require(wait_for([&] { return frames_match(actions, ids); }), "Scheduled split canonical original frames missing");
    exercise_batch_videos(actions, canonical(), config);
    capture_settled(actions, folder, phase == "due" ? "photo-album-split-due.png" : "photo-album-split-queue.png");
    write_json(folder, "photo-album-" + phase + ".json", {{"message_ids", identifiers},
        {"remaining_count", 0}, {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
}

void verify_scheduled_album(const PhotoAlbumOutboxSmokeActions& actions, const QDir& folder,
        const QJsonObject& config) {
    const auto phase = config.value("phase").toString();
    const auto due = config.value("scheduled_at_ms").toVariant().toLongLong();
    const auto count = config.value("count").toInt();
    const bool media_album = config.value("media_album").toBool();
    const bool recovering = phase == "recover";
    const bool pending_restart = config.value("pending_restart").toBool();
    require(due > 0 && (count == 2 || count == 10), "Invalid scheduled native album configuration");
    if (phase == "first") {
        actions.primary_sign_in();
    } else {
        require(phase == "due" || (media_album && pending_restart && recovering),
            "Unknown scheduled album phase");
        actions.restore();
    }
    require(wait_for([&] { return actions.logged_in() && actions.media_ready()
        && QFileInfo::exists(actions.cache_path()); }), "Scheduled album account/cache unavailable");
    const auto rows = [&] {
        std::vector<chat::Message> result;
        for (const auto& room : actions.store().conversation_view()) {
            for (const auto& row : room.messages) {
                if (room.conversation_id == peer && !row.deleted
                        && row.filename.starts_with("album-source-") && row.attachment_id != "pending") {
                    result.push_back(row);
                }
            }
        }
        return result;
    };
    const auto source_path = [&](int index) {
        const bool video = media_album && (config.value("videos_only").toBool() || index % 2 == 1);
        return folder.filePath("album-source-" + QString::number(index) + (video ? ".mp4" : ".png"));
    };
    QJsonObject saved_original;
    std::string key;
    if (media_album && phase != "first") {
        saved_original = QJsonDocument::fromJson(read(folder.filePath("photo-album-original.json"))).object();
        key = saved_original.value("request_id").toString().toStdString();
        require(!key.empty() && saved_original.value("scheduled_at_ms").toVariant().toLongLong() == due,
            "Restored scheduled media lost original request or time");
        for (int index = 0; index < count; ++index) {
            require(!QFileInfo::exists(source_path(index)), "Restored scheduled media still has its source file");
        }
    }
    if (phase == "first" || recovering) {
        if (phase == "first") {
            actions.send(count, config.value("case").toString() == "stash");
            const auto control = config.value("schedule_control").toString();
            if (control == "cancel" || control == "old-capability") {
                require(!pending(actions.store()) && rows().empty() && actions.sheet_kept(),
                    "Refused scheduled album changed original selection or sent rows");
                capture_settled(actions, folder, "photo-album-scheduled-refusal.png");
                write_json(folder, "photo-album-first.json", {{"refused", true}, {"control", control}});
                return;
            }
        }
        const auto original = pending(actions.store());
        require(original && original->options.scheduled_at_ms == due
            && original->parts.size() == static_cast<std::size_t>(count),
            "Scheduled album original intent/date was not captured");
        if (recovering) {
            require(failed(actions.store()) && original->request_id == key,
                "Fresh client did not retain the original failed scheduled media operation");
        }
        key = original->request_id;
        const auto hashes = body_hashes(actions, *original);
        if (recovering) {
            require(hashes == saved_original.value("body_sha256").toArray()
                && saved_original.value("first_client_pid").toDouble() != QCoreApplication::applicationPid(),
                "Fresh client changed original scheduled bodies or reused the old process");
            std::vector<std::string> locals;
            for (const auto& part : original->parts) {
                locals.push_back(part.local_message_id);
            }
            require(wait_for([&] { return frames_match(actions, locals, true); }),
                "Fresh client failed to decode protected scheduled media previews");
        }
        require(wait_for([&] { return !pending(actions.store()) || failed(actions.store()); }),
            "Scheduled album did not settle or retain failure");
        if (media_album && phase == "first") {
            if (pending_restart) {
                require(failed(actions.store()), "Owned lost scheduled acknowledgement did not retain failure");
                std::vector<std::string> locals;
                for (const auto& part : original->parts) {
                    locals.push_back(part.local_message_id);
                }
                require(wait_for([&] { return frames_match(actions, locals, true); }),
                    "Original scheduled pending media previews unavailable");
            }
            for (int index = 0; index < count; ++index) {
                require(QFile::remove(source_path(index)), "Scheduled media source removal failed");
            }
        }
        if (media_album && pending_restart && phase == "first") {
            const auto on_disk = pending(disk_store(actions));
            require(on_disk && on_disk->request_id == key && on_disk->options.scheduled_at_ms == due
                && on_disk->parts.size() == original->parts.size(),
                "Failed scheduled original/time was not durable before process replacement");
            for (std::size_t index = 0; index < original->parts.size(); ++index) {
                require(on_disk->parts[index].mime_type == original->parts[index].mime_type
                    && on_disk->parts[index].document_media == original->parts[index].document_media
                    && on_disk->parts[index].body_key == original->parts[index].body_key,
                    "Protected scheduled original changed typed identity on disk");
            }
            require(actions.composer_text() == newer_draft, "Scheduled failure replaced newer composer draft");
            capture_settled(actions, folder, "photo-album-scheduled-pending.png");
            auto* menu = actions.open_menu(original->parts.back().local_message_id);
            require(action(menu, "retryPhotoAlbumSendAction")->isEnabled()
                && menu->grab().save(folder.filePath("photo-album-retry-menu.png")),
                "Failed scheduled media Retry menu unavailable");
            menu->close();
            write_json(folder, "photo-album-original.json", {{"request_id", QString::fromStdString(key)},
                {"scheduled_at_ms", due}, {"body_sha256", hashes}, {"newer_composer_kept", true},
                {"first_client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
            write_json(folder, "photo-album-first.json", {{"request_id", QString::fromStdString(key)},
                {"pending_restart", true}, {"protected_cache_verified", true}, {"original_sources_removed", true},
                {"body_sha256", hashes}, {"scheduled_at_ms", due},
                {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
            return;
        }
        if (pending(actions.store())) {
            require(recovering || config.value("lost_reply").toBool(), "Unexpected scheduled album failure");
            capture_settled(actions, folder, "photo-album-scheduled-retry.png");
            auto* menu = actions.open_menu(original->parts.back().local_message_id);
            auto* retry = action(menu, "retryPhotoAlbumSendAction");
            require(retry->isEnabled() && menu->grab().save(folder.filePath("photo-album-retry-menu.png")),
                "Scheduled album Retry action unavailable");
            retry->trigger();
            menu->close();
            require(wait_for([&] { return !pending(actions.store()); }), "Original scheduled Retry failed");
        }
        require(!pending(disk_store(actions)) && actions.composer_text() == newer_draft,
            "Scheduled settlement lost newer composer or retained pending metadata");
        if (!recovering) {
            write_json(folder, "photo-album-original.json", {{"request_id", QString::fromStdString(key)},
                {"scheduled_at_ms", due}, {"body_sha256", hashes}, {"newer_composer_kept", true},
                {"first_client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        }
    }
    require(wait_for([&] {
        const auto current = rows();
        return current.size() == static_cast<std::size_t>(count)
            && std::all_of(current.begin(), current.end(), [&](const auto& row) {
                return phase != "due" ? row.scheduled && row.scheduled_at_ms == due
                    : !row.scheduled && !row.scheduled_at_ms;
            });
    }), "Canonical scheduled album queue/due state missing");
    std::vector<std::string> ids;
    QJsonArray identifiers;
    std::vector<std::string> videos;
    for (const auto& row : rows()) {
        ids.push_back(row.message_id);
        identifiers.push_back(QString::fromStdString(row.message_id));
        if (media::is_regular_album_video(row.document_media, row.mime_type)) {
            videos.push_back(row.message_id);
        }
    }
    if (phase != "due") {
        auto* scheduled = actions.host->findChild<QAbstractButton*>("composerScheduled");
        require(scheduled && scheduled->isVisible(), "Scheduled album history entry unavailable");
        scheduled->click();
        require(wait_for([&] {
            auto* title = actions.host->findChild<QLabel*>("chatHeaderTitle");
            return title && title->text() == "Scheduled Messages";
        }), "Scheduled album history did not open");
    }
    require(wait_for([&] { return frames_match(actions, ids); }), "Scheduled album decoded frames missing");
    if (media_album) {
        require(!videos.empty() && static_cast<bool>(actions.exercise_video), "Scheduled video action unavailable");
        const auto queued_draft = actions.composer_text();
        // Own the IDs while the viewer pumps events and refreshes the history.
        for (const auto& identifier : videos) {
            actions.exercise_video(identifier);
        }
        require(actions.composer_text() == queued_draft, "Scheduled viewer changed its independent queue draft");
    }
    capture_settled(actions, folder, phase == "due" ? "photo-album-due.png" : "photo-album-queue.png");
    write_json(folder, "photo-album-" + phase + ".json", {{"message_ids", identifiers},
        {"scheduled_at_ms", due}, {"request_id", QString::fromStdString(key)},
        {"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
        {"video_exercises", static_cast<int>(videos.size())}, {"original_sources_removed", media_album},
        {"pending_process_recovered", recovering}});
}
} // namespace

void verify_photo_album_outbox(const PhotoAlbumOutboxSmokeActions& actions) {
    const QDir folder(actions.evidence);
    const auto config = QJsonDocument::fromJson(read(folder.filePath("photo-album-input.json"))).object();
    const auto phase = config.value("phase").toString();
    const auto scenario = config.value("case").toString();
    const int count = config.value("count").toInt();
    const bool media_album = config.value("media_album").toBool();
    if (media_album && (scenario == "old-capability" || scenario == "schedule-refusal")) {
        require(phase == "first", "Unknown media refusal phase");
        actions.primary_sign_in();
        require(wait_for([&] { return actions.logged_in() && actions.media_ready()
            && QFileInfo::exists(actions.cache_path()); }), "Media refusal account/cache unavailable");
        const auto identifiers = [](const chat::ChatStore& store) {
            std::unordered_set<std::string> result;
            for (const auto& room : store.conversation_view()) {
                for (const auto& message : room.messages) {
                    result.insert(room.conversation_id + "/" + message.message_id);
                }
            }
            return result;
        };
        const auto before = identifiers(disk_store(actions));
        actions.send(count, false);
        require(!pending(actions.store()) && actions.sheet_kept()
            && actions.composer_text() == "Album caption retained"
            && identifiers(disk_store(actions)) == before,
            "Refused media group changed admission or discarded prepared input");
        QDirIterator files(actions.cache_path() + ".pending-media", {"send-*.bin"},
            QDir::Files, QDirIterator::Subdirectories);
        require(!files.hasNext(), "Refused media group retained original containers");
        capture_settled(actions, folder, "photo-album-refusal.png");
        write_json(folder, "photo-album-first.json", {{"refused", true}, {"prepared_sheet_kept", true},
            {"case", scenario}, {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        return;
    }
    if (config.value("scheduled_at_ms").toVariant().toLongLong()) {
        if (count > 10) {
            verify_scheduled_split(actions, folder, config);
            return;
        }
        verify_scheduled_album(actions, folder, config);
        return;
    }
    const bool stash = scenario == "stash";
    if (count > 10) {
        verify_split(actions, folder, config);
        return;
    }
    require(count == 2 || count == 10, "Unknown owned album size fixture");
    if (phase == "first") {
        actions.primary_sign_in();
    } else {
        require(phase == "restore", "Unknown album process phase");
        actions.restore();
    }
    require(wait_for([&] { return actions.logged_in() && actions.store().current_user_id() == "u_alice"
        && actions.media_ready() && QFileInfo::exists(actions.cache_path()); }), "Native album account/cache/capability unavailable");
    if (phase == "first") {
        if (scenario == "cache-save-failure") {
            const auto before = read(actions.cache_path());
            {
                SnapshotBlocker blocked(folder, actions.cache_path());
                actions.send(count, false);
            }
            require(!pending(actions.store()) && actions.sheet_kept() && read(actions.cache_path()) == before,
                "Refused album cache write published intent, replaced cache or discarded prepared sheet");
            QDirIterator files(actions.cache_path() + ".pending-media", {"send-*.bin"},
                QDir::Files, QDirIterator::Subdirectories);
            require(!files.hasNext(), "Refused album admission retained a new body container");
            require(actions.host->grab().save(folder.filePath("photo-album-cache-error.png")), "Cache error capture failed");
            write_json(folder, "photo-album-first.json", {{"cache_save_failed", true},
                {"prepared_sheet_kept", true}, {"existing_protected_cache_kept", true},
                {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
            return;
        }
        if (scenario == "offline" || scenario == "remove-outbox") {
            actions.disconnect_provider();
        }
        actions.send(count, stash);
        require(wait_for([&] { return failed(actions.store()); }), "Native album did not retain a complete failed operation");
        const auto intent = pending(actions.store());
        require(intent && intent->parts.size() == static_cast<std::size_t>(count), "Native album member count changed");
        const auto on_disk = pending(disk_store(actions));
        require(on_disk && on_disk->request_id == intent->request_id, "Native original album was not durably retained");
        const auto hashes = body_hashes(actions, *intent);
        std::vector<std::string> local_ids;
        for (const auto& part : intent->parts) {
            local_ids.push_back(part.local_message_id);
        }
        require(wait_for([&] { return frames_match(actions, local_ids, true); }),
            "Actual pending album previews did not match every original photo pixel");
        for (int index = 0; index < count; ++index) {
            const bool video = media_album && (config.value("videos_only").toBool() || index % 2 == 1);
            const auto source = folder.filePath("album-source-" + QString::number(index) + (video ? ".mp4" : ".png"));
            require(QFile::remove(source), "Owned original photo source removal failed");
        }
        require(actions.composer_text() == newer_draft, "Album failure/late completion replaced a newer composer draft");
        if (scenario == "corrupt-body") {
            QDirIterator files(actions.cache_path() + ".pending-media", {"send-*.bin"},
                QDir::Files, QDirIterator::Subdirectories);
            require(files.hasNext(), "Owned album corruption target missing");
            const auto path = files.next();
            require(!files.hasNext(), "Owned album corruption fixture unexpectedly has multiple containers");
            auto corrupt = read(path);
            corrupt.back() = static_cast<char>(corrupt.back() ^ 1);
            QFile target(path);
            require(target.open(QIODevice::WriteOnly) && target.write(corrupt) == corrupt.size(), "Owned album corruption failed");
        }
        capture_settled(actions, folder, "photo-album-pending.png");
        write_json(folder, "photo-album-first.json", {{"request_id", QString::fromStdString(intent->request_id)},
            {"member_count", count}, {"body_sha256", hashes}, {"protected_cache_verified", true},
            {"original_sources_removed", true}, {"newer_composer_kept", true},
            {"pending_original_previews_verified", true},
            {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        return;
    }
    const auto original = pending(actions.store());
    require(original && original->parts.size() == static_cast<std::size_t>(count) && failed(actions.store()),
        "Fresh GUI failed to restore whole original pending album");
    auto* menu = actions.open_menu(original->parts.back().local_message_id);
    if (scenario != "corrupt-body") {
        std::vector<std::string> local_ids;
        for (const auto& part : original->parts) {
            local_ids.push_back(part.local_message_id);
        }
        require(wait_for([&] { return frames_match(actions, local_ids, true); }),
            "Fresh GUI failed to restore original pending photo preview pixels");
    }
    const bool remove = scenario == "remove-outbox";
    auto* trigger = action(menu, remove ? "removeTextOutboxAction" : "retryPhotoAlbumSendAction");
    require(trigger->isEnabled() && menu->grab().save(folder.filePath("photo-album-retry-menu.png")),
        "Native album action/capture unavailable");
    trigger->trigger();
    if (!remove) {
        trigger->trigger();
    }
    menu->close();
    if (scenario == "corrupt-body") {
        require(wait_for([&] { return failed(actions.store()); }), "Corrupt original album was not kept failed as a whole");
        const auto retained = pending(actions.store());
        require(retained && retained->request_id == original->request_id
            && !read_prepared_photo_album_bodies(actions.cache_path(), original->account_scope,
                *original, actions.cache_key()), "Corrupt album bypassed original body authentication");
        write_json(folder, "photo-album-restore.json", {{"request_id", QString::fromStdString(original->request_id)},
            {"body_read_refused", true}, {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        return;
    }
    require(wait_for([&] { return !pending(actions.store()); }), "Native whole album Retry/Remove did not finish");
    require(!pending(disk_store(actions)), "Settled whole album remained pending on disk");
    QJsonArray identifiers;
    std::vector<std::string> canonical_ids;
    std::unordered_set<std::string> unique;
    std::unordered_set<std::string> groups;
    for (const auto& room : actions.store().conversation_view()) {
        for (const auto& message : room.messages) {
            if (room.conversation_id == peer && !message.deleted && message.sender_user_id == "u_alice"
                    && message.filename.starts_with("album-source-") && message.attachment_id != "pending") {
                require(unique.insert(message.message_id).second, "Native canonical album ID duplicated");
                groups.insert(message.grouped_id);
                identifiers.push_back(QString::fromStdString(message.message_id));
                canonical_ids.push_back(message.message_id);
            }
        }
    }
    require(remove ? identifiers.empty() : identifiers.size() == count && groups.size() == 1,
        "Native album canonical group/member mapping changed");
    require(!read_prepared_photo_album_bodies(actions.cache_path(), original->account_scope,
        *original, actions.cache_key()), "Settled/removed album protected container was not retired");
    QDirIterator retired(actions.cache_path() + ".pending-media", {"send-*.bin"},
        QDir::Files, QDirIterator::Subdirectories);
    require(!retired.hasNext(), "Settled/removed album retained an owned original container");
    if (!remove) {
        require(wait_for([&] { return frames_match(actions, canonical_ids); }),
            "Actual canonical album photo previews changed pixels or remained missing");
        if (media_album) {
            require(static_cast<bool>(actions.exercise_video), "Native video action unavailable");
            for (const auto& room : actions.store().conversation_view()) {
                for (const auto& message : room.messages) {
                    if (std::find(canonical_ids.begin(), canonical_ids.end(), message.message_id) != canonical_ids.end()
                            && media::is_regular_album_video(message.document_media, message.mime_type)) {
                        actions.exercise_video(message.message_id);
                    }
                }
            }
        }
    }
    capture_settled(actions, folder, "photo-album-restored.png");
    write_json(folder, "photo-album-restore.json", {{"request_id", QString::fromStdString(original->request_id)},
        {"message_ids", identifiers}, {"actual_retry_action", !remove}, {"local_operation_removed", true},
        {"restored_pending_previews_verified", true}, {"canonical_previews_verified", !remove},
        {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
}
} // namespace telegram_like::client::app_desktop
