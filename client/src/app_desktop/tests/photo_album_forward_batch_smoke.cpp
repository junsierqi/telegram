#include "app_desktop/tests/photo_album_forward_batch_smoke.h"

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
#include <algorithm>
#include <sstream>
#include <stdexcept>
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
    require(file.open(QIODevice::ReadOnly), "Owned batch evidence unavailable");
    return file.readAll();
}

chat::ChatStore disk(const PhotoAlbumForwardSmokeActions& actions) {
    const auto sealed = read(actions.cache_path());
    require(!sealed.trimmed().startsWith('{'), "Batch snapshot was not protected");
    auto clear = open_local_cache(sealed, actions.cache_key());
    require(clear.has_value(), "Batch snapshot authentication failed");
    std::istringstream input(clear->toStdString());
    clear_local_passcode_key(*clear);
    chat::ChatStore store;
    require(store.load_from_stream(input), "Batch snapshot graph decode failed");
    return store;
}

std::vector<chat::PendingPhotoAlbumForward> pending_groups(const chat::ChatStore& store) {
    std::vector<chat::PendingPhotoAlbumForward> result;
    std::unordered_set<std::string> seen;
    for (const auto& peer : store.conversation_view()) {
        for (const auto& message : peer.messages) {
            if (message.send_forward_source && seen.insert(message.send_request_id).second) {
                const auto intent = store.pending_photo_album_forward(peer.conversation_id, message.message_id);
                require(intent.has_value(), "Batch contains an incomplete pending group");
                result.push_back(*intent);
            }
        }
    }
    return result;
}

QJsonArray ids(const std::vector<chat::PendingPhotoAlbumForward>& groups) {
    QJsonArray result;
    for (const auto& group : groups) {
        result.push_back(QString::fromStdString(group.request_id));
    }
    return result;
}

QJsonArray original_groups(const std::vector<chat::PendingPhotoAlbumForward>& groups) {
    QJsonArray result;
    for (const auto& group : groups) {
        QJsonArray sources;
        for (const auto& part : group.parts) {
            sources.push_back(QString::fromStdString(part.source_message_id));
        }
        result.push_back(QJsonObject{{"request_id", QString::fromStdString(group.request_id)},
            {"source_ids", sources}});
    }
    return result;
}

bool frames_match(const PhotoAlbumForwardSmokeActions& actions, const QJsonArray& identifiers) {
    auto* view = actions.host->findChild<BubbleListView*>("chatMessages");
    if (!view || !view->model()) {
        return false;
    }
    std::unordered_set<std::string> seen;
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const auto members = view->model()->index(row, 0).data(BubbleMessageModel::PhotoGroupRole).toList();
        for (const auto& value : members) {
            const auto item = value.toMap();
            const auto id = item.value("id").toString();
            const auto position = std::find(identifiers.begin(), identifiers.end(), QJsonValue(id));
            if (position == identifiers.end()) {
                continue;
            }
            const auto frame = item.value("frame").value<QPixmap>();
            if (frame.isNull()) {
                return false;
            }
            const auto image = frame.toImage();
            const auto expected = (position - identifiers.begin()) % 2 == 0
                ? QColor(220, 40, 60) : QColor(20, 100, 210);
            if (image.pixelColor(image.width() / 2, image.height() / 2) != expected) {
                return false;
            }
            seen.insert(id.toStdString());
        }
    }
    return seen.size() == static_cast<std::size_t>(identifiers.size());
}

QAction* action(QMenu* menu, const QString& name) {
    require(menu, "Batch outbox menu unavailable");
    for (auto* item : menu->actions()) {
        if (item->objectName() == name) {
            return item;
        }
    }
    throw std::runtime_error("Batch outbox action unavailable");
}

QJsonArray canonical_ids(const PhotoAlbumForwardSmokeActions& actions, const QJsonObject& config) {
    QJsonArray result;
    std::size_t group_count = 0;
    for (const auto& peer : actions.store().conversation_view()) {
        if (peer.conversation_id != config.value("destination").toString().toStdString()) {
            continue;
        }
        std::string group;
        std::unordered_set<std::string> groups;
        bool comment_seen = false;
        for (const auto& message : peer.messages) {
            if (!message.deleted && message.text == "Original forward comment" && message.sender_user_id == "u_alice") {
                comment_seen = true;
            }
            if (!message.deleted && !message.grouped_id.empty() && !message.send_forward_source
                    && message.sender_user_id == "u_alice" && message.mime_type == "image/png") {
                require(comment_seen, "Canonical batch group precedes its original comment");
                if (message.grouped_id != group) {
                    require(groups.insert(message.grouped_id).second, "Canonical batch group order interleaved");
                    group = message.grouped_id;
                }
                result.push_back(QString::fromStdString(message.message_id));
            }
        }
        group_count = groups.size();
    }
    const bool removed = config.value("record_case").toString().startsWith("cancel-");
    require(group_count == static_cast<std::size_t>(config.value("source_groups").toArray().size()) - (removed ? 1 : 0),
        "Distinct source groups lost their canonical boundaries");
    if (!result.empty()) {
        require(actions.store().last_message_id(config.value("destination").toString().toStdString())
            == result.last().toString().toStdString(), "Batch last-message fact differs from canonical order");
    }
    return result;
}

