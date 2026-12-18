#include "app_desktop/tests/photo_album_outbox_smoke.h"

#include "app_desktop/accounts/account_cache.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_local_passcode.h"
#include "chat/chat_store.h"

#include <QAction>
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
        const auto group = view->model()->index(row, 0).data(BubbleMessageModel::PhotoGroupRole).toList();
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
            if (image.pixelColor(image.width() / 2, image.height() / 2)
                    != QColor(40 + index * 15, 90 + index * 7, 180 - index * 8)) {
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
} // namespace

void verify_photo_album_outbox(const PhotoAlbumOutboxSmokeActions& actions) {
    const QDir folder(actions.evidence);
    const auto config = QJsonDocument::fromJson(read(folder.filePath("photo-album-input.json"))).object();
    const auto phase = config.value("phase").toString();
    const auto scenario = config.value("case").toString();
    const int count = config.value("count").toInt();
    const bool stash = scenario == "stash";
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
            const auto source = folder.filePath("album-source-" + QString::number(index) + ".png");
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
    }
    capture_settled(actions, folder, "photo-album-restored.png");
    write_json(folder, "photo-album-restore.json", {{"request_id", QString::fromStdString(original->request_id)},
        {"message_ids", identifiers}, {"actual_retry_action", !remove}, {"local_operation_removed", true},
        {"restored_pending_previews_verified", true}, {"canonical_previews_verified", !remove},
        {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
}
} // namespace telegram_like::client::app_desktop