void write(const QDir& folder, const QString& phase, const QJsonObject& proof) {
    QFile file(folder.filePath("album-batch-" + phase + ".json"));
    const auto bytes = QJsonDocument(proof).toJson(QJsonDocument::Indented);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Batch proof write failed");
}

void capture(const PhotoAlbumForwardSmokeActions& actions, const QDir& folder, const QString& name) {
    require(wait_for([&] {
        const auto* toast = actions.host->findChild<QLabel*>("nativeToast");
        return !toast || !toast->isVisible();
    }), "Batch feedback did not settle before capture");
    require(actions.host->grab().save(folder.filePath(name)), "Batch full-page capture failed");
}
} // namespace

void verify_photo_album_forward_batch(const PhotoAlbumForwardSmokeActions& actions) {
    const QDir folder(actions.evidence);
    const auto config = QJsonDocument::fromJson(read(folder.filePath("album-forward-input.json"))).object();
    const auto phase = config.value("phase").toString();
    const auto scenario = config.value("record_case").toString();
    const auto source_groups = config.value("source_groups").toArray();
    require(source_groups.size() >= 2, "Batch source fixture needs separate original groups");
    if (phase == "first") {
        actions.sign_in();
    } else {
        require(phase == "restore", "Unknown batch process phase");
        actions.restore();
    }
    require(wait_for([&] { return actions.ready() && QFileInfo::exists(actions.cache_path()); }),
        "Batch accepted account/capability/cache unavailable");
    if (phase == "first") {
        actions.select_peer(config.value("source").toString().toStdString());
        const auto visible_source = config.contains("pixel_ids")
            ? config.value("pixel_ids").toArray() : source_groups.last().toArray();
        require(wait_for([&] { return frames_match(actions, visible_source); }),
            "Actual final source group photo pixels unavailable");
        capture(actions, folder, "album-batch-source.png");
        if (config.value("expect_rejected").toBool()) {
            const auto draft = actions.composer_text();
            bool refused = false;
            try {
                actions.send(config);
            } catch (const std::exception& error) {
                refused = std::string(error.what()).find("Actual album recipient chooser unavailable") != std::string::npos;
            }
            require(refused && pending_groups(actions.store()).empty() && actions.composer_text() == draft,
                "Unsupported batch selection was admitted or changed input");
            write(folder, phase, {{"rejected_before_transport", true}});
            return;
        }
        if (scenario == "cache") {
            const auto before = read(actions.cache_path());
#ifdef Q_OS_WIN
            const auto path = actions.cache_path();
            const auto relative = folder.relativeFilePath(QFileInfo(path).canonicalFilePath());
            require(!QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../"),
                "Batch cache fault escaped owned root");
            const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            require(handle != INVALID_HANDLE_VALUE, "Owned batch cache blocker unavailable");
            try {
                actions.send(config);
            } catch (...) {
                CloseHandle(handle);
                throw;
            }
            CloseHandle(handle);
#else
            throw std::runtime_error("Owned batch cache refusal requires Windows");
#endif
            require(pending_groups(actions.store()).empty() && read(actions.cache_path()) == before
                && actions.draft_kept(), "Batch cache refusal partially admitted work or lost draft");
            write(folder, phase, {{"cache_refused", true}});
            return;
        }
        actions.send(config);
        auto original = pending_groups(actions.store());
        if (scenario != "modal-retry") {
            require(original.size() == static_cast<std::size_t>(source_groups.size()),
                "Complete batch was not admitted before dispatch");
            require(pending_groups(disk(actions)) == original, "Protected batch omitted an original group");
            for (std::size_t index = 0; index != original.size(); ++index) {
                QJsonArray sources;
                for (const auto& part : original[index].parts) {
                    sources.push_back(QString::fromStdString(part.source_message_id));
                }
                require(sources == source_groups[static_cast<qsizetype>(index)].toArray()
                    && original[index].comment == original.front().comment,
                    "Batch source order or single original comment changed");
            }
        }
        actions.select_peer(config.value("destination").toString().toStdString());
        actions.newer_draft();
        const bool cancel = scenario == "cancel-first" || scenario == "cancel-last";
        QString removed;
        if (cancel) {
            const auto index = scenario == "cancel-first" ? 0U : original.size() - 1;
            const auto& intent = original[index];
            removed = QString::fromStdString(intent.request_id);
            auto* menu = actions.open_menu(intent.parts.front().local_message_id);
            action(menu, "removeTextOutboxAction")->trigger();
            menu->close();
            QFile release(folder.filePath("album-batch-comment-release"));
            require(release.open(QIODevice::WriteOnly) && release.write("release") == 7,
                "Owned batch comment gate could not be released");
        }
        const bool closed = scenario == "closed";
        if (closed) {
            qApp->setQuitOnLastWindowClosed(false);
            require(actions.host->close() && !actions.host->isVisible(), "Batch initiating window did not close");
        }
        require(wait_for([&] {
            return closed ? pending_groups(actions.store()).empty() : actions.idle();
        }), "Batch account-domain sequence did not finish");
        if (cancel || closed || scenario == "modal-retry") {
            require(pending_groups(actions.store()).empty() && pending_groups(disk(actions)).empty(),
                "Resolved batch remained pending");
            require(!closed || !actions.host->isVisible(), "Batch completion reopened closed presentation");
            require(actions.composer_text() == "Newer forward draft", "Resolved batch replaced newer input");
            const auto canonical = canonical_ids(actions, config);
            const auto expected = config.value("count").toInt() - (cancel
                ? static_cast<int>(original[scenario == "cancel-first" ? 0U : original.size() - 1].parts.size()) : 0);
            require(canonical.size() == expected, "Batch cancelled/closed/modal canonical count changed");
            const auto* toast = actions.host->findChild<QLabel*>("nativeToast");
            require(!cancel || !toast || !toast->text().contains("Could not confirm"),
                "Removed batch member published a stale Retry error");
            write(folder, phase, {{"resolved", true}, {"removed_request", removed}, {"message_ids", canonical},
                {"closed_owner", closed}, {"same_process_modal_retry", scenario == "modal-retry"}});
            return;
        }
        const auto pending = pending_groups(actions.store());
        require(!pending.empty() && pending_groups(disk(actions)) == pending,
            "Unknown batch outcome lost original pending groups");
        for (const auto& group : pending) {
            require(std::find(original.begin(), original.end(), group) != original.end(),
                "Partial batch created another operation identity");
        }
        require(actions.composer_text() == "Newer forward draft", "Batch completion replaced newer input");
        capture(actions, folder, "album-batch-pending.png");
        write(folder, phase, {{"original_groups", original_groups(original)}, {"pending_requests", ids(pending)},
            {"comment_key", QString::fromStdString(original.front().comment->request_id)},
            {"protected_complete_admission", true},
            {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
        return;
    }
    const auto originals = pending_groups(actions.store());
    require(ids(originals) == config.value("pending_requests").toArray(), "Fresh GUI changed pending batch keys");
    for (const auto& original : originals) {
        auto* menu = actions.open_menu(original.parts.front().local_message_id);
        auto* retry = action(menu, "retryPhotoAlbumForwardAction");
        require(retry->isEnabled(), "Original batch member Retry unavailable");
        actions.newer_draft();
        retry->trigger();
        retry->trigger();
        menu->close();
        require(wait_for([&] {
            return actions.idle() && !actions.store().pending_photo_album_forward(
                original.conversation_id, original.parts.front().local_message_id);
        }), "Original batch member did not finish retry");
    }
    require(pending_groups(actions.store()).empty() && pending_groups(disk(actions)).empty(),
        "Restored batch left original pending groups");
    require(actions.composer_text() == "Newer forward draft", "Restored batch replaced newer input");
    const auto canonical = canonical_ids(actions, config);
    require(canonical.size() == config.value("count").toInt(), "Restored batch canonical count changed");
    QJsonArray visible;
    const auto count = source_groups.last().toArray().size();
    for (auto index = canonical.size() - count; index != canonical.size(); ++index) {
        visible.push_back(canonical[index]);
    }
    require(wait_for([&] { return frames_match(actions, visible); }), "Restored final group original pixels changed");
    capture(actions, folder, "album-batch-restored.png");
    write(folder, phase, {{"retried_requests", ids(originals)}, {"message_ids", canonical},
        {"original_group_retry", true}, {"canonical_pixels_verified", true},
        {"client_pid", static_cast<double>(QCoreApplication::applicationPid())}});
}
} // namespace telegram_like::client::app_desktop
